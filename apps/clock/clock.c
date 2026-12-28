// SPDX-License-Identifier: GPL-2.0-only
/* alarms, a countdown timer and a stopwatch on ryui tabs, the alarm editor a page over them.
 * the shell rings alarms and the timer (alarms.conf), so they go off with the app closed */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "alarms.h"
#include "config.h"
#include "libryui.h"

#define LAPS 99
#define ARG(i) ((void *)(intptr_t)(i))
#define INT(p) ((int)(intptr_t)(p))
enum{TAB_ALARMS,TAB_TIMER,TAB_WATCH};
static const int presets[]={1,5,10,15,30};

static struct alarms al;
static struct timespec loaded;
static bool read_once;
static ryui_node *root;
static int th,tm=5,ts,nlaps,edit_index,hour,minute,days;
static bool running;
static uint32_t started,banked,laps[LAPS];
static char label[48];
/* what an idle screen shows: a step rebuilds only when it changed */
static long shown;

/* true when the file changed */
static bool reload(void){
	char path[600];struct stat st;
	if(!config_dir(path,sizeof(path))){return false;}
	strncat(path,"/alarms.conf",sizeof(path)-strlen(path)-1);
	if(stat(path,&st)){st.st_mtim=(struct timespec){0};}
	if(read_once && st.st_mtim.tv_sec==loaded.tv_sec && st.st_mtim.tv_nsec==loaded.tv_nsec){return false;}
	loaded=st.st_mtim;read_once=true;
	alarms_load(&al);
	return true;
}

static void error(const char *body){ryui_alert(_("Clock"),body,NULL,0,NULL);}

/* load, change, save: the shell turns a one-off alarm off once it rang */
static bool store(void){
	if(!alarms_save(&al)){error(_("Could not save the alarms."));return false;}
	read_once=false;reload();
	return true;
}

static void duration(char *out,size_t n,long s){
	if(s>=3600){snprintf(out,n,"%ld:%02ld:%02ld",s/3600,s/60%60,s%60);}
	else{snprintf(out,n,"%02ld:%02ld",s/60,s%60);}
}

/* the clock comes from Symbian at the handoff: a 1970 clock means it never got one */
static bool clock_set(time_t now){return now>1700000000;}

static void summary(char *out,size_t n,time_t now){
	time_t next=alarms_next(&al,now);
	if(!clock_set(now)){snprintf(out,n,_("The clock is not set: alarms wait for it"));return;}
	if(!next){snprintf(out,n,al.count ? _("No alarms on") : _("No alarms yet"));return;}
	long m=(next-now+59)/60;
	if(m<60){snprintf(out,n,_("Next alarm in %ld min"),m);}
	else if(m<24*60){/* TRANSLATORS: h = hours, min = minutes */
		snprintf(out,n,_("Next alarm in %1$ld h %2$ld min"),m/60,m%60);}
	/* TRANSLATORS: d = days, h = hours */
	else{snprintf(out,n,_("Next alarm in %1$ld d %2$ld h"),m/1440,m/60%24);}
}

static void alarm_days(int days,char *out,size_t n){
	if(!days){snprintf(out,n,_("Once"));return;}
	if(days==127){snprintf(out,n,_("Every day"));return;}
	if(days==31){snprintf(out,n,_("Mon–Fri"));return;}
	if(days==96){snprintf(out,n,_("Weekends"));return;}
	*out=0;
	for(int i=0;i<7;i++){
		if(!(days&1<<i)){continue;}
		size_t len=strlen(out);
		snprintf(out+len,n-len,"%s%s",len ? ", " : "",ryui_weekday((i+1)%7,true));
	}
}

static void set_int(ryui_node *n,void *data){*(int *)data=ryui_value(n);}

/* the editor */
static void save_editor(ryui_node *n,void *data){
	(void)n;(void)data;
	reload();
	struct alarm a={hour,minute,days,true,""};
	snprintf(a.label,sizeof(a.label),"%s",label);
	if(edit_index>=0 && edit_index<al.count){al.list[edit_index]=a;}
	else if(al.count<ALARM_LIMIT){al.list[al.count++]=a;}
	if(store()){ryui_back();ryui_feel(RYUI_FEEL_CONFIRM);}
}

static void delete_answer(int answer){
	if(answer!=1 || edit_index<0 || edit_index>=al.count){return;}
	reload();
	memmove(al.list+edit_index,al.list+edit_index+1,(al.count-edit_index-1)*sizeof(*al.list));
	al.count--;
	if(store()){ryui_back();}
}

