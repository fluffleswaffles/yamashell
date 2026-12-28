// SPDX-License-Identifier: GPL-2.0-only
/* the wifi page: /usr/bin/wlan does the work */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "config.h"
#include "libryui.h"
#include "wlan.h"

#define NETS 32
#define SCAN_MS 15000
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))

struct net{char raw[136],name[40];int level;bool secure,usable,saved,current;};
struct job{char verb[8],raw[136],password[64];int code;};
static struct net nets[NETS];
static int nnets;
static char joining[136],picked[136];
static bool scanning,switching;
static uint32_t scanned;

bool wlan_present(void){return !access("/usr/bin/wlan",X_OK);}

static void read_state(char *buf,size_t n){
	FILE *f=fopen("/run/wlan/state","r");buf[0]=0;
	if(f){if(!fgets(buf,(int)n,f)){buf[0]=0;}fclose(f);buf[strcspn(buf,"\n")]=0;}
}

static void unescape(const char *s,char *out,size_t n){
	size_t k=0;
	while(*s && k+1<n){
		unsigned v;
		if(*s!='\\' || !s[1]){out[k++]=*s++;continue;}
		if(s[1]=='x' && sscanf(s+2,"%2x",&v)==1){out[k++]=v<32 ? '?' : (char)v;s+=4;continue;}
		out[k++]=s[1]=='"' || s[1]=='\\' ? s[1] : '?';s+=2;
	}
	out[k]=0;
}

static struct net *find(const char *raw){for(int i=0;i<nnets;i++){if(!strcmp(nets[i].raw,raw)){return &nets[i];}}return NULL;}

static struct net *add(const char *raw){
	struct net *w=find(raw);
	if(w || nnets==NETS || strlen(raw)>=sizeof(w->raw)){return w;}
	w=&nets[nnets++];*w=(struct net){.level=-200,.secure=true,.usable=true};
	strcpy(w->raw,raw);unescape(raw,w->name,sizeof(w->name));
	return w;
}

static int order(const void *a,const void *b){
	const struct net *x=a,*y=b;
	return x->current!=y->current ? y->current-x->current : y->level-x->level;
}

static void read_nets(const char *current){
	char line[400],*col[5];FILE *f;
	nnets=0;
	if((f=fopen("/run/wlan/scan","r"))){
		while(fgets(line,sizeof(line),f)){
			char *p=line;int n=0;line[strcspn(line,"\n")]=0;
			while(n<5 && (col[n]=strsep(&p,"\t"))){n++;}
			struct net *w=n==5 ? add(col[4]) : NULL;
			if(!w){continue;}
			w->level=atoi(col[2]);
			w->secure=strstr(col[3],"PSK") || strstr(col[3],"SAE") || strstr(col[3],"EAP") || strstr(col[3],"WEP");
			w->usable=!w->secure || strstr(col[3],"PSK");
		}
		fclose(f);
	}
	if((f=fopen("/run/wlan/saved","r"))){
		while(fgets(line,sizeof(line),f)){
			char *p=line;line[strcspn(line,"\n")]=0;
			strsep(&p,"\t");char *raw=strsep(&p,"\t");
			struct net *w=raw ? add(raw) : NULL;
			if(w){w->saved=true;}
		}
		fclose(f);
	}
	if(current && *current){struct net *w=find(current);if(w){w->current=true;}}
	qsort(nets,(size_t)nnets,sizeof(*nets),order);
}

static int run(const struct job *j){
	int in[2],out[2],code=1;char buf[16]="";
	if(pipe(in)){return 1;}
	if(pipe(out)){close(in[0]);close(in[1]);return 1;}
	pid_t pid=fork();
	if(!pid){
		setsid();dup2(in[0],0);dup2(out[1],1);close(in[0]);close(in[1]);close(out[0]);close(out[1]);
		execl("/bin/sh","sh","-c","/usr/bin/wlan \"$@\" >/dev/null 2>&1;echo $?","wlan",j->verb,j->raw[0] ? j->raw : NULL,(char *)NULL);
		_exit(127);
	}
	close(in[0]);close(out[1]);
	if(pid>0){
		if(j->password[0]){dprintf(in[1],"%s\n",j->password);}
		close(in[1]);
		ssize_t n=read(out[0],buf,sizeof(buf)-1);
		if(n>0){code=atoi(buf);}
	}
	else{close(in[1]);}
	close(out[0]);
	return code;
}

static void finished(void *data){
	struct job *j=data;
	if(!strcmp(j->verb,"scan")){scanning=false;scanned=ryui_ms();}
	else if(!strcmp(j->verb,"join")){
		joining[0]=0;
		if(j->code){
			char name[40];unescape(j->raw,name,sizeof(name));ryui_feel(RYUI_FEEL_REJECT);
			ryui_alert(name,j->code==3 ? _("Could not connect. Is the password right?") : _("Could not connect to this network."),NULL,0,NULL);
		}
		else{ryui_feel(RYUI_FEEL_CONFIRM);}
	}
	else{switching=false;scanned=0;}
	memset(j,0,sizeof(*j));free(j);
	ryui_refresh();
}

