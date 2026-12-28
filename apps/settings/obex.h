// SPDX-License-Identifier: GPL-2.0-only
#ifndef SETTINGS_OBEX_H
#define SETTINGS_OBEX_H
#include <stdbool.h>
#include "libryui.h"
void obex_open(bool on);
void obex_send(const char *address,const char *path);
void obex_build(ryui_node *page);
#endif
