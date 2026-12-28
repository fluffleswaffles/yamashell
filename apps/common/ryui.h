// SPDX-License-Identifier: GPL-2.0-only
/* retained widgets: an app builds pages of nodes, ryui lays them out from their content, draws them
 * with widgets.h, scrolls them, slides pages in and out, walks the focus with the keys and routes touches.
 * every page with a build function is rebuilt after an activation, a typed character, a modal closing,
 * a poll and ryui_refresh: the build reads the app's state, so nodes never go stale. the rebuild waits for
 * a safe moment, so a build's node pointers stay valid until the callbacks return. what moves survives it
 * (focus, press, scroll, springs, wheels, a field's cursor), a node that is new fades in and a button whose
 * role changed fades over.
 * docs/libryui.h is the interface, here is what ryui/libryui.c needs on top of it */
#ifndef RYUI_H
#define RYUI_H
#include "../../docs/libryui.h"
#include "widgets.h"

/* the Material Icons codepoint of a RYUI_I_*, for the ry_ widgets */
uint32_t ryui_glyph(int icon);
/* the app has its own catalogs */
bool ryui_translated(void);
/* the spare tools' card is up */
bool ryui_tools_open(void);

void ryui_draw(void);
bool ryui_step(float dt);
void ryui_touch(int state,double x,double y);
void ryui_key(uint32_t key);
#endif
