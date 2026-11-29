// SPDX-License-Identifier: GPL-2.0-only
/* settings' developer menu: live sensor readings */
#ifndef DEVMENU_H
#define DEVMENU_H
#include <stdbool.h>

void dev_open(void);
void dev_close(void);
void dev_draw(float ox,float top);
bool dev_step(float dt);
#endif
