// SPDX-License-Identifier: GPL-2.0-only
/* alarms, the countdown timer and a snoozed alarm in $XDG_CONFIG_HOME/yamashell/alarms.conf,
 * set in the clock app and rung by the shell */
#ifndef ALARMS_H
#define ALARMS_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define ALARM_LIMIT 32
#define ALARM_SNOOZE_MIN 10
/* a ringing alarm stops by itself after this long */
#define ALARM_RING_MIN 10

/* days: bit 0 Monday .. bit 6 Sunday, 0 rings once */
struct alarm{int hour,minute,days;bool on;char label[48];};
/* timer: when it rings; total: its length for the progress ring; paused: seconds left of a paused one */
struct alarms{struct alarm list[ALARM_LIMIT];int count;time_t timer,snooze;long total,paused;char snooze_label[48];};

bool alarms_load(struct alarms *a);
bool alarms_save(const struct alarms *a);
/* the first ring strictly after the time after, in local time */
time_t alarm_next(const struct alarm *alarm,time_t after);
/* "Mon-Fri", "Every day", "Once", "Mon, Wed" */
void alarm_days(int days,char *out,size_t n);
/* the next enabled alarm or the snooze, 0 when none */
time_t alarms_next(const struct alarms *a,time_t after);

#endif
