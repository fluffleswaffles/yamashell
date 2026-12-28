// SPDX-License-Identifier: GPL-2.0-only
#ifndef SETTINGS_WLAN_H
#define SETTINGS_WLAN_H
#include <stdbool.h>
#include <stddef.h>
#include "libryui.h"
bool wlan_present(void);
const char *wlan_text(char *buf,size_t n);
void wlan_open(ryui_node *n,void *data);
#endif
