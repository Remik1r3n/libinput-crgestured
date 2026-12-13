#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <libinput.h>
#include <linux/input.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "replay_ctrl.h"

#define MAX_EVENTS 100000
#define MAX_SEQS 256

struct __attribute__((packed)) rec_event {
    uint64_t t_us;
    uint16_t type;
    uint16_t code;
    int32_t value;
};

static bool g_verbose = false;
static FILE *g_log_fp = NULL;

static void log_handler(struct libinput *li,
                        enum libinput_log_priority priority,
                        const char *format,
                        va_list args) {
    (void)li;
    if (!g_verbose && priority < LIBINPUT_LOG_PRIORITY_INFO)
        return;
    const char *pstr = "DBG";
    if (priority == LIBINPUT_LOG_PRIORITY_INFO) pstr = "INF";
    else if (priority == LIBINPUT_LOG_PRIORITY_ERROR) pstr = "ERR";
    FILE *out = g_log_fp ? g_log_fp : stderr;
    fprintf(out, "[%s t=%.3fms] ", pstr, (double)replay_ctrl_get_clock_us() / 1000.0);
    vfprintf(out, format, args);
}

static int open_restricted(const char *path, int flags, void *user_data) {
    (void)path; (void)flags; (void)user_data;
    return replay_ctrl_create_ev_fd();
}

static void close_restricted(int fd, void *user_data) {
    (void)user_data;
    close(fd);
}

static const struct libinput_interface interface = {
    .open_restricted = open_restricted,
    .close_restricted = close_restricted,
};

struct seq_stats {
    int seq_id;
    int max_hw_fingers;
    uint64_t t_start_us;
    uint64_t t_end_us;
    int ptr_events;
    double ptr_dx;
    double ptr_dy;
    double ptr_dist;
    int scroll_events;
    double scroll_x;
    double scroll_y;
    double scroll_dist;
    int pinch_events;
    int swipe_events;
    int btn_events;
    int hold_events;
};

static struct seq_stats g_seqs[MAX_SEQS];
static int g_nseqs = 0;
static int g_cur_seq = -1;

static void drain_events(struct libinput *li, struct seq_stats *st) {
    struct libinput_event *ev;
    while ((ev = libinput_get_event(li)) != NULL) {
        enum libinput_event_type type = libinput_event_get_type(ev);
        if (g_verbose) {
            FILE *out = g_log_fp ? g_log_fp : stderr;
            switch (type) {
            case LIBINPUT_EVENT_POINTER_MOTION: {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
                fprintf(out, "  -> EVT POINTER_MOTION dx=%.2f dy=%.2f (unaccel %.2f,%.2f)\n",
                        libinput_event_pointer_get_dx(p),
                        libinput_event_pointer_get_dy(p),
                        libinput_event_pointer_get_dx_unaccelerated(p),
                        libinput_event_pointer_get_dy_unaccelerated(p));
                break;
            }
            case LIBINPUT_EVENT_POINTER_SCROLL_FINGER: {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
                double sx = libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)
                            ? libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL) : 0.0;
                double sy = libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)
                            ? libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL) : 0.0;
                fprintf(out, "  -> EVT POINTER_SCROLL_FINGER sx=%.2f sy=%.2f\n", sx, sy);
                break;
            }
            case LIBINPUT_EVENT_POINTER_BUTTON: {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
                fprintf(out, "  -> EVT POINTER_BUTTON btn=%u state=%d\n",
                        libinput_event_pointer_get_button(p),
                        libinput_event_pointer_get_button_state(p));
                break;
            }
            case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
            case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
            case LIBINPUT_EVENT_GESTURE_PINCH_END:
                fprintf(out, "  -> EVT GESTURE_PINCH type=%d\n", type);
                break;
            case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
            case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
            case LIBINPUT_EVENT_GESTURE_SWIPE_END:
                fprintf(out, "  -> EVT GESTURE_SWIPE type=%d\n", type);
                break;
            case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
            case LIBINPUT_EVENT_GESTURE_HOLD_END:
                fprintf(out, "  -> EVT GESTURE_HOLD type=%d\n", type);
                break;
            default:
                break;
            }
        }
        if (st) {
            switch (type) {
            case LIBINPUT_EVENT_POINTER_MOTION: {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
                double dx = libinput_event_pointer_get_dx_unaccelerated(p);
                double dy = libinput_event_pointer_get_dy_unaccelerated(p);
                st->ptr_events++;
                st->ptr_dx += dx;
                st->ptr_dy += dy;
                st->ptr_dist += hypot(dx, dy);
                break;
            }
            case LIBINPUT_EVENT_POINTER_SCROLL_FINGER: {
                struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
                double sx = libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)
                            ? libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL) : 0.0;
                double sy = libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)
                            ? libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL) : 0.0;
                st->scroll_events++;
                st->scroll_x += sx;
                st->scroll_y += sy;
                st->scroll_dist += hypot(sx, sy);
                break;
            }
            case LIBINPUT_EVENT_POINTER_BUTTON:
                st->btn_events++;
                break;
            case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
            case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE:
                st->pinch_events++;
                break;
            case LIBINPUT_EVENT_GESTURE_SWIPE_BEGIN:
            case LIBINPUT_EVENT_GESTURE_SWIPE_UPDATE:
                st->swipe_events++;
                break;
            case LIBINPUT_EVENT_GESTURE_HOLD_BEGIN:
                st->hold_events++;
                break;
            default:
                break;
            }
        }
        libinput_event_destroy(ev);
    }
}