static void delete_alarm(ryui_node *n,void *data){
	(void)n;(void)data;
	const char *buttons[]={_("Cancel"),_("Delete")};
	ryui_alert(_("Delete alarm?"),_("This alarm will not ring again."),buttons,2,delete_answer);
}

static void flip_day(ryui_node *n,void *data){(void)n;days^=1<<INT(data);ryui_feel(RYUI_FEEL_TICK);}

static void build_editor(ryui_node *p,void *data){
	(void)data;char text[96];
	ryui_on(ryui_page_action(p,RYUI_I_CHECK,_("Save"),RYUI_PRIMARY),save_editor,NULL);
	ryui_node *g=ryui_wheels(p,":",RYUI_ARROWS),*w=ryui_wheel(g,24,hour,NULL);
	ryui_on(w,set_int,&hour);ryui_autofocus(w);
	ryui_on(ryui_wheel(g,60,minute,NULL),set_int,&minute);
	alarm_days(days,text,sizeof(text));
	ryui_aside(ryui_section(p,_("Repeat")),text);
	ryui_node *bar=ryui_buttons(p);
	ryui_bar(bar,RYUI_CHIPS);
	char d[7][16];const char *fmt="%15s %15s %15s %15s %15s %15s %15s";
	/* TRANSLATORS: the alarm editor's seven day buttons, Monday first, separated by spaces; one letter each if possible */
	const char *letters=_("M T W T F S S");
	if(sscanf(letters,fmt,d[0],d[1],d[2],d[3],d[4],d[5],d[6])!=7){sscanf("M T W T F S S",fmt,d[0],d[1],d[2],d[3],d[4],d[5],d[6]);}
	for(int i=0;i<7;i++){ryui_on(ryui_button(bar,0,d[i],days&1<<i ? RYUI_PRIMARY : RYUI_NORMAL),flip_day,ARG(i));}
	ryui_field(p,_("Label"),label,sizeof(label),_("Alarm"),NULL);
	if(edit_index<0){return;}
	bar=ryui_buttons(p);
	ryui_bar(bar,RYUI_CENTER);
	ryui_on(ryui_button(bar,RYUI_I_DELETE,_("Delete"),RYUI_NORMAL),delete_alarm,NULL);
}

static void open_editor(int i){
	edit_index=i;
	struct alarm a;
	if(i>=0){a=al.list[i];}
	else{time_t now=time(NULL);struct tm tm_;localtime_r(&now,&tm_);a=(struct alarm){clock_set(now) ? (tm_.tm_hour+1)%24 : 7,0,0,true,""};}
	hour=a.hour;minute=a.minute;days=a.days;snprintf(label,sizeof(label),"%s",a.label);
	ryui_node *p=ryui_page(i<0 ? _("New alarm") : _("Edit alarm"),false);
	ryui_page_build(p,build_editor,NULL);ryui_push(p);
}

/* alarms */
static void edit_alarm(ryui_node *n,void *data){(void)n;open_editor(INT(data));}
static void add_alarm(ryui_node *n,void *data){(void)n;(void)data;open_editor(-1);}

static void toggle_alarm(ryui_node *n,void *data){
	(void)n;int i=INT(data);
	reload();
	if(i<0 || i>=al.count){return;}
	al.list[i].on=!al.list[i].on;
	ryui_feel(al.list[i].on ? RYUI_FEEL_ON : RYUI_FEEL_OFF);
	store();
}

static void build_alarms(ryui_node *v){
	char line[192];
	summary(line,sizeof(line),time(NULL));
	ryui_note(v,line);
	ryui_scroll_here(v);
	for(int i=0;i<al.count;i++){
		const struct alarm *x=&al.list[i];char hm[8],when[96],sub[192];
		snprintf(hm,sizeof(hm),"%02d:%02d",x->hour,x->minute);
		alarm_days(x->days,when,sizeof(when));
		snprintf(sub,sizeof(sub),*x->label ? _("%1$s · %2$s") : "%s",when,x->label);
		ryui_node *r=ryui_row(v,hm,sub);
		ryui_time(r);ryui_switch(r,x->on,toggle_alarm,ARG(i));ryui_on(r,edit_alarm,ARG(i));
	}
	if(al.count>=ALARM_LIMIT){return;}
	ryui_node *bar=ryui_buttons(v);
	ryui_bar(bar,RYUI_CENTER);
	ryui_on(ryui_button(bar,RYUI_I_ADD,_("Add alarm"),RYUI_PRIMARY),add_alarm,NULL);
}

/* the timer */
static long entry(void){return th*3600L+tm*60L+ts;}

