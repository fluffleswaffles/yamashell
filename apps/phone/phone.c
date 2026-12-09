// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <time.h>
#include <linux/input.h>
#include "app.h"
#include "modem.h"
#include "contacts.h"
#include "calls.h"
#include "haptics.h"
#include "ryui.h"

enum{P_RECENT,P_CONTACTS,P_DIAL};
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))
static struct modem_job job={.fd=-1};
static struct contact contacts[512],recent[128];
static struct call_record records[128];
static uint32_t checked;
static int ncontacts,nrecent,picked=-1,editing=-1;
static char number[24],contact_name[128],contact_number[24],query[64];
static ryui_node *root;
static struct{pid_t pid;int out,in;char line[2100];unsigned used;bool request,replying;}ussd={.out=-1,.in=-1};
static pid_t helpers[8];
static char ussd_text[1100],ussd_status[160];

#define KEYS "123456789*0#"

static bool keypad(void){return app_h>app_w || !app_hardware_keyboard();}

static void history_path(char *path,size_t size){
	const char *data=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
	if(data && *data){snprintf(path,size,"%s/yamashell/calls",data);}
	else{snprintf(path,size,"%s/.local/share/yamashell/calls",home ? home : "/root");}
}

static void load_recent(void){
	int n=calls_load(records,128);if(!n){return;}nrecent=n;
	for(int i=0;i<n;i++){
		snprintf(recent[i].number,sizeof(recent[i].number),"%s",records[i].number);
		snprintf(recent[i].name,sizeof(recent[i].name),"%s",contacts_name(records[i].number));
	}
}

static void build_editor(ryui_node *p,void *data);

static void edit_contact(int index){
	editing=index;
	snprintf(contact_name,sizeof(contact_name),"%s",index<0 ? "" : contacts[index].name);
	snprintf(contact_number,sizeof(contact_number),"%s",index<0 ? "" : contacts[index].number);
	ryui_node *p=ryui_page(index<0 ? _("New contact") : _("Edit contact"),false);
	ryui_page_build(p,build_editor,NULL);ryui_push(p);
}

static void save_contact(ryui_node *n,void *data){
	(void)n;(void)data;
	const char *buttons[]={_("OK")};
	if(!modem_number(contact_number)){modal(_("Phone number"),_("Use an international number starting with +."),buttons,1,NULL);return;}
	int index=editing<0 ? ncontacts : editing;
	if(index>=512){modal(_("Contacts"),_("The contact list is full."),buttons,1,NULL);return;}
	struct contact old=contacts[index];
	snprintf(contacts[index].name,sizeof(contacts[index].name),"%s",*contact_name ? contact_name : contact_number);
	snprintf(contacts[index].number,sizeof(contacts[index].number),"%s",contact_number);
	if(!contacts_save(contacts,ncontacts+(editing<0))){contacts[index]=old;modal(_("Contacts"),_("Could not save the contact."),buttons,1,NULL);return;}
	ncontacts=contacts_load(contacts,512);ryui_back();
}

static void delete_contact(int answer){
	if(answer!=1 || editing<0 || editing>=ncontacts){return;}
	memmove(contacts+editing,contacts+editing+1,(ncontacts-editing-1)*sizeof(*contacts));
	bool saved=contacts_save(contacts,ncontacts-1);ncontacts=contacts_load(contacts,512);
	if(saved){ryui_back();}
	else{const char *buttons[]={_("OK")};modal(_("Contacts"),_("Could not delete the contact."),buttons,1,NULL);}
}

static void ask_delete(ryui_node *n,void *data){
	(void)n;(void)data;
	const char *buttons[]={_("Cancel"),_("Delete")};
	modal(_("Delete contact?"),_("This removes the contact from the phone, not from the SIM."),buttons,2,delete_contact);
}

