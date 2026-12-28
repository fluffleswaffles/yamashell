// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <systemd/sd-bus.h>
#include "bt.h"
#include "obex.h"

#define OBEX "org.bluez.obex"
#define ROOT "/org/bluez/obex"
#define AGENT "/org/yamashell/files"
#define TRANSFER "org.bluez.obex.Transfer1"
#define PROPS "org.freedesktop.DBus.Properties"
#define SPARE (12ull<<20) /* free my boy */
#define SESSION_US 60000000ull
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))

enum{SEND,RECEIVE,WAYS};
enum state{S_NONE,S_WAITING,S_RUNNING,S_DONE,S_FAILED,S_CANCELED};
struct file{enum state state;char name[128],address[18];uint64_t size,at;};
enum op{OP_OPEN,OP_CLOSE,OP_SEND,OP_ANSWER,OP_CANCEL};
struct cmd{enum op op;int way;unsigned id;bool yes;char address[18],path[1024];};
struct question{unsigned id;struct file f;bool room;};

static struct file files[WAYS];
static int cmds=-1;
static bool opened,asking;
static unsigned asked;
static int stopping;

static struct{
	sd_bus *bus;int in;bool open,agent;
	struct file f[WAYS];char transfer[WAYS][128],session[128],source[1024],target[1024];
	sd_bus_message *held;char offered[128];struct file offer;unsigned id;
}w;

static void post(void (*fn)(void *),const void *data,size_t n){void *p=malloc(n);if(p){memcpy(p,data,n);ryui_post(fn,p);}}

struct update{int way;struct file f;};
static void got_file(void *data);
static void got_question(void *data);
static void got_cancel(void *data);
static void tell(int way){struct update u={.way=way,.f=w.f[way]};post(got_file,&u,sizeof(u));}

static const char *downloads(char *buf,size_t n){
	const char *home=getenv("HOME");
	snprintf(buf,n,"%s/Downloads",home && *home ? home : "");
	mkdir(buf,0755);
	return buf;
}

static uint64_t room(void){
	char dir[512];struct statvfs s;
	if(statvfs(downloads(dir,sizeof(dir)),&s)){return 0;}
	uint64_t left=(uint64_t)s.f_bavail*s.f_frsize;
	return left>SPARE ? left-SPARE : 0;
}

static void safe_name(const char *from,char *out,size_t n){
	const char *base=from;size_t k=0;
	for(const char *p=from;*p;p++){if(*p=='/' || *p=='\\'){base=p+1;}}
	while(*base=='.' || *base==' '){base++;}
	for(;*base && k+1<n;base++){out[k++]=(unsigned char)*base<32 || *base==127 ? '_' : *base;}
	if(*base){while(k && (out[k]&0xc0)==0x80){k--;}if(k && (out[k]&0x80)){k--;}}
	while(k && ((unsigned char)out[k-1]&0xc0)==0xc0){k--;}
	out[k]=0;
	if(!k){snprintf(out,n,"file");}
}

static bool target_for(const char *name,char *out,size_t n){
	char dir[512];const char *dot=strrchr(name,'.');int stem=dot && dot!=name ? (int)(dot-name) : (int)strlen(name);
	downloads(dir,sizeof(dir));
	for(int i=0;i<1000;i++){
		int len=i ? snprintf(out,n,"%s/%.*s (%d)%s",dir,stem,name,i,name+stem) : snprintf(out,n,"%s/%s",dir,name);
		if(len>=(int)n){return false;}
		int fd=open(out,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0644);
		if(fd>=0){close(fd);return true;}
		if(errno!=EEXIST){return false;}
	}
	return false;
}

static int string_of(sd_bus_message *m,char *out,size_t n){
	const char *s;char t;const char *inner;int r=sd_bus_message_peek_type(m,&t,&inner);
	if(r<0){return r;}
	if((r=sd_bus_message_enter_container(m,'v',inner))<0){return r;}
	if((r=sd_bus_message_read_basic(m,*inner,&s))>=0){snprintf(out,n,"%s",s);}
	return r<0 ? r : sd_bus_message_exit_container(m);
}

