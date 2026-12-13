#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include "replay_ctrl.h"

#define DEFAULT_DEV_NODE "/dev/input/by-path/pci-0000:00:15.0-platform-i2c_designware.0-event-mouse"

static const char *get_dev_node(void) {
    const char *env = getenv("REPLAY_DEV_NODE");
    return (env && env[0] != '\0') ? env : DEFAULT_DEV_NODE;
}

#define MAX_QUEUE 4096

static struct input_event g_queue[MAX_QUEUE];
static size_t g_qhead = 0;
static size_t g_qtail = 0;

static bool g_virtual_clock = false;
static uint64_t g_now_us = 1000000000ULL; /* start at 1000s */

static struct libevdev *g_evdev = NULL;
static int g_ev_rfd = -1;
static int g_ev_wfd = -1;

static int g_timer_efd = -1;
static uint64_t g_timer_expiry_us = 0;

static int (*real_clock_gettime)(clockid_t, struct timespec *) = NULL;
static int (*real_close)(int) = NULL;
static int (*real_timerfd_create)(int, int) = NULL;
static int (*real_timerfd_settime)(int, int, const struct itimerspec *, struct itimerspec *) = NULL;

__attribute__((constructor))
static void shim_init(void) {
    real_clock_gettime = dlsym(RTLD_NEXT, "clock_gettime");
    real_close = dlsym(RTLD_NEXT, "close");
    real_timerfd_create = dlsym(RTLD_NEXT, "timerfd_create");
    real_timerfd_settime = dlsym(RTLD_NEXT, "timerfd_settime");
}

void replay_ctrl_set_clock(bool enabled, uint64_t now_us) {
    g_virtual_clock = enabled;
    g_now_us = now_us;
}

uint64_t replay_ctrl_get_clock_us(void) {
    return g_now_us;
}

uint64_t replay_ctrl_get_next_timer_us(void) {
    return g_timer_expiry_us;
}

void replay_ctrl_fire_timer_if_due(void) {
    if (g_timer_efd >= 0 && g_timer_expiry_us != 0 && g_now_us >= g_timer_expiry_us) {
        uint64_t v = 1;
        ssize_t r = write(g_timer_efd, &v, sizeof(v));
        (void)r;
    }
}

int replay_ctrl_create_ev_fd(void) {
    int fds[2];
    if (pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0)
        return -1;
    g_ev_rfd = fds[0];
    g_ev_wfd = fds[1];
    return g_ev_rfd;
}

void replay_ctrl_push_event(const struct input_event *ev) {
    size_t next = (g_qtail + 1) % MAX_QUEUE;
    if (next == g_qhead) {
        fprintf(stderr, "replay_shim: event queue overflow!\n");
        abort();
    }
    g_queue[g_qtail] = *ev;
    g_qtail = next;
}

void replay_ctrl_notify_ev(void) {
    if (g_ev_wfd >= 0) {
        char b = 1;
        ssize_t r = write(g_ev_wfd, &b, 1);
        (void)r;
    }
}

/* --- Interposed syscalls / library functions --- */

int clock_gettime(clockid_t clk_id, struct timespec *tp) {
    if (!real_clock_gettime)
        real_clock_gettime = dlsym(RTLD_NEXT, "clock_gettime");
    if (g_virtual_clock && clk_id == CLOCK_MONOTONIC) {
        tp->tv_sec = (time_t)(g_now_us / 1000000ULL);
        tp->tv_nsec = (long)((g_now_us % 1000000ULL) * 1000ULL);
        return 0;
    }
    return real_clock_gettime(clk_id, tp);
}

int timerfd_create(int clockid, int flags) {
    if (!real_timerfd_create)
        real_timerfd_create = dlsym(RTLD_NEXT, "timerfd_create");
    if (g_virtual_clock && clockid == CLOCK_MONOTONIC) {
        int efd_flags = EFD_NONBLOCK | EFD_CLOEXEC;
        g_timer_efd = eventfd(0, efd_flags);
        g_timer_expiry_us = 0;
        return g_timer_efd;
    }
    return real_timerfd_create(clockid, flags);
}

int timerfd_settime(int fd, int flags,
                    const struct itimerspec *new_value,
                    struct itimerspec *old_value) {
    if (!real_timerfd_settime)
        real_timerfd_settime = dlsym(RTLD_NEXT, "timerfd_settime");
    if (g_virtual_clock && fd == g_timer_efd) {
        if (old_value)
            memset(old_value, 0, sizeof(*old_value));
        uint64_t val_us = (uint64_t)new_value->it_value.tv_sec * 1000000ULL +
                          (uint64_t)new_value->it_value.tv_nsec / 1000ULL;
        if (val_us == 0) {
            g_timer_expiry_us = 0;
            uint64_t dummy;
            while (read(g_timer_efd, &dummy, sizeof(dummy)) > 0) {}
        } else {
            if (flags & TFD_TIMER_ABSTIME)
                g_timer_expiry_us = val_us;
            else
                g_timer_expiry_us = g_now_us + val_us;
            if (g_now_us >= g_timer_expiry_us) {
                uint64_t one = 1;
                ssize_t r = write(g_timer_efd, &one, sizeof(one));
                (void)r;
            }
        }
        return 0;
    }
    return real_timerfd_settime(fd, flags, new_value, old_value);
}