static void build_editor(ryui_node *p,void *data){
	(void)data;
	ryui_autofocus(ryui_field(p,_("Name"),contact_name,sizeof(contact_name),_("Contact name"),NULL));
	ryui_input(ryui_field(p,_("Phone number"),contact_number,sizeof(contact_number),_("+ Phone number"),NULL),RYUI_PHONE);
	ryui_dock(p);
	ryui_node *bar=ryui_buttons(p);
	ryui_on(ryui_button(bar,RYUI_I_SAVE,_("Save"),RYUI_PRIMARY),save_contact,NULL);
	if(editing>=0){ryui_on(ryui_button(bar,RYUI_I_DELETE,_("Delete"),RYUI_NORMAL),ask_delete,NULL);}
}

static void dial_from(const char *n){snprintf(number,sizeof(number),"%s",n);ryui_tab_show(root,P_DIAL);}

static void contact_action(int answer){
	if(picked<0 || picked>=ncontacts){return;}
	if(answer==1){edit_contact(picked);}
	else if(answer==2){dial_from(contacts[picked].number);modem_job_start(&job,MODEM_CALL,number,NULL);}
}

static const char *helper(const char *name,char *path,size_t n){
	const char *directory="/usr/bin";
#ifdef YAMASHELL_HOST
	const char *mock=getenv("YAMASHELL_MODEM_HELPERS");if(mock && *mock){directory=mock;}
#endif
	snprintf(path,n,"%s/%s",directory,name);return path;
}

static void callctl(const char *command,const char *argument){
	unsigned slot=0;while(slot<8 && helpers[slot]){slot++;}if(slot==8){return;}
	char path[512];helper("modem-callctl",path,sizeof(path));
	pid_t pid=fork();if(pid<0){return;}
	if(!pid){
		int null=open("/dev/null",O_RDWR);if(null>=0){dup2(null,0);dup2(null,1);dup2(null,2);}
		char *const argv[]={path,(char *)command,(char *)argument,NULL};execv(path,argv);_exit(127);
	}
	helpers[slot]=pid;
}

/* the observer's first call: id and CALL_MODEM_STATUS (8 active, 12 held) */
static bool current_call(unsigned *id,unsigned *status){
	FILE *f=fopen("/run/rapuyama-modem/calls","r");if(!f){return false;}
	unsigned long stamp;bool ok=fscanf(f,"%lu %u %u",&stamp,id,status)==3 && *id>=1 && *id<=7;fclose(f);return ok;
}

static void hold(void){
	unsigned id,status;char text[4];if(!current_call(&id,&status) || (status!=8 && status!=12)){haptics_play(HAPTIC_REJECT);return;}
	snprintf(text,sizeof(text),"%u",id);callctl(status==12 ? "retrieve" : "hold",text);haptics_play(HAPTIC_CLICK);
}

/* a helper whose output ended: reaped now if it is gone, else by app_step's loop, never waited for */
static void reap(pid_t pid){
	if(pid<=0 || waitpid(pid,NULL,WNOHANG)==pid){return;}
	for(unsigned i=0;i<8;i++){if(!helpers[i]){helpers[i]=pid;return;}}
	kill(pid,SIGTERM);waitpid(pid,NULL,0);
}

static bool ussd_code(const char *s){size_t n=strlen(s);return n>=2 && (*s=='*' || *s=='#') && s[n-1]=='#';}

static void ussd_stop(void){
	if(ussd.in>=0){close(ussd.in);ussd.in=-1;}
	ussd.request=ussd.replying=false;
}

static void ussd_answer(int button){
	if(button==1){ussd.replying=true;dial_from("");}
	else{ussd_stop();}
}

/* stdin stays open: the network may ask again in the same session (the helper reads it only then) */
static void ussd_seen(int button){(void)button;}

static void ussd_start(void){
	int out[2],in[2];char path[512];helper("modem-ussd",path,sizeof(path));
	if(pipe2(out,O_CLOEXEC)){return;}
	if(pipe2(in,O_CLOEXEC)){close(out[0]);close(out[1]);return;}
	pid_t pid=fork();
	if(pid<0){close(out[0]);close(out[1]);close(in[0]);close(in[1]);return;}
	if(!pid){
		setsid();signal(SIGPIPE,SIG_DFL);
		dup2(in[0],0);dup2(out[1],1);dup2(out[1],2);
		char *const argv[]={path,number,NULL};execv(path,argv);_exit(127);
	}
	close(out[1]);close(in[0]);fcntl(out[0],F_SETFL,O_NONBLOCK);
	ussd.pid=pid;ussd.out=out[0];ussd.in=in[1];ussd.used=0;ussd.request=ussd.replying=false;
	snprintf(ussd_status,sizeof(ussd_status),_("Sending %s..."),number);
}

