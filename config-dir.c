// SPDX-License-Identifier: GPL-2.0-only
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "config.h"

bool config_dir(char *path,size_t n){
	const char *xdg=getenv("XDG_CONFIG_HOME"),*home=getenv("HOME");
	if(xdg && *xdg){snprintf(path,n,"%s",xdg);}
	else if(home && *home){snprintf(path,n,"%s/.config",home);}
	else{return false;}
	mkdir(path,0755);
	strncat(path,"/yamashell",n-strlen(path)-1);
	mkdir(path,0755);
	return true;
}