int close(int fd) {
    if (!real_close)
        real_close = dlsym(RTLD_NEXT, "close");
    if (fd >= 0 && fd == g_timer_efd)
        g_timer_efd = -1;
    if (fd >= 0 && fd == g_ev_rfd) {
        g_ev_rfd = -1;
        if (g_ev_wfd >= 0) {
            real_close(g_ev_wfd);
            g_ev_wfd = -1;
        }
    }
    return real_close(fd);
}

int fstat(int fd, struct stat *st) {
    if (fd >= 0 && fd == g_ev_rfd)
        return stat(get_dev_node(), st);
    int (*real_fn)(int, struct stat *) = dlsym(RTLD_NEXT, "fstat");
    return real_fn(fd, st);
}

int fstat64(int fd, struct stat64 *st) {
    if (fd >= 0 && fd == g_ev_rfd)
        return stat64(get_dev_node(), st);
    int (*real_fn)(int, struct stat64 *) = dlsym(RTLD_NEXT, "fstat64");
    return real_fn(fd, st);
}

static void configure_jinlon_elan(struct libevdev *dev) {
    libevdev_set_name(dev, "Elan Touchpad");
    libevdev_set_id_bustype(dev, 0x0018);
    libevdev_set_id_vendor(dev, 0x04f3);
    libevdev_set_id_product(dev, 0x00ac);
    libevdev_set_id_version(dev, 0x0000);

    libevdev_enable_property(dev, INPUT_PROP_POINTER);
    libevdev_enable_property(dev, INPUT_PROP_BUTTONPAD);

    libevdev_enable_event_type(dev, EV_SYN);
    libevdev_enable_event_type(dev, EV_KEY);
    int keys[] = {BTN_LEFT, BTN_TOOL_FINGER, BTN_TOOL_QUINTTAP, BTN_TOUCH,
                  BTN_TOOL_DOUBLETAP, BTN_TOOL_TRIPLETAP, BTN_TOOL_QUADTAP};
    for (size_t i = 0; i < sizeof(keys)/sizeof(keys[0]); i++)
        libevdev_enable_event_code(dev, EV_KEY, keys[i], NULL);

    libevdev_enable_event_type(dev, EV_ABS);
    struct {
        int code;
        struct input_absinfo info;
    } abs_list[] = {
        {ABS_X,              {0, 0, 3684,  0, 0, 31}},
        {ABS_Y,              {0, 0, 2196,  0, 0, 31}},
        {ABS_PRESSURE,       {0, 0, 255,   0, 0, 0}},
        {ABS_DISTANCE,       {0, 0, 1,     0, 0, 0}},
        {ABS_TOOL_WIDTH,     {0, 0, 15,    0, 0, 0}},
        {ABS_MT_SLOT,        {0, 0, 4,     0, 0, 0}},
        {ABS_MT_TOUCH_MAJOR, {0, 0, 2115,  0, 0, 0}},
        {ABS_MT_TOUCH_MINOR, {0, 0, 2055,  0, 0, 0}},
        {ABS_MT_POSITION_X,  {0, 0, 3684,  0, 0, 31}},
        {ABS_MT_POSITION_Y,  {0, 0, 2196,  0, 0, 31}},
        {ABS_MT_TRACKING_ID, {0, 0, 65535, 0, 0, 0}},
        {ABS_MT_PRESSURE,    {0, 0, 255,   0, 0, 0}},
    };
    for (size_t i = 0; i < sizeof(abs_list)/sizeof(abs_list[0]); i++)
        libevdev_enable_event_code(dev, EV_ABS, abs_list[i].code, &abs_list[i].info);
}

int libevdev_new_from_fd(int fd, struct libevdev **dev) {
    if (fd >= 0 && fd == g_ev_rfd) {
        struct libevdev *d = libevdev_new();
        if (!d)
            return -ENOMEM;
        configure_jinlon_elan(d);
        g_evdev = d;
        *dev = d;
        return 0;
    }
    int (*real_fn)(int, struct libevdev **) = dlsym(RTLD_NEXT, "libevdev_new_from_fd");
    return real_fn(fd, dev);
}

int libevdev_change_fd(struct libevdev *dev, int fd) {
    if (dev == g_evdev) {
        g_ev_rfd = fd;
        return 0;
    }
    int (*real_fn)(struct libevdev *, int) = dlsym(RTLD_NEXT, "libevdev_change_fd");
    return real_fn(dev, fd);
}

int libevdev_set_clock_id(struct libevdev *dev, int clockid) {
    if (dev == g_evdev)
        return 0;
    int (*real_fn)(struct libevdev *, int) = dlsym(RTLD_NEXT, "libevdev_set_clock_id");
    return real_fn(dev, clockid);
}

int libevdev_next_event(struct libevdev *dev, unsigned int flags, struct input_event *ev) {
    if (dev == g_evdev) {
        if (flags & (LIBEVDEV_READ_FLAG_FORCE_SYNC | LIBEVDEV_READ_FLAG_SYNC))
            return -EAGAIN;
        if (g_qhead != g_qtail) {
            *ev = g_queue[g_qhead];
            g_qhead = (g_qhead + 1) % MAX_QUEUE;
            return LIBEVDEV_READ_STATUS_SUCCESS;
        }
        /* Queue empty: drain wakeup pipe */
        if (g_ev_rfd >= 0) {
            char buf[64];
            while (read(g_ev_rfd, buf, sizeof(buf)) > 0) {}
        }
        return -EAGAIN;
    }
    int (*real_fn)(struct libevdev *, unsigned int, struct input_event *) =
        dlsym(RTLD_NEXT, "libevdev_next_event");
    return real_fn(dev, flags, ev);
}