static void ussd_line(void){
	ussd.line[ussd.used]=0;ussd.used=0;
	char *text=strchr(ussd.line,' ');if(text){*text++=0;}else{text="";}
	const char *kind=ussd.line;
	if(strcmp(kind,"request") && strcmp(kind,"reply") && strcmp(kind,"notify") && strcmp(kind,"end") && strcmp(kind,"error")){return;}
	ussd_status[0]=0;
	unsigned at=0;
	for(const char *p=text;*p && at+1<sizeof(ussd_text);p++){
		if(*p=='\\' && (p[1]=='n' || p[1]=='\\')){ussd_text[at++]=p[1]=='n' ? '\n' : '\\';p++;}else{ussd_text[at++]=*p;}
	}
	ussd_text[at]=0;
	if(!strcmp(kind,"request")){
		ussd.request=true;const char *buttons[]={_("End"),_("Reply")};
		haptics_play(HAPTIC_NOTE);modal(_("Service message"),ussd_text,buttons,2,ussd_answer);
	}
	else if(!strcmp(kind,"reply") || !strcmp(kind,"notify") || (!strcmp(kind,"end") && *ussd_text) || !strcmp(kind,"error")){
		ussd.request=false;const char *buttons[]={_("OK")};
		haptics_play(strcmp(kind,"error") ? HAPTIC_NOTE : HAPTIC_REJECT);
		modal(strcmp(kind,"error") ? _("Service message") : _("Service code failed"),ussd_text,buttons,1,ussd_seen);
	}
	else if(!strcmp(kind,"end")){ussd_stop();}
}

static bool ussd_poll(void){
	if(ussd.out<0){return false;}
	char buffer[512];ssize_t n;bool changed=false;
	while((n=read(ussd.out,buffer,sizeof(buffer)))>0){
		for(ssize_t i=0;i<n;i++){
			if(buffer[i]=='\n'){ussd_line();changed=true;}else if(ussd.used<sizeof(ussd.line)-1){ussd.line[ussd.used++]=buffer[i];}
		}
	}
	if(n==0 || (n<0 && errno!=EAGAIN && errno!=EINTR)){
		close(ussd.out);ussd.out=-1;ussd_stop();
		reap(ussd.pid);ussd.pid=0;changed=true;
	}
	return changed;
}

static struct{pid_t pid;int out;unsigned used;char text[24576];}sim={.out=-1};
/* contacts from the SIM or a vCard file, merged into the list: existing ones are kept, duplicate numbers skipped */
static struct contact incoming[512];
static int nincoming;
static const char *import_title;

static void import_answer(int answer){
	if(answer!=1){return;}
	int total=ncontacts;const char *ok[]={_("OK")};
	for(int i=0;i<nincoming;i++){
		bool duplicate=false;
		for(int j=0;j<total;j++){if(!strcmp(incoming[i].number,contacts[j].number)){duplicate=true;break;}}
		if(duplicate){continue;}
		if(total==512){modal(import_title,_("The contact list is full. No changes were saved."),ok,1,NULL);return;}
		contacts[total++]=incoming[i];
	}
	if(!contacts_save(contacts,total)){modal(import_title,_("Could not save contacts. The existing file was not replaced."),ok,1,NULL);return;}
	char body[128];snprintf(body,sizeof(body),P_("Imported %d contact","Imported %d contacts",(unsigned long)(total-ncontacts)),total-ncontacts);
	ncontacts=contacts_load(contacts,512);modal(import_title,body,ok,1,NULL);
}

