// SPDX-License-Identifier: GPL-2.0-only
/* installed apps from .desktop files, shared by the shell's menu and yamashell-settings */
#ifndef APPS_H
#define APPS_H
#include <stdbool.h>
#include <sys/types.h>
/* an installed app; icon = size x size premultiplied RGBA or NULL */
/* id: the .desktop file name without .desktop */
struct app{char *id, *path, *name, *exec, *icon_name;unsigned char *icon;bool terminal;pid_t pid;int slot;};
int apps_load(struct app **list, int icon_size);
void apps_free(struct app *list, int n);
/* the names again in the language in use, after language= changed; the order stays */
void apps_rename(struct app *list, int n);
/* an icon by name (icon theme, pixmaps) or path, size x size premultiplied RGBA or NULL */
unsigned char *icon_load(const char *name, int size);
#endif
