// SPDX-License-Identifier: GPL-2.0-only
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "libryui.h"

static char name[48]="Doe",note[160],pin[8],said[96]="Nothing yet";
static bool wifi=true;
static int volume=60,minutes=5,ticks,counted,pressed,calls;
static unsigned char picture[32*32*4];

static void say(const char *text){snprintf(said,sizeof(said),"%s",text);fprintf(stderr,"%s\n",said);ryui_refresh();}

static void alert_done(int button){char t[48];snprintf(t,sizeof(t),"Alert button %d",button);say(t);}
static void show_alert(ryui_node *n,void *data){(void)n;(void)data;const char *b[]={"Cancel","Delete"};ryui_alert("Delete it?","Nothing is really deleted.",b,2,alert_done);}
static void show_ok(ryui_node *n,void *data){(void)n;(void)data;ryui_alert("Just so you know",NULL,NULL,0,NULL);}

static bool ask_done(int button,const char *text){
	if(button!=1){say("Cancelled");return false;}
	if(!*text){ryui_ask_error("Type something first");return true;}
	char t[96];snprintf(t,sizeof(t),"Got: %.60s",text);say(t);ryui_feel(RYUI_FEEL_CONFIRM);
	return false;
}
static const char *const kinds[]={"Text","Number","Phone number","Password","Several lines","PIN"};
static void ask(ryui_node *n,void *data){
	(void)n;int kind=(int)(intptr_t)data;const char *b[]={"Cancel","OK"};
	ryui_ask(kinds[kind],"What you type comes back on the page.",b,2,kind,kind==RYUI_PIN ? 5 : 40,ask_done);
}

static void picked(const char *path){say(path);}
static void pick(ryui_node *n,void *data){(void)n;(void)data;ryui_pick_file("Pick a file","/usr",NULL,0,picked);}

static void build_dialogs(ryui_node *v){
	ryui_note(v,said);
	ryui_on(ryui_row(v,"Alert","Two buttons"),show_alert,NULL);
	ryui_on(ryui_row(v,"Message","The default OK"),show_ok,NULL);
	static const int order[]={RYUI_TEXT,RYUI_NUMBER,RYUI_PHONE,RYUI_PASSWORD,RYUI_PIN};
	for(int i=0;i<5;i++){ryui_on(ryui_row(v,kinds[order[i]],"Asks for it"),ask,(void *)(intptr_t)order[i]);}
	ryui_node *r=ryui_row(v,"File","Browses folders");ryui_icon(r,RYUI_I_FOLDER);ryui_on(r,pick,NULL);
}

static void paint(float x,float y,float w,float h){
	ryui_paint_fill(x+8,y+4,w-16,h-8,12,0x203040,1);
	ryui_paint_text(x+20,y+30,w-40,"Small",RYUI_SMALL,0,0xffffff,1);
	ryui_paint_text(x+w/2,y+30,0,"Medium",RYUI_MEDIUM,1,0xffb74d,1);
	ryui_paint_text(x+w-20,y+30,0,"Large",RYUI_LARGE,2,0x5fd38a,1);
	ryui_paint_icon(x+40,y+70,RYUI_I_CAMERA,RYUI_SMALL,0xffffff,1);
	ryui_paint_icon(x+90,y+70,RYUI_I_CAMERA,RYUI_MEDIUM,0xffffff,1);
	ryui_paint_icon(x+150,y+70,RYUI_I_CAMERA,RYUI_LARGE,0xffffff,1);
	ryui_paint_picture(x+w-70,y+50,32,32,picture,1);
}
static bool painted(int state,double x,double y){(void)x;(void)y;if(state==RYUI_DOWN){pressed++;say("Canvas touched");}return true;}