static void import_ask(const char *title,bool sim){
	char body[320];const char *buttons[]={_("Cancel"),_("Import")};
	if(sim){snprintf(body,sizeof(body),P_("Import %d SIM contact? Existing contacts are kept and duplicate numbers are skipped.","Import %d SIM contacts? Existing contacts are kept and duplicate numbers are skipped.",(unsigned long)nincoming),nincoming);}
	else{snprintf(body,sizeof(body),P_("Import %d phone number? Existing contacts are kept and duplicate numbers are skipped.","Import %d phone numbers? Existing contacts are kept and duplicate numbers are skipped.",(unsigned long)nincoming),nincoming);}
	import_title=title;modal(title,body,buttons,2,import_answer);
}

static void vcard_picked(const char *path){
	const char *ok[]={_("OK")};
	if(!(nincoming=contacts_read(path,incoming,512))){modal(_("Import vCard"),_("No readable vCard contacts were found."),ok,1,NULL);return;}
	import_ask(_("Import vCard"),false);
}

static void sim_done(void){
	char error[160]="";const char *ok[]={_("OK")};nincoming=0;
	for(char *line=strtok(sim.text,"\n");line;line=strtok(NULL,"\n")){
		unsigned record;int at=0;
		if(!strncmp(line,"error ",6) && !*error){snprintf(error,sizeof(error),"%s",line+6);continue;}
		if(sscanf(line,"entry %u %n",&record,&at)!=1 || !at || nincoming==254){continue;}
		char *number=line+at,*name=strchr(number,'\t');if(!name){continue;}*name++=0;
		struct contact *c=&incoming[nincoming];size_t n=0;
		for(const char *p=number;*p && n+1<sizeof(c->number);p++){if((*p>='0' && *p<='9') || (*p=='+' && !n)){c->number[n++]=*p;}}
		c->number[n]=0;if(n<2){continue;}
		snprintf(c->name,sizeof(c->name),"%s",*name ? name : c->number);nincoming++;
	}
	if(!nincoming){modal(_("SIM contacts"),*error ? error : _("The SIM has no contacts."),ok,1,NULL);return;}
	import_ask(_("SIM contacts"),true);
}

static bool sim_poll(void){
	if(sim.out<0){return false;}
	ssize_t n=0;
	while(sim.used+1<sizeof(sim.text) && (n=read(sim.out,sim.text+sim.used,sizeof(sim.text)-1-sim.used))>0){sim.used+=n;}
	if(n<0 && (errno==EAGAIN || errno==EINTR)){return false;}
	close(sim.out);sim.out=-1;reap(sim.pid);sim.pid=0;sim.text[sim.used]=0;sim_done();return true;
}

static void sim_start(void){
	int out[2];char path[512];helper("modem-sim",path,sizeof(path));
	if(sim.out>=0 || pipe2(out,O_CLOEXEC)){return;}
	pid_t pid=fork();
	if(pid<0){close(out[0]);close(out[1]);return;}
	if(!pid){
		int null=open("/dev/null",O_RDWR);if(null>=0){dup2(null,0);dup2(null,2);}
		dup2(out[1],1);char *const argv[]={path,"adn",NULL};execv(path,argv);_exit(127);
	}
	close(out[1]);fcntl(out[0],F_SETFL,O_NONBLOCK);sim.pid=pid;sim.out=out[0];sim.used=0;
}


/* the call button: end a call, answer the network, send a service code, or call */
static void call(void){
	if(job.running){modem_job_stop(&job);return;}
	if(ussd.replying){
		if(!*number){return;}
		char line[40];snprintf(line,sizeof(line),"%s\n",number);
		if(ussd.in<0 || write(ussd.in,line,strlen(line))<0){ussd_stop();return;}
		ussd.replying=ussd.request=false;snprintf(ussd_status,sizeof(ussd_status),_("Sending %s..."),number);number[0]=0;return;
	}
	if(ussd_code(number)){
		if(ussd.out>=0){haptics_play(HAPTIC_REJECT);return;}
		ussd_start();return;
	}
	if(!modem_dial_number(number)){
		const char *buttons[]={_("OK")};modal(_("Phone number"),_("Use 3 to 20 digits, or an international number starting with +."),buttons,1,NULL);return;
	}
	modem_job_start(&job,MODEM_CALL,number,NULL);
}

