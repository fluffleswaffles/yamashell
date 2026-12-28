// SPDX-License-Identifier: GPL-2.0-only
/* the bluetooth page: /usr/bin/bt switches it, bluez does the rest ovre the system bus */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <systemd/sd-bus.h>
#include "bt.h"
#include "config.h"
#include "obex.h"

#ifndef BT_RUN
#define BT_RUN "/run/bt"
#endif
#ifndef BT_CMD
#define BT_CMD "/usr/bin/bt"
#endif
#define BLUEZ "org.bluez"
#define HCI "/org/bluez/hci0"
#define ADAPTER "org.bluez.Adapter1"
#define DEVICE "org.bluez.Device1"
#define AGENT "/org/yamashell/agent"
#define DEVS 32
#define FRONT_MS 4000
#define VISIBLE_S 60
#define PAIR_US 90000000ull
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))

struct dev{char path[64],name[64],icon[24];bool paired,connected,named;int rssi;};
struct list{struct dev dev[DEVS];int n;char name[64];bool ready;};
enum ask{ASK_CONFIRM,ASK_ALLOW,ASK_PIN,ASK_PASSKEY,ASK_SHOW,ASK_CANCEL};
struct question{enum ask kind;unsigned id;char name[64],code[20];};
struct result{char name[64];bool pairing,ok,refused;};
enum op{OP_FRONT,OP_PAIR,OP_CONNECT,OP_DISCONNECT,OP_FORGET,OP_ANSWER,OP_QUIT};
struct cmd{enum op op;unsigned id;bool yes;char text[64];};

static struct list list;
static int cmds=-1;
static bool opened,switching;
static char busy[64],picked[64];
static struct question asked;
static bool asking;

static struct{
	sd_bus *bus;int in;struct list list;uint32_t front,armed;bool visible,agent,found,refused;
	sd_bus_message *held;enum ask kind;unsigned id;
	char pairing[64],trust[64];
}w;

bool bt_present(void){return !access(BT_CMD,X_OK);}

static uint32_t now_ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint32_t)(t.tv_sec*1000+t.tv_nsec/1000000);}

static void read_state(char *buf,size_t n){
	FILE *f=fopen(BT_RUN "/state","r");buf[0]=0;
	if(f){if(!fgets(buf,(int)n,f)){buf[0]=0;}fclose(f);buf[strcspn(buf,"\n")]=0;}
}

static bool is_on(void){char s[16];read_state(s,sizeof(s));return !strcmp(s,"on");}
static bool wanted(void){char v[8];return config_get("bluetooth",v,sizeof(v)) && atoi(v);}


static void post(void (*fn)(void *),const void *data,size_t n){void *p=malloc(n);if(p){memcpy(p,data,n);ryui_post(fn,p);}}

static struct dev *dev_at(const char *path){for(int i=0;i<w.list.n;i++){if(!strcmp(w.list.dev[i].path,path)){return &w.list.dev[i];}}return NULL;}

static void got_question(void *data);
static void got_result(void *data);
static void got_list(void *data);

static void drop_question(void){
	if(w.held){w.held=sd_bus_message_unref(w.held);}
	struct question q={.kind=ASK_CANCEL,.id=w.id};post(got_question,&q,sizeof(q));
}

static void ask(sd_bus_message *m,enum ask kind,const char *path,const char *code){
	struct question q={.kind=kind,.id=++w.id};const struct dev *d=dev_at(path);
	snprintf(q.name,sizeof(q.name),"%s",d ? d->name : _("Bluetooth device"));snprintf(q.code,sizeof(q.code),"%s",code);
	if(w.held){sd_bus_reply_method_errorf(w.held,"org.bluez.Error.Canceled","replaced");sd_bus_message_unref(w.held);w.held=NULL;}
	if(kind!=ASK_SHOW){w.held=sd_bus_message_ref(m);w.kind=kind;}
	if(kind!=ASK_SHOW || !*w.trust){snprintf(w.trust,sizeof(w.trust),"%s",path);}
	post(got_question,&q,sizeof(q));
}

