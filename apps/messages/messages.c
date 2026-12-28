// SPDX-License-Identifier: GPL-2.0-only
/* conversations on ryui pages: the threads, a thread with its bubbles over the composer, a contact picker */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "modem.h"
#include "messages.h"
#include "contacts.h"
#include "libryui.h"

#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))
static struct modem_job job={.fd=-1};
static struct message history[MESSAGE_LIMIT],pending;
static int count,threads[MESSAGE_LIMIT],nthreads;
static char number[24],draft[MESSAGE_TEXT];
static bool new_number,saving;
static uint32_t checked;
static struct contact contacts[512];
static int ncontacts;
static ryui_node *root,*body;

static void reload(void){
	count=messages_load(history,MESSAGE_LIMIT);nthreads=0;
	for(int i=count-1;i>=0;i--){
		bool found=false;
		for(int j=0;j<nthreads;j++){if(!strcmp(history[i].number,history[threads[j]].number)){found=true;break;}}
		if(!found){threads[nthreads++]=i;}
	}
}

static unsigned reply_type(void){
	unsigned type=0;
	for(int i=0;i<count;i++){if(!history[i].outgoing && history[i].type && !strcmp(history[i].number,number)){type=history[i].type;}}
	return type ? type : message_type(number);
}

static void confirmed(int answer){
	if(answer!=1){return;}
	unsigned type=reply_type();modem_sms_type(type);
	if(!modem_job_start(&job,MODEM_SMS,number,draft)){return;}
	pending=(struct message){.outgoing=1,.status=MESSAGE_PENDING,.type=type};
	snprintf(pending.number,sizeof(pending.number),"%s",number);
	snprintf(pending.body,sizeof(pending.body),"%s",draft);
	saving=message_save(&pending);draft[0]=0;reload();
}

static void send_message(ryui_node *n,void *data){
	(void)n;(void)data;
	if(job.running){return;}
	if(!modem_sms_number(number)){
		if(message_sender(number) && *number!='+'){ryui_alert(_("No reply"),_("This sender is a name, not a number; it cannot receive replies."),NULL,0,NULL);}
		else{ryui_alert(_("Phone number"),_("Use an international number starting with +."),NULL,0,NULL);}
		return;
	}
	if(!*draft){return;}
	char text[160];const char *buttons[]={_("Cancel"),_("Send")};
	snprintf(text,sizeof(text),_("Send to %s?\nLong messages use multiple SMS parts. Network charges may apply."),number);
	ryui_alert(_("Send message?"),text,buttons,2,confirmed);
}

/* the contact picker */
static void choose_contact(ryui_node *n,void *data){
	(void)n;
	snprintf(number,sizeof(number),"%s",contacts[INT(data)].number);
	ryui_back();ryui_focus(body);
}

static void build_picker(ryui_node *p,void *data){
	(void)data;
	for(int i=0;i<ncontacts;i++){ryui_node *r=ryui_row(p,contacts[i].name,contacts[i].number);ryui_icon(r,RYUI_I_PERSON);ryui_on(r,choose_contact,ARG(i));}
	if(!ncontacts){ryui_empty(p,RYUI_I_PERSON,_("No contacts yet"));}
}

static void pick_contact(ryui_node *n,void *data){
	(void)n;(void)data;
	ncontacts=contacts_load(contacts,512);
	ryui_node *p=ryui_page(_("Choose recipient"),false);
	ryui_page_build(p,build_picker,NULL);ryui_push(p);
}

/* a thread */
static void build_thread(ryui_node *p,void *data){
	(void)data;
	if(new_number){
		ryui_node *to=ryui_field(p,NULL,number,sizeof(number),_("To: + Phone number"),NULL);
		ryui_input(to,RYUI_PHONE);ryui_size(to,RYUI_SMALL);ryui_autofocus(to);
		if(job.running){ryui_disable(to);}
		ryui_on(ryui_button(to,RYUI_I_CONTACTS,NULL,RYUI_NORMAL),pick_contact,NULL);
	}
	ryui_scroll_here(p);
	ryui_follow(p);
	for(int i=0;i<count;i++){
		struct message *m=&history[i];
		if(strcmp(m->number,number)){continue;}
		const char *state=!m->outgoing ? _("Received") : m->status==MESSAGE_PENDING ? _("Sending") : m->status==MESSAGE_SENT ? _("Delivered") :
			m->status==MESSAGE_FAILED ? _("Not delivered") : m->refs ? _("Sent") : _("Unconfirmed");
		uint32_t mark=!m->outgoing ? 0 : m->status==MESSAGE_PENDING || (m->status==MESSAGE_UNCONFIRMED && m->refs) ? RYUI_I_PENDING : m->status==MESSAGE_SENT ? RYUI_I_DONE : RYUI_I_ERROR;
		ryui_bubble(p,m->body,state,mark,m->outgoing);
	}
	ryui_dock(p);
	body=ryui_field(p,NULL,draft,sizeof(draft),_("Message"),NULL);
	ryui_input(body,RYUI_MULTILINE);ryui_submit(body,send_message,NULL);
	if(job.running){ryui_disable(body);}
	if(!new_number){ryui_autofocus(body);}
	ryui_node *send=ryui_button(body,job.running ? RYUI_I_PENDING : RYUI_I_SEND,job.running ? _("Sending") : _("Send"),RYUI_PRIMARY);
	if(job.running){ryui_disable(send);}else{ryui_on(send,send_message,NULL);}
}