static void call_tap(ryui_node *n,void *data){(void)n;(void)data;haptics_play(HAPTIC_CLICK);call();}
static void hold_tap(ryui_node *n,void *data){(void)n;(void)data;hold();}
static void erase(ryui_node *n,void *data){(void)data;haptics_play(HAPTIC_CLICK);ryui_erase(ryui_parent(n));}
static void pick_recent(ryui_node *n,void *data){(void)n;dial_from(recent[INT(data)].number);}

static void pick_contact(ryui_node *n,void *data){
	(void)n;picked=INT(data);
	const char *buttons[]={_("Cancel"),_("Edit"),_("Call")};
	modal(contacts[picked].name,contacts[picked].number,buttons,3,contact_action);
}

static void new_contact(ryui_node *n,void *data){(void)n;(void)data;edit_contact(-1);}
static void sim_tap(ryui_node *n,void *data){(void)n;(void)data;sim_start();}

static void vcard_tap(ryui_node *n,void *data){
	(void)n;(void)data;
	static const char *const exts[]={".vcf"};
	ryui_pick_file(_("Import vCard"),getenv("HOME"),exts,1,vcard_picked);
}

static bool in_call(unsigned *status){unsigned id;return job.running && current_call(&id,status) && (*status==8 || *status==12);}

static void pad_key(ryui_node *n,void *data){
	(void)data;const char *s=ryui_typed(n);unsigned status;
	if(in_call(&status)){callctl("dtmf",s);return;}
	ryui_text(*s=='+' && *number ? "0" : s);
}

static void build_recent(ryui_node *v){
	for(int i=0;i<nrecent;i++){
		ryui_node *r;
		if(records[i].magic!=0x59434c31){r=ryui_row(v,recent[i].name,recent[i].number);}
		else{
			char stamp[40],detail[128],hm[8];time_t when=records[i].started;struct tm tm;localtime_r(&when,&tm);strftime(hm,sizeof(hm),"%H:%M",&tm);
			/* TRANSLATORS: a call's date and time: day, short month, time ("10 Dec 12:34") */
			snprintf(stamp,sizeof(stamp),_("%1$d %2$s %3$s"),tm.tm_mday,ryui_month_short(tm.tm_mon),hm);
			snprintf(detail,sizeof(detail),_("%1$s · %2$s"),_(call_result(records[i].result)),stamp);
			if(records[i].answered && records[i].ended>=records[i].answered){
				unsigned long long duration=records[i].ended-records[i].answered;
				snprintf(detail,sizeof(detail),_("%1$s · %2$s · %3$llu:%4$02llu"),_(call_result(records[i].result)),stamp,duration/60,duration%60);
			}
			r=ryui_row(v,recent[i].name,detail);
			if(records[i].result==CALL_MISSED){ryui_tint(r,RYUI_DANGER);}
		}
		ryui_icon(r,RYUI_I_CALL);ryui_on(r,pick_recent,ARG(i));
	}
	if(!nrecent){ryui_empty(v,RYUI_I_HISTORY,_("No recent calls"));}
}

/* the next code point lower-cased: ASCII, Latin-1 and Cyrillic, what names here are written in */
static uint32_t lower(const char **s){
	const unsigned char *p=(const unsigned char *)*s;uint32_t c=*p++;
	if(c>=0xc0){int n=c>=0xf0 ? 3 : c>=0xe0 ? 2 : 1;c&=0x3f>>n;while(n-- && (*p&0xc0)==0x80){c=c<<6|(*p++&0x3f);}}
	*s=(const char *)p;
	if((c>='A' && c<='Z') || (c>=0xc0 && c<=0xde && c!=0xd7) || (c>=0x410 && c<=0x42f)){return c+32;}
	if(c>=0x400 && c<=0x40f){return c+80;}
	return c;
}

static bool starts(const char *a,const char *b){
	while(*b){if(!*a || lower(&a)!=lower(&b)){return false;}}
	return true;
}

static bool has(const char *text,const char *q){
	for(;*text;lower(&text)){if(starts(text,q)){return true;}}
	return false;
}