static void build_paint(ryui_node *v){
	struct ryui_caps c={.size=sizeof(c)};char t[96];
	ryui_caps(&c);
	if(c.canvas){ryui_canvas_touch(ryui_canvas(v,110,paint),painted);}
	snprintf(t,sizeof(t),"%dx%d at %.2f, touch %d, keys %d, api %d",c.width,c.height,c.scale,c.touch,c.keys,ryui_api_version());
	ryui_node *r=ryui_row(v,"Screen",t);ryui_wrap(r);
	snprintf(t,sizeof(t),"Touched %d, call key %d",pressed,calls);ryui_row(v,"Canvas",t);
	snprintf(t,sizeof(t),"%d from a thread, %d s here",ticks,counted);ryui_row(v,"Posts",t);
}

static void set_wifi(ryui_node *n,void *data){(void)n;(void)data;wifi=!wifi;say(wifi ? "Wi-Fi on" : "Wi-Fi off");ryui_feel(wifi ? RYUI_FEEL_ON : RYUI_FEEL_OFF);}
static void set_int(ryui_node *n,void *data){*(int *)data=ryui_value(n);fprintf(stderr,"volume %d, minutes %d\n",volume,minutes);}

static void build_widgets(ryui_node *v){
	ryui_node *r=ryui_row(v,"Wi-Fi",wifi ? "On" : "Off");ryui_icon(r,RYUI_I_WIFI);ryui_switch(r,wifi,set_wifi,NULL);ryui_on(r,set_wifi,NULL);
	ryui_on(ryui_level(v,RYUI_I_VOLUME,"Volume",volume),set_int,&volume);
	ryui_field(v,"Name",name,sizeof(name),"Your name",NULL);
	ryui_input(ryui_field(v,"PIN",pin,sizeof(pin),"4 digits",NULL),RYUI_PIN);
	ryui_input(ryui_field(v,"Note",note,sizeof(note),"Several lines",NULL),RYUI_MULTILINE);
	ryui_on(ryui_wheel(ryui_wheels(v,NULL,RYUI_ARROWS),60,minutes,"min"),set_int,&minutes);
}

static void build(ryui_node *p,void *data){
	(void)data;
	build_widgets(ryui_tab(p,RYUI_I_PALETTE,"Widgets"));
	build_dialogs(ryui_tab(p,RYUI_I_CHAT,"Dialogs"));
	build_paint(ryui_tab(p,RYUI_I_GRAPHICS,"Painting"));
}

static bool step(float dt){
	static uint32_t from;
	(void)dt;
	if(!from){from=ryui_ms();}
	int s=(int)((ryui_ms()-from)/1000);
	if(s!=counted){counted=s;ryui_refresh();}
	ryui_wake(1000-(ryui_ms()-from)%1000);
	return false;
}

static bool on_action(int action){if(action!=RYUI_ACT_CALL){return false;}calls++;say("Call key");return true;}
static bool on_text(const char *utf8){char t[64];snprintf(t,sizeof(t),"Typed %.8s",utf8);say(t);return true;}

static void tick(void *data){(void)data;ticks++;ryui_refresh();}
static void *worker(void *data){(void)data;for(;;){usleep(500000);ryui_post(tick,NULL);}return NULL;}

int main(void){
	if(ryui_api_version()<RYUI_API_VERSION){fprintf(stderr,"ryui-demo: libryui is too old\n");return 1;}
	for(int i=0;i<32*32;i++){int x=i%32,y=i/32;unsigned char *p=picture+i*4;p[0]=(unsigned char)(x*8);p[1]=(unsigned char)(y*8);p[2]=128;p[3]=255;}
	pthread_t t;
	if(pthread_create(&t,NULL,worker,NULL)){return 1;}
	ryui_on_action(on_action);ryui_on_text(on_text);
	ryui_node *p=ryui_page("ryui demo",true);
	ryui_page_build(p,build,NULL);ryui_page_step(p,step);
	int ret=ryui_run("ryui demo","ryui-demo",p);
	ryui_forget(picture);
	fprintf(stderr,"quit %d: %d posts\n",ret,ticks);
	return ret;
}