static void open_thread(int index){
	new_number=index<0;draft[0]=0;
	snprintf(number,sizeof(number),"%s",index<0 ? "" : history[threads[index]].number);
	ryui_node *p=ryui_page(new_number ? _("New message") : contacts_name(number),false);
	ryui_page_build(p,build_thread,NULL);ryui_push(p);
}

static void pick_thread(ryui_node *n,void *data){(void)n;open_thread(INT(data));}
static void compose(ryui_node *n,void *data){(void)n;(void)data;open_thread(-1);}

static void build_root(ryui_node *p,void *data){
	(void)data;
	ryui_on(ryui_page_action(p,RYUI_I_COMPOSE,NULL,RYUI_PRIMARY),compose,NULL);
	for(int j=0;j<nthreads;j++){
		struct message *m=&history[threads[j]];
		char preview[MESSAGE_TEXT];snprintf(preview,sizeof(preview),"%s",m->body);
		for(char *c=preview;*c;c++){if(*c=='\n'){*c=' ';}}
		ryui_node *r=ryui_row(p,contacts_name(m->number),preview);
		ryui_icon(r,RYUI_I_PERSON);ryui_on(r,pick_thread,ARG(j));
	}
	if(!nthreads){ryui_empty(p,RYUI_I_CHAT,_("No conversations yet"));}
}

static bool step(float dt){
	(void)dt;
	bool was=job.running;
	modem_job_poll(&job);
	/* each part's reference is on disk as soon as the SMSC gives it: a quick report finds it */
	if(saving && job.refs>pending.refs){pending.refs=job.refs;memcpy(pending.ref,job.ref,sizeof(pending.ref));message_merge(&pending);message_save(&pending);}
	if(!job.running && saving){
		if(job.delivered){ryui_feel(RYUI_FEEL_CONFIRM);}
		pending.status=job.delivered ? MESSAGE_SENT : job.failed ? MESSAGE_FAILED : MESSAGE_UNCONFIRMED;
		pending.refs=job.refs;memcpy(pending.ref,job.ref,sizeof(pending.ref));if(job.delivered){pending.delivered=(1u<<job.refs)-1;}
		message_merge(&pending);message_save(&pending);saving=false;reload();ryui_refresh();
	}
	if(ryui_ms()-checked>2000){checked=ryui_ms();int previous=count;reload();if(previous!=count){ryui_refresh();}}
	if(was!=job.running){ryui_refresh();}
	return false;
}

static bool typed(const char *utf8){
	if(ryui_top()!=root || (strcmp(utf8,"n") && strcmp(utf8,"N"))){return false;}
	open_thread(-1);
	return true;
}

int main(void){
	ryui_translations("yamashell",NULL);
	reload();
	root=ryui_page(_("Messages"),true);
	ryui_page_build(root,build_root,NULL);
	ryui_on_step(step);ryui_on_text(typed);
	int result=ryui_run(_("Messages"),"yamashell-messages",root);
	/* the helper goes on sending without us: what it reported so far, and the report decides */
	if(saving){
		modem_job_poll(&job);
		if(job.running || !job.delivered){pending.status=job.failed ? MESSAGE_FAILED : MESSAGE_UNCONFIRMED;}
		else{pending.status=MESSAGE_SENT;pending.delivered=(1u<<job.refs)-1;}
		pending.refs=job.refs;memcpy(pending.ref,job.ref,sizeof(pending.ref));message_merge(&pending);message_save(&pending);
	}
	modem_job_close(&job);return result;
}
