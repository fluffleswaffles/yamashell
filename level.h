// SPDX-License-Identifier: GPL-2.0-only
/* brightness, the four sound volumes and vibration strength in percent, shared by the shade and yamashell-settings */
#ifndef LEVEL_H
#define LEVEL_H
enum{LEVEL_BRIGHTNESS,LEVEL_VOLUME,LEVEL_VIBRA,LEVEL_RING,LEVEL_NOTIFY,LEVEL_ALARM,LEVEL_COUNT};
extern const char *const level_keys[LEVEL_COUNT];
#define MIN_BRIGHTNESS 5 // guess why
/* the backlight only, the setting is saved with level_set when the drag ends */
void level_preview(int which,int pct);
/* 0..100 */
int level_get(int which);
void level_set(int which,int pct);
/* the saved brightness back on the panel at the shell's start */
void level_restore(void);
#endif