static bool in_front(void){return now_ms()-w.front<FRONT_MS;}

static int agent_call(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;const char *member=sd_bus_message_get_member(m),*path="",*pin="";char code[20]="";uint32_t key=0;uint16_t typed=0;
	if(!strcmp(member,"Release")){w.agent=false;return sd_bus_reply_method_return(m,"");}
	if(!strcmp(member,"Cancel")){drop_question();return sd_bus_reply_method_return(m,"");}
	int r=sd_bus_message_read(m,"o",&path);
	if(r<0){return r;}
	if(!strcmp(member,"AuthorizeService")){
		const struct dev *d=dev_at(path);
		if(d && d->paired){return sd_bus_reply_method_return(m,"");}
		return sd_bus_error_set(e,"org.bluez.Error.Rejected","not paired");
	}
	if(!in_front()){return sd_bus_error_set(e,"org.bluez.Error.Rejected","nobody is looking");}
	if(!strcmp(member,"RequestConfirmation")){
		if((r=sd_bus_message_read(m,"u",&key))<0){return r;}
		snprintf(code,sizeof(code),"%06u",key);ask(m,ASK_CONFIRM,path,code);return 1;
	}
	if(!strcmp(member,"RequestAuthorization")){ask(m,ASK_ALLOW,path,"");return 1;}
	if(!strcmp(member,"RequestPinCode")){ask(m,ASK_PIN,path,"");return 1;}
	if(!strcmp(member,"RequestPasskey")){ask(m,ASK_PASSKEY,path,"");return 1;}
	if(!strcmp(member,"DisplayPinCode")){
		if((r=sd_bus_message_read(m,"s",&pin))<0){return r;}
		snprintf(code,sizeof(code),"%s",pin);
	}
	else{
		if((r=sd_bus_message_read(m,"uq",&key,&typed))<0){return r;}
		snprintf(code,sizeof(code),"%06u",key);
	}
	/* that's basically self-documenting */
	if(!typed){ask(m,ASK_SHOW,path,code);}
	return sd_bus_reply_method_return(m,"");
}