struct props{char status[16],name[256],session[128];uint64_t size,at;bool has_at;};
static int read_props(sd_bus_message *m,struct props *p){
	int r=sd_bus_message_enter_container(m,'a',"{sv}");
	while(r>=0 && (r=sd_bus_message_enter_container(m,'e',"sv"))>0){
		const char *key;
		if((r=sd_bus_message_read(m,"s",&key))<0){return r;}
		if(!strcmp(key,"Status")){r=string_of(m,p->status,sizeof(p->status));}
		else if(!strcmp(key,"Name")){r=string_of(m,p->name,sizeof(p->name));}
		else if(!strcmp(key,"Session")){r=string_of(m,p->session,sizeof(p->session));}
		else if(!strcmp(key,"Size")){r=sd_bus_message_read(m,"v","t",&p->size);}
		else if(!strcmp(key,"Transferred")){r=sd_bus_message_read(m,"v","t",&p->at);p->has_at=true;}
		else{r=sd_bus_message_skip(m,"v");}
		if(r<0 || (r=sd_bus_message_exit_container(m))<0){return r;}
	}
	return r<0 ? r : sd_bus_message_exit_container(m);
}

static void end(int way,enum state state){
	if(w.f[way].state!=S_WAITING && w.f[way].state!=S_RUNNING){return;}
	w.f[way].state=state;w.transfer[way][0]=0;
	if(way==SEND && w.session[0]){sd_bus_call_method_async(w.bus,NULL,OBEX,ROOT,"org.bluez.obex.Client1","RemoveSession",NULL,NULL,"o",w.session);w.session[0]=0;}
	if(way==RECEIVE && state!=S_DONE && w.target[0]){unlink(w.target);}
	if(way==RECEIVE){w.target[0]=0;}
	tell(way);
}

static void apply(int way,const struct props *p){
	struct file *f=&w.f[way];
	if(p->size){f->size=p->size;}
	if(p->has_at){f->at=p->at;}
	if(!strcmp(p->status,"complete")){f->at=f->size;end(way,S_DONE);return;}
	if(!strcmp(p->status,"error")){end(way,S_FAILED);return;}
	if(way==RECEIVE && f->at && !room()){
		sd_bus_call_method_async(w.bus,NULL,OBEX,w.transfer[way],TRANSFER,"Cancel",NULL,NULL,"");end(way,S_FAILED);return;
	}
	if(f->state==S_WAITING){f->state=S_RUNNING;}
	tell(way);
}

static int changed(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;(void)e;const char *path=sd_bus_message_get_path(m),*iface;struct props p={0};
	for(int way=0;way<WAYS;way++){
		if(!path || !w.transfer[way][0] || strcmp(path,w.transfer[way])){continue;}
		if(sd_bus_message_read(m,"s",&iface)<0 || strcmp(iface,TRANSFER) || read_props(m,&p)<0){return 0;}
		apply(way,&p);
	}
	return 0;
}

static void drop_offer(void){
	if(!w.held){return;}
	w.held=sd_bus_message_unref(w.held);post(got_cancel,&w.id,sizeof(w.id));
}

static int agent_call(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;const char *member=sd_bus_message_get_member(m),*path;
	if(!strcmp(member,"Release")){w.agent=false;return sd_bus_reply_method_return(m,"");}
	if(!strcmp(member,"Cancel")){drop_offer();return sd_bus_reply_method_return(m,"");}
	int r=sd_bus_message_read(m,"o",&path);
	if(r<0){return r;}
	bool busy=w.held || w.f[RECEIVE].state==S_RUNNING || w.f[RECEIVE].state==S_WAITING;
	if(!w.open || busy || strlen(path)>=sizeof(w.offered)){return sd_bus_error_set(e,"org.bluez.obex.Error.Rejected","busy");}
	struct props p={0};sd_bus_message *reply=NULL;
	r=sd_bus_call_method(w.bus,OBEX,path,PROPS,"GetAll",NULL,&reply,"s",TRANSFER);
	if(r>=0){r=read_props(reply,&p);}
	sd_bus_message_unref(reply);
	if(r<0){return sd_bus_error_set(e,"org.bluez.obex.Error.Rejected","no details");}
	memset(&w.offer,0,sizeof(w.offer));
	safe_name(p.name,w.offer.name,sizeof(w.offer.name));w.offer.size=p.size;
	char *address=NULL;
	if(p.session[0] && sd_bus_get_property_string(w.bus,OBEX,p.session,"org.bluez.obex.Session1","Destination",NULL,&address)>=0){snprintf(w.offer.address,sizeof(w.offer.address),"%s",address);}
	free(address);
	struct question q={.id=++w.id,.f=w.offer,.room=p.size<=room()};
	post(got_question,&q,sizeof(q));
	if(!q.room){return sd_bus_error_set(e,"org.bluez.obex.Error.Rejected","no room");}
	strcpy(w.offered,path);w.held=sd_bus_message_ref(m);
	return 1;
}

