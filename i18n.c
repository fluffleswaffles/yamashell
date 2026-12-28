// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#if __has_include(<libintl.h>)
#include <libintl.h>
#else
/* musl has gettext in libc, alpine ships its header in another package */
char *dgettext(const char *domain,const char *msgid);
char *dngettext(const char *domain,const char *one,const char *many,unsigned long n);
char *bindtextdomain(const char *domain,const char *dir);
char *bind_textdomain_codeset(const char *domain,const char *codeset);
#endif
#include "config.h"
#include "i18n.h"

#define DOMAIN "yamashell"
#ifndef LOCALEDIR
#define LOCALEDIR "/usr/share/locale"
#endif

static char lang[16];
static bool loaded;

static void bind_domain(const char *domain,const char *dir){
	const char *env=getenv("YAMASHELL_LOCALEDIR");
	bindtextdomain(domain,dir ? dir : env && *env ? env : LOCALEDIR);
	bind_textdomain_codeset(domain,"UTF-8");
}

void i18n_load(void){
	char v[16]="";
	loaded=true;
	if(!config_get("language",v,sizeof(v)) || !*v){snprintf(v,sizeof(v),"en");}
	for(char *c=v;*c;c++){if(!isalnum((unsigned char)*c) && *c!='_' && *c!='-'){snprintf(v,sizeof(v),"en");break;}}
	if(!strcmp(v,lang)){return;}
	snprintf(lang,sizeof(lang),"%s",v);
	bind_domain(DOMAIN,NULL);
	/* musl takes any name for LC_MESSAGES; glibc only installed ones, and ignores LANGUAGE under C.UTF-8.
	 * setlocale also drops glibc's cached lookups */
	setenv("LANGUAGE",lang,1);
	if(!setlocale(LC_MESSAGES,lang)){
		const char *l=setlocale(LC_MESSAGES,"");
		/* glibc ignores LANGUAGE under C, POSIX and C.UTF-8: use an installed UTF-8 locale instead */
		if(!l || !strcmp(l,"C") || !strcmp(l,"POSIX") || !strcmp(l,"C.UTF-8")){if(!setlocale(LC_MESSAGES,"en_US.UTF-8")){setlocale(LC_MESSAGES,"C.UTF-8");}}
	}
}

const char *i18n_language(void){if(!loaded){i18n_load();}return lang;}

const char *i18n(const char *msgid){
	if(!msgid || !*msgid){return msgid;}
	if(!loaded){i18n_load();}
	return dgettext(DOMAIN,msgid);
}

const char *i18n_domain(const char *domain,const char *msgid){
	if(!msgid || !*msgid){return msgid;}
	if(!loaded){i18n_load();}
	return dgettext(domain,msgid);
}

void i18n_bind(const char *domain,const char *dir){if(!loaded){i18n_load();}bind_domain(domain,dir);}

const char *i18n_domain_n(const char *domain,const char *one,const char *many,unsigned long n){
	if(!loaded){i18n_load();}
	return dngettext(domain,one,many,n);
}

const char *i18n_n(const char *one,const char *many,unsigned long n){
	if(!loaded){i18n_load();}
	return dngettext(DOMAIN,one,many,n);
}

const char *i18n_weekday(int wday,bool short_name){
	/* TRANSLATORS: the day on its own, as in "Thursday, 10 December" */
	static const char *const days[]={N_("Sunday"),N_("Monday"),N_("Tuesday"),N_("Wednesday"),N_("Thursday"),N_("Friday"),N_("Saturday")};
	/* TRANSLATORS: a day in an alarm's repeat list: "Mon, Wed, Fri" */
	static const char *const shorts[]={N_("Sun"),N_("Mon"),N_("Tue"),N_("Wed"),N_("Thu"),N_("Fri"),N_("Sat")};
	if(wday<0 || wday>6){return "";}
	return i18n(short_name ? shorts[wday] : days[wday]);
}

const char *i18n_month(int mon){
	/* TRANSLATORS: the month as it reads after the day in a date, "10 December" (genitive in many languages) */
	static const char *const months[]={N_("January"),N_("February"),N_("March"),N_("April"),N_("May"),N_("June"),N_("July"),
		N_("August"),N_("September"),N_("October"),N_("November"),N_("December")};
	if(mon<0 || mon>11){return "";}
	return i18n(months[mon]);
}

const char *i18n_month_short(int mon){
	/* TRANSLATORS: the month abbreviated to fit a narrow date, "10 Dec" */
	static const char *const months[]={N_("Jan"),N_("Feb"),N_("Mar"),N_("Apr"),N_("May"),N_("Jun"),N_("Jul"),
		N_("Aug"),N_("Sep"),N_("Oct"),N_("Nov"),N_("Dec")};
	if(mon<0 || mon>11){return "";}
	return i18n(months[mon]);
}
