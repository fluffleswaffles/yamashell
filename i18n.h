// SPDX-License-Identifier: GPL-2.0-only
/* text in the system language (language= in settings.conf): the C library's gettext over the catalogs built from po/,
 * loaded on the first lookup. English is the source text, a missing catalog or entry shows it unchanged */
#ifndef I18N_H
#define I18N_H
#include <stdbool.h>

/* format_arg: the compiler checks printf arguments against the English */
const char *i18n(const char *msgid) __attribute__((format_arg(1)));
/* one or many by n, as the language counts ("%d contact" / "%d contacts") */
const char *i18n_n(const char *one,const char *many,unsigned long n) __attribute__((format_arg(1),format_arg(2)));
/* language= changed: the lookups after this use the new one */
void i18n_load(void);
/* msgid from another catalog in the language in use: an app's .desktop Name with X-GNOME-Gettext-Domain */
const char *i18n_domain(const char *domain,const char *msgid) __attribute__((format_arg(2)));
const char *i18n_domain_n(const char *domain,const char *one,const char *many,unsigned long n) __attribute__((format_arg(2),format_arg(3)));
void i18n_bind(const char *domain,const char *dir);
/* "en", "ru": the language in use */
const char *i18n_language(void);
/* 0 Sunday as in struct tm; short is "Mon" */
const char *i18n_weekday(int wday,bool short_name);
/* 0 January as in struct tm, the form it takes in a date ("10 December") */
const char *i18n_month(int mon);
/* 0 January as in struct tm, the short form a narrow date uses ("10 Dec") */
const char *i18n_month_short(int mon);

#ifndef _
#define _(s) i18n(s)
/* marked for translation but looked up later with _(): text in a static table */
#define N_(s) (s)
#define P_(one,many,n) i18n_n(one,many,n)
#endif
#endif
