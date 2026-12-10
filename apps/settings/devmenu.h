// SPDX-License-Identifier: GPL-2.0-only
/* settings' developer menu: live sensor readings */
#ifndef DEVMENU_H
#define DEVMENU_H
#include <stdbool.h>

void dev_open(void);
void dev_close(void);
/* the least height for w, the page scrolls when the screen is shorter */
float dev_height(float w);
void dev_draw(float x,float y,float w,float h);
bool dev_step(float dt);
#endif