static void preset(ryui_node *n,void *data){(void)n;long s=presets[INT(data)]*60L;th=(int)(s/3600);tm=(int)(s/60%60);ts=(int)(s%60);}

static void start_timer(ryui_node *n,void *data){
	(void)n;(void)data;long s=entry();
	if(!s){return;}
	reload();al.timer=time(NULL)+s;al.total=s;al.paused=0;store();
	ryui_feel(RYUI_FEEL_CONFIRM);
}

static void cancel_timer(ryui_node *n,void *data){(void)n;(void)data;reload();al.timer=0;al.paused=0;store();ryui_feel(RYUI_FEEL_CLICK);}

static void pause_timer(ryui_node *n,void *data){
	(void)n;(void)data;
	reload();
	if(al.paused){al.timer=time(NULL)+al.paused;al.paused=0;}
	else if(al.timer){long left=(long)(al.timer-time(NULL));al.paused=left>0 ? left : 1;al.timer=0;}
	store();ryui_feel(RYUI_FEEL_CLICK);
}

static void more_time(ryui_node *n,void *data){
	(void)n;(void)data;reload();
	if(al.timer){al.timer+=60;al.total+=60;store();}
	else if(al.paused){al.paused+=60;al.total+=60;store();}
}

static void build_timer(ryui_node *v){
	if(!al.timer && !al.paused){
		ryui_node *g=ryui_wheels(v,NULL,RYUI_SHIFT);
		/* TRANSLATORS: the unit after the timer's wheels: hours, minutes, seconds */
		const char *uh=_("h"),*um=_("m"),*us=_("s");
		ryui_on(ryui_wheel(g,24,th,uh),set_int,&th);ryui_on(ryui_wheel(g,60,tm,um),set_int,&tm);ryui_on(ryui_wheel(g,60,ts,us),set_int,&ts);
		ryui_node *bar=ryui_buttons(v);
		ryui_bar(bar,RYUI_CHIPS);
		for(int i=0;i<5;i++){
			char text[32],digits[12];snprintf(text,sizeof(text),_("%d min"),presets[i]);snprintf(digits,sizeof(digits),"%d",presets[i]);
			ryui_node *b=ryui_button(bar,0,text,RYUI_NORMAL);ryui_alt(b,digits);ryui_on(b,preset,ARG(i));
		}
		bar=ryui_buttons(v);
		ryui_bar(bar,RYUI_CENTER);
		ryui_node *b=ryui_button(bar,RYUI_I_PLAY,_("Start"),RYUI_PRIMARY);
		if(entry()>0){ryui_on(b,start_timer,NULL);ryui_default(b);}else{ryui_disable(b);}
		return;
	}
	/* running or paused: a ring of 60 dots, the rolling countdown, cancel, pause, a minute more */
	time_t now=time(NULL);
	long left=al.timer ? (long)(al.timer>now ? al.timer-now : 0) : al.paused,total=al.total>0 ? al.total : 1;
	char t[24],end[96];snprintf(end,sizeof(end),"%s",_("Paused"));
	duration(t,sizeof(t),left);
	if(al.timer){struct tm tm_;localtime_r(&al.timer,&tm_);char hm[8];strftime(hm,sizeof(hm),"%H:%M",&tm_);snprintf(end,sizeof(end),_("Ends at %s"),hm);}
	ryui_dial(v,left<total ? (float)left/total : 1,t,end);
	ryui_node *bar=ryui_buttons(v);
	ryui_bar(bar,RYUI_CENTER);
	ryui_on(ryui_button(bar,RYUI_I_CLOSE,_("Cancel"),RYUI_NORMAL),cancel_timer,NULL);
	ryui_on(ryui_button(bar,al.paused ? RYUI_I_PLAY : RYUI_I_PAUSE,al.paused ? _("Resume") : _("Pause"),RYUI_PRIMARY),pause_timer,NULL);
	ryui_on(ryui_button(bar,RYUI_I_ADD,_("1 min"),RYUI_NORMAL),more_time,NULL);
}

/* the stopwatch */
static uint32_t watch_ms(void){return banked+(running ? ryui_ms()-started : 0);}
static void stopwatch(char *out,size_t n,uint32_t ms){
	if(ms>=3600000){snprintf(out,n,"%u:%02u:%02u",ms/3600000,ms/60000%60,ms/1000%60);}
	else{snprintf(out,n,"%02u:%02u.%02u",ms/60000,ms/1000%60,ms/10%100);}
}

