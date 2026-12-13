#ifndef REPLAY_CTRL_H
#define REPLAY_CTRL_H

#include <linux/input.h>
#include <stdbool.h>
#include <stdint.h>

void replay_ctrl_set_clock(bool enabled, uint64_t now_us);
uint64_t replay_ctrl_get_clock_us(void);
uint64_t replay_ctrl_get_next_timer_us(void);
void replay_ctrl_fire_timer_if_due(void);
int replay_ctrl_create_ev_fd(void);
void replay_ctrl_push_event(const struct input_event *ev);
void replay_ctrl_notify_ev(void);

#endif
