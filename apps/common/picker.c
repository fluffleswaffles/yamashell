// SPDX-License-Identifier: GPL-2.0-only
/* ryui_pick_file: one page that walks folders, folders first, then the files with the wanted extensions */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "app.h"
#include "i18n.h"
#include "ryui.h"

#define ENTRIES 256
#define EXTS 8
#define INT(p) ((int)(intptr_t)(p))
struct entry{char name[256];bool dir;};
static struct{char dir[768],exts[EXTS][16];int nexts,n;bool failed;struct entry *e;void (*picked)(const char *);ryui_node *page;}pk;

static int order(const void *a,const void *b){
	const struct entry *x=a,*y=b;
	return x->dir!=y->dir ? (x->dir ? -1 : 1) : strcasecmp(x->name,y->name);
}

static bool wanted(const char *name){
	const char *x=strrchr(name,'.');
	for(int i=0;x && i<pk.nexts;i++){if(!strcasecmp(x,pk.exts[i])){return true;}}
	return !pk.nexts;
}

static void load(void){
	DIR *d=opendir(pk.dir);struct dirent *e;
	pk.n=0;pk.failed=!d;
	while(d && pk.n<ENTRIES && (e=readdir(d))){
		struct stat st;
		if(e->d_name[0]=='.' || fstatat(dirfd(d),e->d_name,&st,AT_SYMLINK_NOFOLLOW)){continue;}
		bool dir=S_ISDIR(st.st_mode);
		if(!dir && !(S_ISREG(st.st_mode) && wanted(e->d_name))){continue;}
		snprintf(pk.e[pk.n].name,sizeof(pk.e[pk.n].name),"%s",e->d_name);pk.e[pk.n++].dir=dir;
	}
	if(d){closedir(d);}
	qsort(pk.e,(size_t)pk.n,sizeof(*pk.e),order);
	if(pk.page){ryui_scroll_to(pk.page,0);}
}

static void up(ryui_node *n,void *data){
	(void)n;(void)data;
	char *p=strrchr(pk.dir,'/');
	if(p==pk.dir){pk.dir[1]=0;}else if(p){*p=0;}
	load();
}

static void open_entry(ryui_node *n,void *data){
	(void)n;int i=INT(data);char path[1024];
	if(snprintf(path,sizeof(path),"%s%s%s",pk.dir,strcmp(pk.dir,"/") ? "/" : "",pk.e[i].name)>=(int)sizeof(path)){return;}
	if(pk.e[i].dir){
		if(strlen(path)<sizeof(pk.dir)){memcpy(pk.dir,path,strlen(path)+1);load();}
		return;
	}
	void (*picked)(const char *)=pk.picked;
	ryui_back();picked(path);
}

static void build(ryui_node *p,void *data){
	(void)data;
	ryui_section(p,pk.dir);
	if(strcmp(pk.dir,"/")){ryui_node *r=ryui_row(p,_("Parent folder"),NULL);ryui_icon(r,RYUI_I_PARENT);ryui_on(r,up,NULL);}
	for(int i=0;i<pk.n;i++){ryui_node *r=ryui_row(p,pk.e[i].name,NULL);ryui_icon(r,pk.e[i].dir ? RYUI_I_FOLDER : RYUI_I_FILE);ryui_on(r,open_entry,(void *)(intptr_t)i);}
	if(!pk.n){ryui_empty(p,RYUI_I_FOLDER,pk.failed ? _("Could not open this folder") : _("No files here"));}
}

static void closed(ryui_node *p,void *data){(void)p;(void)data;free(pk.e);pk.e=NULL;pk.page=NULL;}

void ryui_pick_file(const char *title,const char *dir,const char *const *exts,int nexts,void (*picked)(const char *path)){
	free(pk.e);
	if(!(pk.e=calloc(ENTRIES,sizeof(*pk.e)))){return;}
	snprintf(pk.dir,sizeof(pk.dir),"%s",dir && *dir ? dir : "/");
	pk.nexts=nexts<EXTS ? nexts : EXTS;
	for(int i=0;i<pk.nexts;i++){snprintf(pk.exts[i],sizeof(pk.exts[i]),"%s",exts[i]);}
	pk.picked=picked;pk.page=NULL;
	load();
	pk.page=ryui_page(title,false);
	ryui_page_build(pk.page,build,NULL);ryui_page_closed(pk.page,closed,NULL);
	ryui_push(pk.page);
}
