// SPDX-License-Identifier: GPL-2.0-only
/* the vibra motor through the modem runtime's immersion engine (ISI resource 0x1c) */
#ifndef HAPTICS_H
#define HAPTICS_H
#include <stdbool.h>
enum{HAPTIC_TICK,HAPTIC_CLICK,HAPTIC_HEAVY,HAPTIC_ON,HAPTIC_OFF,HAPTIC_CONFIRM,HAPTIC_REJECT,HAPTIC_UNLOCK,HAPTIC_NOTE,HAPTIC_RING,HAPTIC_COUNT};
void haptics_play(int effect);
void haptics_key(void);
void haptics_texture(float level);
void haptics_ring(bool on);
void haptics_reload(void);
int haptics_find(const char *name);
int haptics_length(int effect);
#endif