static void *worker(void *data){struct job *j=data;j->code=run(j);ryui_post(finished,j);return NULL;}

static bool start(const char *verb,const char *raw,const char *password){
	struct job *j=calloc(1,sizeof(*j));pthread_t t;
	if(!j){return false;}
	snprintf(j->verb,sizeof(j->verb),"%s",verb);snprintf(j->raw,sizeof(j->raw),"%s",raw);snprintf(j->password,sizeof(j->password),"%s",password);
	if(pthread_create(&t,NULL,worker,j)){free(j);return false;}
	pthread_detach(t);
	return true;
}

static void toggle(ryui_node *n,void *data){
	(void)n;(void)data;char v[8];
	if(switching){return;}
	bool on=!(config_get("wlan",v,sizeof(v)) && atoi(v));
	config_set("wlan",on ? "1" : "0");switching=start(on ? "on" : "off","","");
	ryui_feel(on ? RYUI_FEEL_ON : RYUI_FEEL_OFF);
}

static void join(const char *password){if(start("join",picked,password)){snprintf(joining,sizeof(joining),"%s",picked);ryui_refresh();}}

static bool password_done(int b,const char *text){
	if(b!=1){return false;}
	size_t n=strlen(text);
	if(n<8){ryui_ask_error(_("Use at least 8 characters"));return true;}
	join(text);
	return false;
}

static void saved_done(int b){
	const struct net *w=find(picked);
	if(b==1){start("forget",picked,"");}
	else if(b==2 && w && !w->current){join("");}
}

static void tap(ryui_node *n,void *data){
	(void)n;const struct net *w=&nets[INT(data)];
	if(joining[0]){return;}
	snprintf(picked,sizeof(picked),"%s",w->raw);
	if(w->saved){
		const char *buttons[]={_("Cancel"),_("Forget"),_("Connect")};
		ryui_alert(w->name,w->current ? _("The phone is connected to this network.") : _("This network is saved on the phone."),buttons,w->current ? 2 : 3,saved_done);
	}
	else if(!w->usable){ryui_alert(w->name,_("WPA3, company logins and WEP are not supported yet."),NULL,0,NULL);}
	else if(w->secure){const char *buttons[]={_("Cancel"),_("Connect")};ryui_ask(w->name,_("Enter the network's password."),buttons,2,RYUI_PASSWORD,63,password_done);}
	else{join("");}
}

const char *wlan_text(char *buf,size_t n){
	char s[160],name[40];read_state(s,sizeof(s));
	if(!strncmp(s,"connected ",10)){
		unescape(s+10,name,sizeof(name));
		snprintf(buf,n,_("Connected to %s"),name);
	}
	else if(!strcmp(s,"starting")){snprintf(buf,n,_("Turning on..."));}
	else if(!strcmp(s,"connecting")){snprintf(buf,n,_("Connecting..."));}
	else if(!strcmp(s,"on")){snprintf(buf,n,_("Not connected"));}
	else if(!strcmp(s,"failed")){snprintf(buf,n,_("Could not turn on"));}
	else{snprintf(buf,n,_("Off"));}
	return buf;
}

static void build(ryui_node *p,void *data){
	(void)data;char s[160],text[96],v[8];
	read_state(s,sizeof(s));
	ryui_node *r=ryui_row(p,_("Wi-Fi"),wlan_text(text,sizeof(text)));
	ryui_check(r,config_get("wlan",v,sizeof(v)) && atoi(v));ryui_on(r,toggle,NULL);
	if(strcmp(s,"on") && strncmp(s,"connect",7)){return;}
	if(!scanning && !switching && !joining[0] && (!scanned || ryui_ms()-scanned>SCAN_MS)){scanning=start("scan","","");}
	read_nets(!strncmp(s,"connected ",10) ? s+10 : NULL);
	ryui_section(p,_("Networks"));
	for(int i=0;i<nnets;i++){
		const struct net *w=&nets[i];
		const char *sub=!strcmp(w->raw,joining) ? _("Connecting...") : w->current ? _("Connected") : w->level<=-200 ? _("Saved, not in range") :
			w->saved ? _("Saved") : !w->usable ? _("Not supported") : w->secure ? _("Password needed") : _("Open");
		r=ryui_row(p,w->name,sub);ryui_icon(r,w->secure ? RYUI_I_LOCK : RYUI_I_WIFI);ryui_mark(r,w->current);ryui_on(r,tap,ARG(i));
		if(!w->usable || w->level<=-200){ryui_dim(r);}
	}
	if(!nnets){ryui_note(p,scanning || !scanned ? _("Looking for networks...") : _("No networks found"));}
}

void wlan_open(ryui_node *n,void *data){
	(void)n;(void)data;
	ryui_node *p=ryui_page(_("Wi-Fi"),false);
	ryui_page_build(p,build,NULL);ryui_page_poll(p,1000);
	ryui_push(p);
}
