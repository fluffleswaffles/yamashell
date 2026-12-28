// SPDX-License-Identifier: GPL-2.0-only
/* i18n.h over libryui.h: the modules an app shares with the shell get their text in the language libryui uses */
#define _GNU_SOURCE
#include <locale.h>
#include <stdlib.h>
#if __has_include(<libintl.h>)
#include <libintl.h>
#else
char *dgettext(const char *domain,const char *msgid);
#endif
#include "libryui.h"
#include "i18n.h"

const char *i18n(const char *msgid){return ryui_tr(msgid);}
const char *i18n_n(const char *one,const char *many,unsigned long n){return ryui_tr_n(one,many,n);}
const char *i18n_domain(const char *domain,const char *msgid){return msgid && *msgid ? dgettext(domain,msgid) : msgid;}
const char *i18n_language(void){
	const char *l=getenv("LANGUAGE");
	if(!l || !*l){l=setlocale(LC_MESSAGES,NULL);}
	return l ? l : "en";
}
