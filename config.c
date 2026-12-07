// SPDX-License-Identifier: GPL-2.0-only
/* the file is rewritten whole into a temporary one and renamed over, so a crash or a reader
 * in another process never sees half of it */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <crypt.h>
#include "config.h"
#include "i18n.h"

#define LINE 512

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

static bool file(char *path,size_t n){
	if(!config_dir(path,n)){return false;}
	strncat(path,"/settings.conf",n-strlen(path)-1);
	return true;
}

/* the value if line is "key=..." */
static const char *match(const char *line,const char *key){
	size_t k=strlen(key);
	return !strncmp(line,key,k) && line[k]=='=' ? line+k+1 : NULL;
}

bool config_get(const char *key,char *val,size_t n){
	char path[300],line[LINE];const char *v;bool found=false;
	if(!file(path,sizeof(path))){return false;}
	FILE *f=fopen(path,"r");
	while(f && !found && fgets(line,sizeof(line),f)){
		if((v=match(line,key))){snprintf(val,n,"%.*s",(int)strcspn(v,"\n"),v);found=true;}
	}
	if(f){fclose(f);}
	return found;
}

void config_set(const char *key,const char *val){
	char path[300],tmp[320],line[LINE],old[LINE];const char *v;
	if(config_get(key,old,sizeof(old)) && !strcmp(old,val)){return;}
	if(!file(path,sizeof(path))){return;}
	snprintf(tmp,sizeof(tmp),"%s.%d",path,(int)getpid());
	FILE *in=fopen(path,"r"),*out=fopen(tmp,"w");
	if(!out){if(in){fclose(in);}return;}
	while(in && fgets(line,sizeof(line),in)){if(!(v=match(line,key))){fputs(line,out);}}
	fprintf(out,"%s=%s\n",key,val);
	if(in){fclose(in);}
	if(fclose(out) || rename(tmp,path)){unlink(tmp);}
}

int config_lock_kind(void){
	char v[16],h[8];
	if(!config_get("lock_secret",h,sizeof(h)) || h[0]!='$' || !config_get("lock_kind",v,sizeof(v))){return LOCK_NONE;}
	return !strcmp(v,"pin") ? LOCK_PIN : !strcmp(v,"password") ? LOCK_PASSWORD : LOCK_NONE;
}

bool config_lock_check(const char *input){
	char h[LINE];
	if(config_lock_kind()==LOCK_NONE){return true;}
	if(!config_get("lock_secret",h,sizeof(h))){return false;}
	const char *c=crypt(input,h);
	return c && c[0]=='$' && !strcmp(c,h);
}

bool config_lock_set(int kind,const char *input){
	static const char abc[]="./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	if(kind==LOCK_NONE){config_set("lock_kind","none");config_set("lock_secret","");config_set("lock_length","");return true;}
	unsigned char r[16];char salt[32];
	if(getrandom(r,sizeof(r),0)!=(ssize_t)sizeof(r)){return false;}
	memcpy(salt,"$6$",3);
	for(int i=0;i<16;i++){salt[3+i]=abc[r[i]&63];}
	salt[19]='$';salt[20]=0;
	const char *c=crypt(input,salt);
	if(!c || strncmp(c,"$6$",3)){return false;}
	config_set("lock_secret",c);
	config_set("lock_kind",kind==LOCK_PIN ? "pin" : "password");
	/* for unlocking on the last digit */
	char n[8];snprintf(n,sizeof(n),"%d",kind==LOCK_PIN ? (int)strlen(input) : 0);config_set("lock_length",n);
	return true;
}

uint64_t config_hash(const char *const *skip,int nskip){
	char path[300],line[LINE];uint64_t h=1469598103934665603ULL;
	if(!file(path,sizeof(path))){return 0;}
	FILE *f=fopen(path,"r");
	if(!f){return 0;}
	while(fgets(line,sizeof(line),f)){
		bool skipped=false;
		for(int i=0;i<nskip && !skipped;i++){skipped=match(line,skip[i])!=NULL;}
		for(const unsigned char *p=(const unsigned char *)line;!skipped && *p;p++){h=(h^*p)*1099511628211ULL;}
	}
	fclose(f);
	return h;
}

const char *config_device(void){
	char c[256]={0};size_t len=0;
	FILE *f=fopen("/sys/firmware/devicetree/base/compatible","r");
	if(f){len=fread(c,1,sizeof(c)-1,f);fclose(f);}
	for(char *p=c;p<c+len;p+=strlen(p)+1){
		if(!strcmp(p,"nokia,n8")){return "n8";}
		if(!strcmp(p,"nokia,e7")){return "e7";}
	}
	return "e6";
}

bool config_aod(void){
	char v[8];
	if(config_get("aod",v,sizeof(v))){return atoi(v)!=0;}
	return strcmp(config_device(),"e6")!=0;
}

const int scales[NSCALES]={85,100,115,130};
float config_scale(void){
	char v[8];
	if(config_get("scale",v,sizeof(v))){for(int i=0;i<NSCALES;i++){if(atoi(v)==scales[i]){return scales[i]/100.f;}}}
	return 1;
}

const struct accent accents[NACCENTS]={
	{"sky",N_("Sky blue"),0x3cb2ff,0x0b72c9},
	{"mustard",N_("Mustard yellow"),0xffb617,0xc47d00},
	{"emerald",N_("Emerald green"),0x6d9938,0x446b1f},
	{"purple",N_("Deep purple"),0x662f6b,0x3b1740},
	{"crimson",N_("Crimson pink"),0xe04d67,0xa52d48},
};
uint32_t theme_accent=0x3cb2ff,theme_accent2=0x0b72c9,theme_select=0x194a6b,theme_select2=0x042f54;

int theme_accent_index(void){
	char v[24];int i;
	if(!config_get("accent",v,sizeof(v))){return 0;}
	for(i=0;i<NACCENTS;i++){if(!strcmp(v,accents[i].key)){return i;}}
	return 0;
}

static uint32_t dim(uint32_t c){
	return ((c>>16&255)*42/100)<<16 | ((c>>8&255)*42/100)<<8 | (c&255)*42/100;
}

void theme_load(void){
	int i=theme_accent_index();
	theme_accent=accents[i].top;theme_accent2=accents[i].bottom;
	theme_select=dim(theme_accent);theme_select2=dim(theme_accent2);
}