static const sd_bus_vtable agent_table[]={
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Release","","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Cancel","","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RequestPinCode","o","s",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("DisplayPinCode","os","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RequestPasskey","o","u",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("DisplayPasskey","ouq","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RequestConfirmation","ou","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RequestAuthorization","o","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("AuthorizeService","os","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};

static bool call(const char *path,const char *iface,const char *member){return sd_bus_call_method(w.bus,BLUEZ,path,iface,member,NULL,NULL,"")>=0;}
static bool set_bool(const char *path,const char *iface,const char *prop,int v){return sd_bus_set_property(w.bus,BLUEZ,path,iface,prop,NULL,"b",v)>=0;}

static int read_string(sd_bus_message *m,char *out,size_t n){
	const char *s;int r=sd_bus_message_read(m,"v","s",&s);
	if(r>=0){snprintf(out,n,"%s",s);}
	return r;
}

static int read_props(sd_bus_message *m,struct dev *d,char *alias,size_t n){
	int r=sd_bus_message_enter_container(m,'a',"{sv}");
	while(r>=0 && (r=sd_bus_message_enter_container(m,'e',"sv"))>0){
		const char *key;int b;int16_t rssi;
		if((r=sd_bus_message_read(m,"s",&key))<0){return r;}
		if(!strcmp(key,"Alias")){r=read_string(m,alias,n);}
		else if(d && !strcmp(key,"Name")){d->named=true;r=sd_bus_message_skip(m,"v");}
		else if(d && !strcmp(key,"Icon")){r=read_string(m,d->icon,sizeof(d->icon));}
		else if(d && !strcmp(key,"Paired")){r=sd_bus_message_read(m,"v","b",&b);d->paired=b;}
		else if(d && !strcmp(key,"Connected")){r=sd_bus_message_read(m,"v","b",&b);d->connected=b;}
		else if(d && !strcmp(key,"RSSI")){r=sd_bus_message_read(m,"v","n",&rssi);d->rssi=rssi;}
		else{r=sd_bus_message_skip(m,"v");}
		if(r<0){return r;}
		r=sd_bus_message_exit_container(m);
	}
	return r<0 ? r : sd_bus_message_exit_container(m);
}

static int order(const void *a,const void *b){
	const struct dev *x=a,*y=b;
	if(x->connected!=y->connected){return y->connected-x->connected;}
	if(x->paired!=y->paired){return y->paired-x->paired;}
	if(x->named!=y->named){return y->named-x->named;}
	return strcmp(x->name,y->name) ? strcmp(x->name,y->name) : strcmp(x->path,y->path);
}

static bool read_objects(void){
	sd_bus_message *m=NULL;struct list l={0};const char *path,*iface;
	int r=sd_bus_call_method(w.bus,BLUEZ,"/","org.freedesktop.DBus.ObjectManager","GetManagedObjects",NULL,&m,"");
	if(r<0){return false;}
	r=sd_bus_message_enter_container(m,'a',"{oa{sa{sv}}}");
	while(r>=0 && (r=sd_bus_message_enter_container(m,'e',"oa{sa{sv}}"))>0){
		if((r=sd_bus_message_read(m,"o",&path))<0 || (r=sd_bus_message_enter_container(m,'a',"{sa{sv}}"))<0){break;}
		while((r=sd_bus_message_enter_container(m,'e',"sa{sv}"))>0){
			if((r=sd_bus_message_read(m,"s",&iface))<0){break;}
			if(!strcmp(path,HCI) && !strcmp(iface,ADAPTER)){l.ready=true;r=read_props(m,NULL,l.name,sizeof(l.name));}
			else if(!strcmp(iface,DEVICE) && l.n<DEVS && strlen(path)<sizeof(l.dev[0].path)){
				struct dev *d=&l.dev[l.n++];strcpy(d->path,path);r=read_props(m,d,d->name,sizeof(d->name));
			}
			else{r=sd_bus_message_skip(m,"a{sv}");}
			if(r<0 || (r=sd_bus_message_exit_container(m))<0){break;}
		}
		if(r<0 || (r=sd_bus_message_exit_container(m))<0){break;}
		r=sd_bus_message_exit_container(m);
	}
	sd_bus_message_unref(m);
	if(r<0){return false;}
	qsort(l.dev,(size_t)l.n,sizeof(*l.dev),order);
	if(memcmp(&l,&w.list,sizeof(l))){w.list=l;post(got_list,&l,sizeof(l));}
	return l.ready;
}

static void lost(void){
	w.agent=w.visible=w.found=false;w.pairing[0]=w.trust[0]=0;
	if(w.held){w.held=sd_bus_message_unref(w.held);}
	if(w.bus){w.bus=sd_bus_close_unref(w.bus);}
	struct list l={0};
	if(memcmp(&l,&w.list,sizeof(l))){w.list=l;post(got_list,&l,sizeof(l));}
}

static bool connected(void){
	if(w.bus){return true;}
	if(sd_bus_open_system(&w.bus)<0){w.bus=NULL;return false;}
	sd_bus_set_method_call_timeout(w.bus,5000000);
	if(sd_bus_add_object_vtable(w.bus,NULL,AGENT,"org.bluez.Agent1",agent_table,NULL)<0){lost();return false;}
	return true;
}

static void search(bool on){
	if(on!=w.found){if(on){w.found=call(HCI,ADAPTER,"StartDiscovery");}else{w.found=false;call(HCI,ADAPTER,"StopDiscovery");}}
}

static void visible(bool on){
	if(on && (!w.visible || now_ms()-w.armed>VISIBLE_S*500)){
		sd_bus_set_property(w.bus,BLUEZ,HCI,ADAPTER,"DiscoverableTimeout",NULL,"u",(uint32_t)VISIBLE_S);
		set_bool(HCI,ADAPTER,"Pairable",1);
		w.visible=set_bool(HCI,ADAPTER,"Discoverable",1);w.armed=now_ms();
	}
	else if(!on && w.visible){w.visible=false;set_bool(HCI,ADAPTER,"Discoverable",0);set_bool(HCI,ADAPTER,"Pairable",0);}
}

static void tick(void){
	if(!connected()){return;}
	if(!read_objects()){lost();return;}
	if(!w.agent && sd_bus_call_method(w.bus,BLUEZ,"/org/bluez","org.bluez.AgentManager1","RegisterAgent",NULL,NULL,"os",AGENT,"KeyboardDisplay")>=0){
		w.agent=true;sd_bus_call_method(w.bus,BLUEZ,"/org/bluez","org.bluez.AgentManager1","RequestDefaultAgent",NULL,NULL,"o",AGENT);
	}
	bool front=in_front();
	visible(front && w.agent);search(front && !w.pairing[0]);
	const struct dev *d=w.trust[0] ? dev_at(w.trust) : NULL;
	if(d && d->paired && set_bool(w.trust,DEVICE,"Trusted",1)){w.trust[0]=0;}
}

static bool can_connect(const struct dev *d){return !strncmp(d->icon,"input-",6) || !strncmp(d->icon,"audio-",6);}

static void done(const char *path,bool pairing,bool ok){
	struct result r={.pairing=pairing,.ok=ok,.refused=w.refused};const struct dev *d=dev_at(path);
	snprintf(r.name,sizeof(r.name),"%s",d ? d->name : _("Bluetooth device"));
	w.refused=false;post(got_result,&r,sizeof(r));
}

static void obey(const struct cmd *c);

static int paired(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;(void)e;bool ok=!sd_bus_message_is_method_error(m,NULL);char path[64];
	snprintf(path,sizeof(path),"%s",w.pairing);w.pairing[0]=0;
	if(!ok){w.trust[0]=0;}
	done(path,true,ok);
	const struct dev *d=dev_at(path);
	if(ok && d && can_connect(d)){struct cmd c={.op=OP_CONNECT};snprintf(c.text,sizeof(c.text),"%s",path);obey(&c);}
	return 0;
}

static int linked(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)e;bool ok=!sd_bus_message_is_method_error(m,NULL);
	done(w.list.dev[INT(data)<w.list.n ? INT(data) : 0].path,false,ok);
	return 0;
}

static void answer(const struct cmd *c){
	if(!w.held || c->id!=w.id){return;}
	if(!c->yes){sd_bus_reply_method_errorf(w.held,"org.bluez.Error.Rejected","refused");w.trust[0]=0;w.refused=w.pairing[0];}
	else if(w.kind==ASK_PIN){sd_bus_reply_method_return(w.held,"s",c->text);}
	else if(w.kind==ASK_PASSKEY){sd_bus_reply_method_return(w.held,"u",(uint32_t)strtoul(c->text,NULL,10));}
	else{sd_bus_reply_method_return(w.held,"");}
	w.held=sd_bus_message_unref(w.held);
}

static void obey(const struct cmd *c){
	if(c->op==OP_FRONT){w.front=now_ms();return;}
	if(!w.bus){if(c->op!=OP_ANSWER){done(c->text,c->op==OP_PAIR,false);}return;}
	if(c->op==OP_ANSWER){answer(c);return;}
	if(c->op==OP_PAIR){
		search(false);snprintf(w.pairing,sizeof(w.pairing),"%s",c->text);snprintf(w.trust,sizeof(w.trust),"%s",c->text);
		sd_bus_message *m=NULL;
		int r=sd_bus_message_new_method_call(w.bus,&m,BLUEZ,c->text,DEVICE,"Pair");
		if(r>=0){r=sd_bus_call_async(w.bus,NULL,m,paired,NULL,PAIR_US);}
		sd_bus_message_unref(m);
		if(r<0){w.pairing[0]=w.trust[0]=0;done(c->text,true,false);}
	}
	else if(c->op==OP_FORGET){sd_bus_call_method(w.bus,BLUEZ,HCI,ADAPTER,"RemoveDevice",NULL,NULL,"o",c->text);done(c->text,false,true);}
	else if(c->op==OP_DISCONNECT){done(c->text,false,call(c->text,DEVICE,"Disconnect"));}
	else if(c->op==OP_CONNECT){
		sd_bus_message *m=NULL;int at=0;
		for(int i=0;i<w.list.n;i++){if(!strcmp(w.list.dev[i].path,c->text)){at=i;}}
		int r=sd_bus_message_new_method_call(w.bus,&m,BLUEZ,c->text,DEVICE,"Connect");
		if(r>=0){r=sd_bus_call_async(w.bus,NULL,m,linked,ARG(at),PAIR_US);}
		sd_bus_message_unref(m);
		if(r<0){done(c->text,false,false);}
	}
}

static void *worker(void *data){
	uint32_t next=0;
	memset(&w,0,sizeof(w));w.in=INT(data);
	for(;;){
		struct pollfd p[2]={{w.in,POLLIN,0},{w.bus ? sd_bus_get_fd(w.bus) : -1,POLLIN,0}};
		int left=(int)(next-now_ms());
		poll(p,2,left<0 ? 0 : left>1000 ? 1000 : left);
		struct cmd c;ssize_t n=0;
		while(p[0].revents && (n=read(w.in,&c,sizeof(c)))==(ssize_t)sizeof(c) && c.op!=OP_QUIT){obey(&c);}
		if(p[0].revents && (n==0 || (n==(ssize_t)sizeof(c) && c.op==OP_QUIT))){break;}
		int r=1;
		while(w.bus && r>0){r=sd_bus_process(w.bus,NULL);if(r<0){lost();}}
		if((int)(next-now_ms())<=0){tick();next=now_ms()+1000;}
		if(w.bus){sd_bus_flush(w.bus);}
	}
	if(w.bus){
		if(w.pairing[0]){call(w.pairing,DEVICE,"CancelPairing");}
		search(false);visible(false);sd_bus_flush(w.bus);
	}
	if(w.held){sd_bus_message_unref(w.held);w.held=NULL;}
	if(w.bus){w.bus=sd_bus_close_unref(w.bus);}
	close(w.in);
	return NULL;
}

static bool send_cmd(enum op op,const char *text,bool yes){
	struct cmd c={.op=op,.id=asked.id,.yes=yes};
	snprintf(c.text,sizeof(c.text),"%s",text);
	return cmds>=0 && write(cmds,&c,sizeof(c))==(ssize_t)sizeof(c);
}

static void got_list(void *data){if(opened){list=*(struct list *)data;ryui_refresh();}free(data);}

static void got_result(void *data){
	struct result *r=data;
	if(opened){
		busy[0]=0;
		if(asking && asked.kind==ASK_SHOW){asking=false;ryui_act(RYUI_ACT_BACK);}
		if(!r->refused){ryui_feel(r->ok ? RYUI_FEEL_CONFIRM : RYUI_FEEL_REJECT);}
		if(!r->ok && !r->refused){ryui_alert(r->name,r->pairing ? _("Could not pair. Is the device ready to pair?") : _("Could not connect to this device."),NULL,0,NULL);}
		ryui_refresh();
	}
	free(r);
}

static void answered(int b){if(asking){asking=false;send_cmd(OP_ANSWER,"",b==1);}}
static void shown(int b){(void)b;asking=false;}

static bool typed(int b,const char *text){
	if(!asking){return false;}
	if(b==1 && !*text){ryui_ask_error(_("Type the code"));return true;}
	asking=false;send_cmd(OP_ANSWER,b==1 ? text : "",b==1);
	return false;
}

static void got_question(void *data){
	struct question *q=data;char body[160];
	const char *pair[]={_("Cancel"),_("Pair")};
	if(asking){asking=false;ryui_act(RYUI_ACT_BACK);}
	if(opened && q->kind!=ASK_CANCEL){
		asked=*q;asking=true;
		switch(q->kind){
			/* TRANSLATORS: %s is a six digit number that both devices show */
			case ASK_CONFIRM:snprintf(body,sizeof(body),_("Pair if the other device also shows %s"),q->code);ryui_alert(q->name,body,pair,2,answered);break;
			case ASK_ALLOW:ryui_alert(q->name,_("Pair with this device?"),pair,2,answered);break;
			case ASK_PIN:ryui_ask(q->name,_("Type the device's code. Often it is 0000 or 1234."),pair,2,RYUI_TEXT,16,typed);break;
			case ASK_PASSKEY:ryui_ask(q->name,_("Type the number the other device shows."),pair,2,RYUI_NUMBER,6,typed);break;
			/* TRANSLATORS: %s is a number, the other device is usually a keyboard */
			default:snprintf(body,sizeof(body),_("Type %s on the other device, then press Enter there."),q->code);ryui_alert(q->name,body,NULL,0,shown);
		}
		ryui_feel(RYUI_FEEL_NOTE);
	}
	free(q);
}

static void switched(void *data){(void)data;switching=false;ryui_refresh();}

static void *switcher(void *data){
	int p[2];char c;
	if(!pipe2(p,O_CLOEXEC)){
		pid_t pid=fork();
		if(!pid){setsid();dup2(p[1],3);execl("/bin/sh","sh","-c",BT_CMD " \"$1\" >/dev/null 2>&1 3>&-","bt",data ? "on" : "off",(char *)NULL);_exit(127);}
		close(p[1]);
		while(pid>0 && read(p[0],&c,1)>0){}
		close(p[0]);
	}
	ryui_post(switched,NULL);
	return NULL;
}

static void toggle(ryui_node *n,void *data){
	(void)n;(void)data;pthread_t t;
	if(switching){return;}
	bool on=!wanted();
	config_set("bluetooth",on ? "1" : "0");
	switching=!pthread_create(&t,NULL,switcher,ARG(on));
	if(switching){pthread_detach(t);}
	ryui_feel(on ? RYUI_FEEL_ON : RYUI_FEEL_OFF);
}

static const struct dev *find(const char *path){for(int i=0;i<list.n;i++){if(!strcmp(list.dev[i].path,path)){return &list.dev[i];}}return NULL;}

static void start(enum op op){if(send_cmd(op,picked,false) && op!=OP_FORGET){snprintf(busy,sizeof(busy),"%s",picked);}ryui_refresh();}

/* /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF */
static void address_of(const char *path,char out[18]){
	const char *p=strstr(path,"/dev_");
	snprintf(out,18,"%s",p ? p+5 : "");
	for(char *c=out;*c;c++){if(*c=='_'){*c=':';}}
}

const char *bt_name(const char *address){
	char a[18];
	for(int i=0;i<list.n;i++){address_of(list.dev[i].path,a);if(!strcasecmp(a,address)){return list.dev[i].name;}}
	return _("Bluetooth device");
}

static void file_picked(const char *path){char a[18];address_of(picked,a);obex_send(a,path);}

static void known_done(int b){
	const struct dev *d=find(picked);
	if(b==2 && d && !can_connect(d)){ryui_pick_file(_("Send file"),getenv("HOME"),NULL,0,file_picked);return;}
	if(b==1){start(OP_FORGET);}
	else if(b==2 && d){start(d->connected ? OP_DISCONNECT : OP_CONNECT);}
}

static void tap(ryui_node *n,void *data){
	(void)n;const struct dev *d=&list.dev[INT(data)];
	if(busy[0] || INT(data)>=list.n){return;}
	snprintf(picked,sizeof(picked),"%s",d->path);
	if(!d->paired){start(OP_PAIR);return;}
	const char *buttons[]={_("Cancel"),_("Forget"),!can_connect(d) ? _("Send file") : d->connected ? _("Disconnect") : _("Connect")};
	ryui_alert(d->name,d->connected ? _("This device is connected.") : _("This device is paired with the phone."),buttons,3,known_done);
}

const char *bt_text(char *buf,size_t n){
	char s[16];read_state(s,sizeof(s));
	snprintf(buf,n,"%s",!strcmp(s,"on") ? _("On") : !strcmp(s,"starting") ? _("Turning on...") : !strcmp(s,"failed") ? _("Could not turn on") : _("Off"));
	return buf;
}

static const struct{const char *icon,*name;int glyph;}kinds[]={
	{"phone",N_("Phone"),RYUI_I_CALL},{"computer",N_("Computer"),RYUI_I_SYSTEM},{"audio-",N_("Headphones or speaker"),RYUI_I_VOLUME},
	{"input-keyboard",N_("Keyboard"),RYUI_I_KEYBOARD},{"input-mouse",N_("Mouse"),RYUI_I_BLUETOOTH},{"camera-",N_("Camera"),RYUI_I_CAMERA},
};

static void device(ryui_node *p,int i){
	const struct dev *d=&list.dev[i];const char *kind=_("Bluetooth device");int glyph=RYUI_I_BLUETOOTH;
	for(size_t k=0;k<sizeof(kinds)/sizeof(*kinds);k++){if(!strncmp(d->icon,kinds[k].icon,strlen(kinds[k].icon))){kind=_(kinds[k].name);glyph=kinds[k].glyph;}}
	bool now=!strcmp(d->path,busy);
	ryui_node *r=ryui_row(p,d->name,now ? (d->paired ? _("Connecting...") : _("Pairing...")) : d->connected ? _("Connected") : kind);
	ryui_icon(r,glyph);ryui_mark(r,d->connected);ryui_on(r,tap,ARG(i));
}

static void build(ryui_node *p,void *data){
	(void)data;char text[96];
	ryui_node *r=ryui_row(p,_("Bluetooth"),bt_text(text,sizeof(text)));
	ryui_check(r,wanted());ryui_on(r,toggle,NULL);
	if(!is_on()){return;}
	if(!list.ready){return;}
	/* TRANSLATORS: %s is the phone's name */
	snprintf(text,sizeof(text),_("Others can find this phone as %s while this page is open."),list.name);
	ryui_note(p,text);
	obex_build(p);
	int paired=0;
	for(int i=0;i<list.n;i++){paired+=list.dev[i].paired;}
	if(paired){ryui_section(p,_("Paired devices"));for(int i=0;i<list.n;i++){if(list.dev[i].paired){device(p,i);}}}
	ryui_section(p,_("Nearby devices"));
	for(int i=0;i<list.n;i++){if(!list.dev[i].paired){device(p,i);}}
	if(paired==list.n){ryui_note(p,_("Looking for devices..."));}
}

/* also while a dialog keeps the page from being built */
static bool step(float dt){
	static uint32_t last;(void)dt;
	if(opened && ryui_presence()==RYUI_FRONT && ryui_ms()-last>=1000 && is_on()){last=ryui_ms();send_cmd(OP_FRONT,"",false);}
	return false;
}

static void closed(ryui_node *n,void *data){
	(void)n;(void)data;
	send_cmd(OP_QUIT,"",false);close(cmds);cmds=-1;
	obex_open(false);opened=asking=false;busy[0]=0;memset(&list,0,sizeof(list));
}

static pthread_t thread;
static bool running;

void bt_open(ryui_node *n,void *data){
	(void)n;(void)data;int p[2];
	if(running){pthread_join(thread,NULL);running=false;}
	if(!pipe2(p,O_CLOEXEC)){
		fcntl(p[0],F_SETFL,O_NONBLOCK);
		cmds=p[1];running=!pthread_create(&thread,NULL,worker,ARG(p[0]));
		if(!running){close(p[0]);close(p[1]);cmds=-1;}
	}
	opened=true;ryui_on_step(step);obex_open(true);
	ryui_node *page=ryui_page(_("Bluetooth"),false);
	ryui_page_build(page,build,NULL);ryui_page_poll(page,1000);ryui_page_closed(page,closed,NULL);
	ryui_push(page);
}