/* digits match the number however it is spaced */
static bool dialled(const char *num,const char *q){
	char a[24],b[64];int n=0,m=0;
	for(;*num && n<23;num++){if(*num>='0' && *num<='9'){a[n++]=*num;}}
	for(;*q && m<63;q++){if(*q>='0' && *q<='9'){b[m++]=*q;}else if(*q!=' ' && *q!='-' && *q!='+'){return false;}}
	a[n]=b[m]=0;
	return m && strstr(a,b);
}

static void build_contacts(ryui_node *v){
	ryui_node *f=ryui_field(v,NULL,query,sizeof(query),_("Search contacts"),NULL);ryui_autofocus(f);
	if(*query){
		int found=0;
		for(int i=0;i<ncontacts;i++){
			if(!has(contacts[i].name,query) && !dialled(contacts[i].number,query)){continue;}
			ryui_node *r=ryui_row(v,contacts[i].name,contacts[i].number);ryui_icon(r,RYUI_I_PERSON);ryui_on(r,pick_contact,ARG(i));found++;
		}
		if(!found){ryui_empty(v,RYUI_I_CONTACTS,_("No contacts found"));}
		return;
	}
	ryui_node *r=ryui_row(v,_("New contact"),NULL);
	ryui_icon(r,RYUI_I_PERSON_ADD);ryui_on(r,new_contact,NULL);
	r=ryui_row(v,_("Import from SIM"),sim.out>=0 ? _("Reading the SIM...") : _("The SIM's phonebook"));
	ryui_icon(r,RYUI_I_SIM);
	if(sim.out>=0){ryui_dim(r);}else{ryui_on(r,sim_tap,NULL);}
	r=ryui_row(v,_("Import vCard file"),_("A .vcf file on the phone"));
	ryui_icon(r,RYUI_I_FILE);ryui_on(r,vcard_tap,NULL);
	if(ncontacts){char head[64];snprintf(head,sizeof(head),P_("%d contact","%d contacts",(unsigned long)ncontacts),ncontacts);ryui_section(v,head);}
	for(int i=0;i<ncontacts;i++){r=ryui_row(v,contacts[i].name,contacts[i].number);ryui_icon(r,RYUI_I_PERSON);ryui_on(r,pick_contact,ARG(i));}
}

static void build_dial(ryui_node *v){
	static const char *const alts[12]={[10]="+"};
	unsigned status=0;bool call_on=in_call(&status);
	ryui_node *f=ryui_field(v,NULL,number,sizeof(number),ussd.replying ? _("Reply") : _("+ Number"),NULL);
	ryui_input(f,RYUI_PHONE);ryui_size(f,RYUI_LARGE);ryui_autofocus(f);
	if(!job.running){
		ryui_node *b=ryui_button(f,RYUI_I_BACKSPACE,NULL,RYUI_PLAIN);
		ryui_on(b,erase,NULL);
		if(!*number){ryui_dim(b);}
	}
	const char *hint=call_on ? (status==12 ? _("On hold") : _("Keys send tones")) : job.running ? _("Calling...") : ussd.out>=0 && !ussd.replying && *ussd_status ? ussd_status : job.result ? _("Call unavailable") : NULL;
	if(hint){ryui_hint(v,hint);}
	if(keypad() && (!job.running || call_on)){ryui_on(ryui_pad(v,KEYS,job.running ? NULL : alts),pad_key,NULL);}
	if(!keypad()){return;}
	/* the call button spans the keypad's columns, hold sits beside it during a call */
	ryui_dock(v);
	ryui_node *bar=ryui_buttons(v);
	ryui_bar(bar,RYUI_MAIN);
	if(call_on){
		ryui_node *h=ryui_button(bar,status==12 ? RYUI_I_PLAY : RYUI_I_PAUSE,NULL,status==12 ? RYUI_PRIMARY : RYUI_NORMAL);
		ryui_compact(h);ryui_on(h,hold_tap,NULL);
	}
	ryui_on(ryui_button(bar,job.running ? RYUI_I_CALL_END : ussd.replying ? RYUI_I_SEND : RYUI_I_CALL,NULL,job.running ? RYUI_DANGER : RYUI_PRIMARY),call_tap,NULL);
}

