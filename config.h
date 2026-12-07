// SPDX-License-Identifier: GPL-2.0-only
/* the settings that outlive a reboot: key=value lines in $XDG_CONFIG_HOME/yamashell/settings.conf,
 * shared by the shell and the system apps */
#ifndef CONFIG_H
#define CONFIG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* directory. false without $HOME */
bool config_dir(char *path,size_t n);
/* false when the key isn't set */
bool config_get(const char *key,char *val,size_t n);
void config_set(const char *key,const char *val);
/* "e6", "n8" or "e7" from the devicetree */
const char *config_device(void);
/* aod key */
bool config_aod(void);

enum{LOCK_NONE,LOCK_PIN,LOCK_PASSWORD};
int config_lock_kind(void);
bool config_lock_check(const char *input);
bool config_lock_set(int kind,const char *input);
#define PIN_MIN 4
#define PIN_MAX 5

uint64_t config_hash(const char *const *skip,int nskip);

#define NSCALES 4
extern const int scales[NSCALES];
float config_scale(void);
struct accent{const char *key,*name;uint32_t top,bottom;};
#define NACCENTS 5
extern const struct accent accents[NACCENTS];
extern uint32_t theme_accent,theme_accent2,theme_select,theme_select2;
int theme_accent_index(void);
void theme_load(void);
#endif