static void start_stop(ryui_node *n,void *data){
	(void)n;(void)data;
	if(running){banked=watch_ms();running=false;}
	else{started=ryui_ms();running=true;}
	ryui_feel(RYUI_FEEL_CLICK);
}

static void lap_reset(ryui_node *n,void *data){
	(void)n;(void)data;
	if(running){if(nlaps<LAPS){laps[nlaps++]=watch_ms();}}
	else{banked=0;nlaps=0;}
	ryui_feel(RYUI_FEEL_TICK);
}

static void build_watch(ryui_node *v){
	char t[24];uint32_t ms=watch_ms();bool lap=running || !ms;
	stopwatch(t,sizeof(t),ms);
	ryui_display(v,t);
	ryui_node *bar=ryui_buttons(v);
	ryui_bar(bar,RYUI_CENTER);
	ryui_node *b=ryui_button(bar,lap ? RYUI_I_LAP : RYUI_I_RESET,lap ? _("Lap") : _("Reset"),RYUI_NORMAL);
	ryui_on(b,lap_reset,NULL);
	if(!running && !ms){ryui_dim(b);}
	b=ryui_button(bar,running ? RYUI_I_PAUSE : RYUI_I_PLAY,running ? _("Stop") : _("Start"),running ? RYUI_DANGER : RYUI_PRIMARY);
	ryui_on(b,start_stop,NULL);ryui_default(b);
	ryui_scroll_here(v);
	uint32_t best=UINT32_MAX,worst=0;
	for(int i=0;i<nlaps;i++){uint32_t d=laps[i]-(i ? laps[i-1] : 0);if(d<best){best=d;}if(d>worst){worst=d;}}
	/* the newest lap on top */
	for(int i=nlaps-1;i>=0;i--){
		char n[32],lt[24],total[24];uint32_t d=laps[i]-(i ? laps[i-1] : 0);
		snprintf(n,sizeof(n),_("Lap %d"),i+1);stopwatch(lt,sizeof(lt),d);stopwatch(total,sizeof(total),laps[i]);
		ryui_tint(ryui_cells(v,n,lt,total),nlaps>=3 && d==best ? RYUI_GOOD : nlaps>=3 && d==worst ? RYUI_DANGER : RYUI_NORMAL);
	}
}

static void build_root(ryui_node *p,void *data){
	(void)data;
	/* TRANSLATORS: the clock's tab labels: about 10 characters fit */
	build_alarms(ryui_tab(p,RYUI_I_ALARM,_("Alarms")));
	/* TRANSLATORS: the clock's tab labels: about 10 characters fit */
	build_timer(ryui_tab(p,RYUI_I_TIMER,_("Timer")));
	/* TRANSLATORS: the clock's tab labels: about 10 characters fit */
	build_watch(ryui_tab(p,RYUI_I_STOPWATCH,_("Stopwatch")));
}

static long showing(void){
	time_t now=time(NULL);
	int tab=ryui_tab_index(root);
	if(tab==TAB_TIMER){return al.timer>now ? (long)(al.timer-now) : -2-al.paused;}
	return tab==TAB_ALARMS ? (long)(now/60) : -3;
}

static bool clock_step(float dt){
	(void)dt;
	bool changed=reload();
	long s=showing();
	if(changed || s!=shown){shown=s;ryui_refresh();}
	int tab=ryui_tab_index(root);
	if(tab==TAB_WATCH && running){ryui_refresh();return true;}
	struct timespec now;clock_gettime(CLOCK_REALTIME,&now);
	if(tab==TAB_TIMER && al.timer){ryui_wake(1000-now.tv_nsec/1000000+5);}
	if(tab==TAB_ALARMS){ryui_wake((60-now.tv_sec%60)*1000-now.tv_nsec/1000000+20);}
	return false;
}

static void open_new(void *data){(void)data;open_editor(-1);}

int main(int argc,char **argv){
	if(ryui_api_version()<RYUI_API_VERSION){fprintf(stderr,"yamashell-clock: libryui is too old\n");return 1;}
	ryui_translations("yamashell",NULL);
	reload();
	root=ryui_page(NULL,false);
	ryui_page_build(root,build_root,NULL);ryui_page_step(root,clock_step);
	if(argc==2){ryui_tab_show(root,!strcmp(argv[1],"timer") ? TAB_TIMER : !strcmp(argv[1],"stopwatch") ? TAB_WATCH : TAB_ALARMS);}
	if(argc==2 && !strcmp(argv[1],"new")){ryui_post(open_new,NULL);}
	return ryui_run(_("Clock"),"yamashell-clock",root);
}
