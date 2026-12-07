// SPDX-License-Identifier: GPL-2.0-only
/* brightness: the first /sys/class/backlight device (rapuyama-vc on the E6, DCS 0x51 to the panel).
 * volumes: the PCM backend copies them onto its ALSA softvol controls. vibra: haptics.c scales by it */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include "level.h"
#include "config.h"

#define BACKLIGHT "/sys/class/backlight"

static int read_int(const char *path){
	int v=-1;FILE *f=fopen(path,"r");
	if(f){if(fscanf(f,"%d",&v)!=1){v=-1;}fclose(f);}
	return v;
}

static void write_int(const char *path,int v){
	FILE *f=fopen(path,"w");
	if(f){fprintf(f,"%d\n",v);fclose(f);}
}

static int backlight(const char *name,char *path,size_t n){
	DIR *d=opendir(BACKLIGHT);struct dirent *e;int ok=0;
	while(d && !ok && (e=readdir(d))){
		if(e->d_name[0]=='.'){continue;}
		snprintf(path,n,BACKLIGHT "/%s/%s",e->d_name,name);ok=1;
	}
	if(d){closedir(d);}
	return ok;
}

const char *const level_keys[LEVEL_COUNT]={"brightness","volume","vibra_strength","ring_volume","notification_volume","alarm_volume"};

int level_get(int which){
	char path[300];int v,max;
	/* shortcut */
	if(which!=LEVEL_BRIGHTNESS){v=config_get(level_keys[which],path,sizeof(path)) ? atoi(path) : 50;return v<0 ? 0 : v>100 ? 100 : v;}
	if(!backlight("max_brightness",path,sizeof(path)) || (max=read_int(path))<=0){return -1;}
	/* the saved value, the panel may be dimmed for idle right now */
	if(config_get(level_keys[which],path,sizeof(path))){v=atoi(path);return v<0 ? 0 : v>100 ? 100 : v;}
	backlight("brightness",path,sizeof(path));
	v=read_int(path);
	return v<0 ? -1 : (v*100+max/2)/max;
}

void level_set(int which,int pct){
	char path[300];int max;
	pct=pct<0 ? 0 : pct>100 ? 100 : pct;
	if(which==LEVEL_BRIGHTNESS && pct<MIN_BRIGHTNESS){pct=MIN_BRIGHTNESS;}
	snprintf(path,sizeof(path),"%d",pct);
	config_set(level_keys[which],path);
	if(which!=LEVEL_BRIGHTNESS){return;}
	if(!backlight("max_brightness",path,sizeof(path)) || (max=read_int(path))<=0){return;}
	backlight("brightness",path,sizeof(path));
	write_int(path,(pct*max+50)/100);
}

void level_preview(int which,int pct){
	static int max;static char path[300];
	if(which!=LEVEL_BRIGHTNESS){level_set(which,pct);return;}
	if(max<=0 && (!backlight("max_brightness",path,sizeof(path)) || (max=read_int(path))<=0 || !backlight("brightness",path,sizeof(path)))){max=0;return;}
	pct=pct<MIN_BRIGHTNESS ? MIN_BRIGHTNESS : pct>100 ? 100 : pct;
	write_int(path,(pct*max+50)/100);
}

void level_restore(void){
	char v[16];
	if(config_get(level_keys[LEVEL_BRIGHTNESS],v,sizeof(v))){level_set(LEVEL_BRIGHTNESS,atoi(v));}
}