static void build_root(ryui_node *p,void *data){
	(void)data;
	/* TRANSLATORS: the phone's tab labels: about 10 characters fit */
	build_recent(ryui_tab(p,RYUI_I_HISTORY,_("Recent")));
	/* TRANSLATORS: the phone's tab labels: about 10 characters fit */
	build_contacts(ryui_tab(p,RYUI_I_CONTACTS,_("Contacts")));
	/* TRANSLATORS: the phone's tab labels: about 10 characters fit */
	build_dial(ryui_tab(p,RYUI_I_DIALPAD,_("Dial")));
}

/* what the dial page shows from outside the app: a change rebuilds it */
static unsigned seen;

bool app_step(float dt){
	bool was=job.running,changed=ussd_poll();changed|=sim_poll();modem_job_poll(&job);
	for(int i=0;i<8;i++){if(helpers[i] && waitpid(helpers[i],NULL,WNOHANG)==helpers[i]){helpers[i]=0;}}
	if(was && !job.running && job.result){haptics_play(HAPTIC_REJECT);}
	if(app_ms()-checked>2000){checked=app_ms();ncontacts=contacts_load(contacts,512);load_recent();changed=true;}
	unsigned status=0,now=(job.running ? 1 : 0)|(job.result ? 2 : 0)|(sim.out>=0 ? 4 : 0)|(ussd.out>=0 ? 8 : 0)|(in_call(&status) ? 16 : 0)|status<<8;
	if(changed || now!=seen){seen=now;ryui_refresh();}
	if(job.running){app_wake(1000);}
	return ryui_step(dt) || changed || was!=job.running || ussd.out>=0 || sim.out>=0;
}

void app_key(uint32_t key){
	if(ryui_top()==root && (key==KEY_PICKUP_PHONE || key==KEY_PHONE)){
		if(ryui_tab_index(root)!=P_DIAL){ryui_key(KEY_OK);}
		if(ryui_tab_index(root)==P_DIAL){call();}
		return;
	}
	if(ryui_top()==root && key==KEY_ESC && (job.running || ussd.replying)){if(job.running){modem_job_stop(&job);}else{ussd_stop();}return;}
	ryui_key(key);
}

void app_text(const char *utf8){
	if(ryui_top()!=root){ryui_text(utf8);return;}
	unsigned status;
	if(in_call(&status) && status==8 && strlen(utf8)==1 && strchr(KEYS,*utf8)){callctl("dtmf",utf8);return;}
	if(job.running){return;}
	/* digits dial, letters look a contact up */
	int was=ryui_tab_index(root);
	if(was==P_CONTACTS){ryui_text(utf8);return;}
	ryui_tab_show(root,P_DIAL);
	if(ryui_text(utf8)){return;}
	ryui_tab_show(root,P_CONTACTS);
	if(!ryui_text(utf8)){ryui_tab_show(root,was);}
}

int main(void){
	umask(077);
	ncontacts=contacts_load(contacts,512);
	char path[768],line[64];history_path(path,sizeof(path));FILE *f=fopen(path,"r");
	if(f){while(fgets(line,sizeof(line),f)){line[strcspn(line,"\r\n")]=0;if(!modem_number(line)){continue;}if(nrecent==128){nrecent--;}memmove(recent+1,recent,nrecent*sizeof(*recent));nrecent++;snprintf(recent[0].number,sizeof(recent[0].number),"%.23s",line);snprintf(recent[0].name,sizeof(recent[0].name),"%s",line);}fclose(f);}
	load_recent();
	root=ryui_page(_("Phone"),true);
	ryui_page_build(root,build_root,NULL);ryui_push(root);
	int result=app_run(_("Phone"),"yamashell-phone");modem_job_close(&job);
	if(sim.out>=0){close(sim.out);kill(sim.pid,SIGTERM);waitpid(sim.pid,NULL,0);}
	if(ussd.out>=0){ussd_stop();close(ussd.out);if(ussd.pid>0){kill(ussd.pid,SIGTERM);waitpid(ussd.pid,NULL,0);}}
	return result;
}