int main(int argc, char **argv) {
    const char *bin_path = NULL;
    const char *env_dev_node = getenv("REPLAY_DEV_NODE");
    const char *dev_node = (env_dev_node && env_dev_node[0] != '\0')
        ? env_dev_node
        : "/dev/input/by-path/pci-0000:00:15.0-platform-i2c_designware.0-event-mouse";
    const char *click_method_arg = "default";
    const char *tap_arg = "on";
    const char *log_path = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--verbose") == 0) g_verbose = true;
        else if (strncmp(argv[i], "--click-method=", 15) == 0) click_method_arg = argv[i] + 15;
        else if (strncmp(argv[i], "--tap=", 6) == 0) tap_arg = argv[i] + 6;
        else if (strncmp(argv[i], "--log=", 6) == 0) log_path = argv[i] + 6;
        else if (strncmp(argv[i], "--events=", 9) == 0) bin_path = argv[i] + 9;
        else if (strncmp(argv[i], "--dev-node=", 11) == 0) dev_node = argv[i] + 11;
    }

    if (!bin_path) {
        fprintf(stderr,
                "Usage: %s --events=<trace.bin> [--dev-node=<path>] [--click-method=default|areas|clickfinger] [--tap=on|off] [--verbose] [--log=<file>]\n",
                argv[0]);
        return 2;
    }

    setenv("REPLAY_DEV_NODE", dev_node, 1);

    if (log_path) {
        g_log_fp = fopen(log_path, "w");
        if (!g_log_fp) { perror("fopen log"); return 1; }
    }

    FILE *fp = fopen(bin_path, "rb");
    if (!fp) { perror("fopen events.bin"); return 1; }
    static struct rec_event evs[MAX_EVENTS];
    size_t nev = fread(evs, sizeof(struct rec_event), MAX_EVENTS, fp);
    fclose(fp);

    uint64_t base_us = 1000000000ULL; /* 1000s */
    replay_ctrl_set_clock(true, base_us);

    struct libinput *li = libinput_path_create_context(&interface, NULL);
    if (!li) { fprintf(stderr, "libinput_path_create_context failed\n"); return 1; }
    libinput_log_set_handler(li, log_handler);
    libinput_log_set_priority(li, g_verbose ? LIBINPUT_LOG_PRIORITY_DEBUG : LIBINPUT_LOG_PRIORITY_INFO);

    struct libinput_device *dev = libinput_path_add_device(li, dev_node);
    if (!dev) { fprintf(stderr, "libinput_path_add_device failed\n"); return 1; }

    libinput_dispatch(li);
    drain_events(li, NULL);

    /* Apply configuration matching KWin defaults on user's machine */
    if (strcmp(click_method_arg, "areas") == 0)
        libinput_device_config_click_set_method(dev, LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS);
    else if (strcmp(click_method_arg, "clickfinger") == 0)
        libinput_device_config_click_set_method(dev, LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER);

    libinput_device_config_tap_set_enabled(dev,
        strcmp(tap_arg, "on") == 0 ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
    libinput_device_config_tap_set_drag_enabled(dev, LIBINPUT_CONFIG_DRAG_ENABLED);
    libinput_device_config_scroll_set_method(dev, LIBINPUT_CONFIG_SCROLL_2FG);
    libinput_device_config_scroll_set_natural_scroll_enabled(dev, 1);

    enum libinput_config_click_method cm = libinput_device_config_click_get_method(dev);
    printf("Device: %s | caps: ptr=%d gesture=%d | click_method=%s | tap=%d | natural_scroll=%d\n",
           libinput_device_get_name(dev),
           libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_POINTER),
           libinput_device_has_capability(dev, LIBINPUT_DEVICE_CAP_GESTURE),
           cm == LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER ? "clickfinger" :
           cm == LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS ? "button_areas" : "other",
           libinput_device_config_tap_get_enabled(dev),
           libinput_device_config_scroll_get_natural_scroll_enabled(dev));

    /* Track slots to segment sequences */
    int slot_tid[5] = {-1, -1, -1, -1, -1};
    int cur_slot = 0;

    size_t i = 0;
    while (i < nev) {
        uint64_t frame_t = base_us + evs[i].t_us;

        /* Advance timers up to frame_t */
        for (int guard = 0; guard < 16; guard++) {
            uint64_t next_tm = replay_ctrl_get_next_timer_us();
            if (next_tm != 0 && next_tm <= frame_t) {
                replay_ctrl_set_clock(true, next_tm);
                replay_ctrl_fire_timer_if_due();
                libinput_dispatch(li);
                drain_events(li, g_cur_seq >= 0 ? &g_seqs[g_cur_seq] : NULL);
            } else {
                break;
            }
        }

        replay_ctrl_set_clock(true, frame_t);

        /* Gather one SYN frame */
        bool saw_syn = false;
        while (i < nev) {
            struct input_event ie;
            ie.input_event_sec = (long)(frame_t / 1000000ULL);
            ie.input_event_usec = (long)(frame_t % 1000000ULL);
            ie.type = evs[i].type;
            ie.code = evs[i].code;
            ie.value = evs[i].value;
            replay_ctrl_push_event(&ie);

            if (ie.type == EV_ABS) {
                if (ie.code == ABS_MT_SLOT && ie.value >= 0 && ie.value < 5)
                    cur_slot = ie.value;
                else if (ie.code == ABS_MT_TRACKING_ID)
                    slot_tid[cur_slot] = ie.value;
            }

            bool is_syn = (ie.type == EV_SYN && ie.code == SYN_REPORT);
            i++;
            if (is_syn) { saw_syn = true; break; }
        }
        if (!saw_syn) break;

        int active = 0;
        for (int s = 0; s < 5; s++) if (slot_tid[s] != -1) active++;

        if (active > 0 && g_cur_seq < 0) {
            g_cur_seq = g_nseqs++;
            memset(&g_seqs[g_cur_seq], 0, sizeof(struct seq_stats));
            g_seqs[g_cur_seq].seq_id = g_cur_seq + 1;
            g_seqs[g_cur_seq].t_start_us = evs[i-1].t_us;
            if (g_verbose && g_log_fp)
                fprintf(g_log_fp, "\n=== SEQ #%d START (t=%.3fms) ===\n",
                        g_seqs[g_cur_seq].seq_id, (double)evs[i-1].t_us / 1000.0);
        }
        if (g_cur_seq >= 0) {
            if (active > g_seqs[g_cur_seq].max_hw_fingers)
                g_seqs[g_cur_seq].max_hw_fingers = active;
            g_seqs[g_cur_seq].t_end_us = evs[i-1].t_us;
        }

        replay_ctrl_notify_ev();
        libinput_dispatch(li);
        drain_events(li, g_cur_seq >= 0 ? &g_seqs[g_cur_seq] : NULL);

        if (active == 0 && g_cur_seq >= 0) {
            /* Flush any immediate tap/hold timers up to +350ms after lift */
            uint64_t end_flush = frame_t + 350000ULL;
            uint64_t next_frame_t = (i < nev) ? (base_us + evs[i].t_us) : (end_flush + 1);
            if (next_frame_t < end_flush) end_flush = next_frame_t;
            for (int guard = 0; guard < 16; guard++) {
                uint64_t next_tm = replay_ctrl_get_next_timer_us();
                if (next_tm != 0 && next_tm <= end_flush) {
                    replay_ctrl_set_clock(true, next_tm);
                    replay_ctrl_fire_timer_if_due();
                    libinput_dispatch(li);
                    drain_events(li, &g_seqs[g_cur_seq]);
                } else {
                    break;
                }
            }
            if (g_verbose && g_log_fp)
                fprintf(g_log_fp, "=== SEQ #%d END ===\n", g_seqs[g_cur_seq].seq_id);
            g_cur_seq = -1;
        }
    }

    int clean_scroll = 0, fly_only = 0, fly_plus_scroll = 0, small_leak_scroll = 0, other = 0;
    printf("\nSeq# | HW_F | PtrEv | PtrDist | ScrEv | ScrDist | Pinch | Swipe | Btn | Status\n");
    printf("-----+------+-------+---------+-------+---------+-------+-------+-----+-----------------\n");
    for (int s = 0; s < g_nseqs; s++) {
        struct seq_stats *st = &g_seqs[s];
        const char *status = "OTHER";
        if (st->max_hw_fingers >= 2) {
            if (st->scroll_events == 0 && st->ptr_events > 0) {
                status = "PURE_CURSOR_FLY";
                fly_only++;
            } else if (st->scroll_events > 0 && st->ptr_dist > 15.0) {
                status = "CURSOR_FLY+SCROLL";
                fly_plus_scroll++;
            } else if (st->scroll_events > 0 && st->ptr_dist > 0.0) {
                status = "TINY_PTR+SCROLL";
                small_leak_scroll++;
            } else if (st->scroll_events > 0) {
                status = "CLEAN_SCROLL";
                clean_scroll++;
            } else {
                status = "NO_SCROLL_NO_PTR";
                other++;
            }
        } else {
            status = "1FG_HW";
            other++;
        }
        printf("%4d | %4d | %5d | %7.1f | %5d | %7.1f | %5d | %5d | %3d | %s\n",
               st->seq_id, st->max_hw_fingers, st->ptr_events, st->ptr_dist,
               st->scroll_events, st->scroll_dist, st->pinch_events,
               st->swipe_events, st->btn_events, status);
    }

    printf("\n=== TOTAL SUMMARY (%d sequences, %d with 2+ HW fingers) ===\n",
           g_nseqs, clean_scroll + small_leak_scroll + fly_plus_scroll + fly_only);
    printf("  CLEAN_SCROLL (0 ptr):         %d\n", clean_scroll);
    printf("  TINY_PTR+SCROLL (<=15px):     %d\n", small_leak_scroll);
    printf("  CURSOR_FLY+SCROLL (>15px):    %d\n", fly_plus_scroll);
    printf("  PURE_CURSOR_FLY (0 scroll):   %d\n", fly_only);
    printf("  OTHER / 1FG_HW:               %d\n", other);

    libinput_unref(li);
    if (g_log_fp) fclose(g_log_fp);
    return 0;
}
