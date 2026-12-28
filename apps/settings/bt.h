// SPDX-License-Identifier: GPL-2.0-only
#ifndef SETTINGS_BT_H
#define SETTINGS_BT_H
#include <stdbool.h>
#include <stddef.h>
#include "libryui.h"
bool bt_present(void);
const char *bt_text(char *buf,size_t n);
const char *bt_name(const char *address);
void bt_open(ryui_node *n,void *data);
#endif