static const sd_bus_vtable agent_table[]={
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("Release","","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("AuthorizePush","o","s",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Cancel","","",agent_call,SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_VTABLE_END
};

static int owner(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;(void)e;const char *name,*was,*is;
	if(sd_bus_message_read(m,"sss",&name,&was,&is)<0 || strcmp(name,OBEX) || !*was){return 0;}
	drop_offer();w.agent=false;w.session[0]=0;
	for(int way=0;way<WAYS;way++){end(way,S_FAILED);}
	return 0;
}

static void lost(void){
	drop_offer();w.agent=false;w.session[0]=0;
	for(int way=0;way<WAYS;way++){end(way,S_FAILED);}
	if(w.bus){w.bus=sd_bus_close_unref(w.bus);}
}

static bool connected(void){
	if(w.bus){return true;}
	char dir[512];downloads(dir,sizeof(dir));
	if(sd_bus_open_user(&w.bus)<0){w.bus=NULL;return false;}
	sd_bus_set_method_call_timeout(w.bus,5000000);
	if(sd_bus_add_object_vtable(w.bus,NULL,AGENT,"org.bluez.obex.Agent1",agent_table,NULL)<0 ||
		sd_bus_match_signal(w.bus,NULL,OBEX,NULL,PROPS,"PropertiesChanged",changed,NULL)<0 ||
		sd_bus_match_signal(w.bus,NULL,"org.freedesktop.DBus","/org/freedesktop/DBus","org.freedesktop.DBus","NameOwnerChanged",owner,NULL)<0){lost();return false;}
	return true;
}

static void listen_for_files(bool on){
	if(on==w.agent || !connected()){return;}
	int r=sd_bus_call_method(w.bus,OBEX,ROOT,"org.bluez.obex.AgentManager1",on ? "RegisterAgent" : "UnregisterAgent",NULL,NULL,"o",AGENT);
	w.agent=on && r>=0;
}

static int sending(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;(void)e;const char *path;struct props p={0};
	if(sd_bus_message_is_method_error(m,NULL) || sd_bus_message_read(m,"o",&path)<0 || strlen(path)>=sizeof(w.transfer[SEND])){end(SEND,S_FAILED);return 0;}
	if(w.f[SEND].state!=S_WAITING){return 0;}
	strcpy(w.transfer[SEND],path);
	if(read_props(m,&p)>=0){apply(SEND,&p);}
	return 0;
}

static int session(sd_bus_message *m,void *data,sd_bus_error *e){
	(void)data;(void)e;const char *path;
	if(sd_bus_message_is_method_error(m,NULL) || sd_bus_message_read(m,"o",&path)<0 || strlen(path)>=sizeof(w.session)){end(SEND,S_FAILED);return 0;}
	strcpy(w.session,path);
	if(w.f[SEND].state!=S_WAITING){sd_bus_call_method_async(w.bus,NULL,OBEX,ROOT,"org.bluez.obex.Client1","RemoveSession",NULL,NULL,"o",path);w.session[0]=0;return 0;}
	if(sd_bus_call_method_async(w.bus,NULL,OBEX,path,"org.bluez.obex.ObjectPush1","SendFile",sending,NULL,"s",w.source)<0){end(SEND,S_FAILED);}
	return 0;
}

static void send_file(const struct cmd *c){
	struct file *f=&w.f[SEND];struct stat st;const char *base=strrchr(c->path,'/');
	if(f->state==S_WAITING || f->state==S_RUNNING){return;}
	memset(f,0,sizeof(*f));f->state=S_WAITING;
	snprintf(f->name,sizeof(f->name),"%s",base ? base+1 : c->path);snprintf(f->address,sizeof(f->address),"%s",c->address);
	snprintf(w.source,sizeof(w.source),"%s",c->path);
	if(!stat(c->path,&st)){f->size=(uint64_t)st.st_size;}
	tell(SEND);
	sd_bus_message *m=NULL;int r=connected() ? sd_bus_message_new_method_call(w.bus,&m,OBEX,ROOT,"org.bluez.obex.Client1","CreateSession") : -ENOTCONN;
	if(r>=0){r=sd_bus_message_append(m,"sa{sv}",c->address,1,"Target","s","opp");}
	if(r>=0){r=sd_bus_call_async(w.bus,NULL,m,session,NULL,SESSION_US);}
	sd_bus_message_unref(m);
	if(r<0){end(SEND,S_FAILED);}
}

static void answer(const struct cmd *c){
	if(!w.held || c->id!=w.id){return;}
	if(c->yes && target_for(w.offer.name,w.target,sizeof(w.target))){
		const char *base=strrchr(w.target,'/');
		w.f[RECEIVE]=w.offer;w.f[RECEIVE].state=S_WAITING;snprintf(w.f[RECEIVE].name,sizeof(w.f[RECEIVE].name),"%s",base+1);
		strcpy(w.transfer[RECEIVE],w.offered);
		sd_bus_reply_method_return(w.held,"s",w.target);tell(RECEIVE);
	}
	else{sd_bus_reply_method_errorf(w.held,"org.bluez.obex.Error.Rejected","refused");}
	w.held=sd_bus_message_unref(w.held);
}

static void obey(const struct cmd *c){
	if(c->op==OP_OPEN || c->op==OP_CLOSE){w.open=c->op==OP_OPEN;if(!w.open && w.held){struct cmd no={.op=OP_ANSWER,.id=w.id};answer(&no);}}
	else if(c->op==OP_SEND){send_file(c);}
	else if(c->op==OP_ANSWER){answer(c);}
	else if(c->op==OP_CANCEL && w.bus){
		if(w.transfer[c->way][0]){sd_bus_call_method_async(w.bus,NULL,OBEX,w.transfer[c->way],TRANSFER,"Cancel",NULL,NULL,"");}
		end(c->way,S_CANCELED);
	}
}

static void *worker(void *data){
	memset(&w,0,sizeof(w));w.in=INT(data);
	for(;;){
		struct pollfd p[2]={{w.in,POLLIN,0},{w.bus ? sd_bus_get_fd(w.bus) : -1,POLLIN,0}};
		uint64_t until;int ms=w.open && !w.agent ? 1000 : -1;
		if(w.bus && sd_bus_get_timeout(w.bus,&until)>0 && until!=UINT64_MAX && (ms<0 || ms>1000)){ms=1000;}
		poll(p,2,ms);
		struct cmd c;ssize_t n=0;
		while(p[0].revents && (n=read(w.in,&c,sizeof(c)))==(ssize_t)sizeof(c)){obey(&c);}
		if(p[0].revents && !n){break;}
		int r=1;
		while(w.bus && r>0){r=sd_bus_process(w.bus,NULL);if(r<0){lost();}}
		listen_for_files(w.open);
		if(w.bus){sd_bus_flush(w.bus);}
	}
	return NULL;
}

static bool send_cmd(struct cmd *c){return cmds>=0 && write(cmds,c,sizeof(*c))==(ssize_t)sizeof(*c);}

static void got_file(void *data){
	struct update *u=data;enum state was=files[u->way].state;
	files[u->way]=u->f;
	if(opened && u->f.state!=was && (u->f.state==S_DONE || u->f.state==S_FAILED)){ryui_feel(u->f.state==S_DONE ? RYUI_FEEL_CONFIRM : RYUI_FEEL_REJECT);}
	if(opened){ryui_refresh();}
	free(u);
}

static void answered(int b){if(asking){asking=false;struct cmd c={.op=OP_ANSWER,.id=asked,.yes=b==1};send_cmd(&c);}}

static void got_cancel(void *data){if(asking && asked==*(unsigned *)data){asking=false;ryui_act(RYUI_ACT_BACK);}free(data);}

static const char *size_text(uint64_t n,char *buf,size_t len){
	if(n<1000000){snprintf(buf,len,_("%d KB"),(int)((n+999)/1000));}
	else{snprintf(buf,len,_("%.1f MB"),(double)n/1000000);}
	return buf;
}

static void got_question(void *data){
	struct question *q=data;char size[24],body[256];
	if(opened){
		const char *buttons[]={_("Cancel"),_("Receive")};
		size_text(q->f.size,size,sizeof(size));
		if(q->room){
			/* TRANSLATORS: a file's name and its size */
			snprintf(body,sizeof(body),_("Receive %s, %s?"),q->f.name,size);
			asking=true;asked=q->id;ryui_alert(bt_name(q->f.address),body,buttons,2,answered);
		}
		else{snprintf(body,sizeof(body),_("There is no room for %s, %s."),q->f.name,size);ryui_alert(bt_name(q->f.address),body,NULL,0,NULL);}
		ryui_feel(RYUI_FEEL_NOTE);
	}
	else{struct cmd c={.op=OP_ANSWER,.id=q->id};send_cmd(&c);}
	free(q);
}

static bool start(void){
	int p[2];pthread_t t;
	if(cmds>=0){return true;}
	if(pipe2(p,O_CLOEXEC)){return false;}
	fcntl(p[0],F_SETFL,O_NONBLOCK);
	if(pthread_create(&t,NULL,worker,ARG(p[0]))){close(p[0]);close(p[1]);return false;}
	pthread_detach(t);cmds=p[1];
	return true;
}

void obex_open(bool on){
	opened=on;
	if(!on){
		asking=false;
		for(int way=0;way<WAYS;way++){if(files[way].state>S_RUNNING){files[way].state=S_NONE;}}
	}
	if(!on && cmds<0){return;}
	struct cmd c={.op=on ? OP_OPEN : OP_CLOSE};
	if(start()){send_cmd(&c);}
}

void obex_send(const char *address,const char *path){
	struct cmd c={.op=OP_SEND};
	snprintf(c.address,sizeof(c.address),"%s",address);snprintf(c.path,sizeof(c.path),"%s",path);
	if(files[SEND].state==S_WAITING || files[SEND].state==S_RUNNING){ryui_alert(files[SEND].name,_("Another file is still being sent."),NULL,0,NULL);return;}
	if(start()){send_cmd(&c);}
}

static void stop_done(int b){if(b==1){struct cmd c={.op=OP_CANCEL,.way=stopping};send_cmd(&c);}}

static void tap(ryui_node *n,void *data){
	(void)n;stopping=INT(data);const struct file *f=&files[stopping];
	const char *buttons[]={_("Continue"),_("Stop")};
	if(f->state==S_WAITING || f->state==S_RUNNING){ryui_alert(f->name,stopping==SEND ? _("Stop sending this file?") : _("Stop receiving this file?"),buttons,2,stop_done);}
}

void obex_build(ryui_node *p){
	bool titled=false;
	for(int way=0;way<WAYS;way++){
		const struct file *f=&files[way];char sub[160];const char *who=bt_name(f->address);
		if(f->state==S_NONE || f->state==S_CANCELED){continue;}
		if(!titled){ryui_section(p,_("Files"));titled=true;}
		int pct=f->size ? (int)(f->at*100/f->size) : 0;
		if(f->state==S_DONE){if(way==SEND){snprintf(sub,sizeof(sub),_("Sent to %s"),who);}else{snprintf(sub,sizeof(sub),"%s",_("Saved in Downloads"));}}
		else if(f->state==S_FAILED){snprintf(sub,sizeof(sub),"%s",way==SEND ? _("Could not send") : _("Could not receive"));}
		/* TRANSLATORS: %s is a device, it has to accept the file first */
		else if(f->state==S_WAITING){snprintf(sub,sizeof(sub),_("Waiting for %s"),who);}
		else{snprintf(sub,sizeof(sub),way==SEND ? _("%d %%, sending to %s") : _("%d %%, receiving from %s"),pct,who);}
		ryui_node *r=ryui_row(p,f->name,sub);
		ryui_icon(r,f->state==S_FAILED ? RYUI_I_ERROR : f->state==S_DONE ? RYUI_I_DONE : way==SEND ? RYUI_I_SEND : RYUI_I_SAVE);
		if(f->state==S_WAITING || f->state==S_RUNNING){ryui_meter(r,f->size ? (float)f->at/(float)f->size : 0);ryui_on(r,tap,ARG(way));}
	}
}
