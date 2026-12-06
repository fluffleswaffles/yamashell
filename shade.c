// SPDX-License-Identifier: GPL-2.0-only
/* the notification shade: quick toggles, system and posted notes, the toast, swiping notes away */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <unistd.h>
#include <linux/input.h>
#include "ui.h"
#include "haptics.h"
#include "../charging/state.h"

struct toggle toggles[]={{"WLAN",0xe648,false,true},{"Bluetooth",0xe1a9,false,true},{"Silent",0xe04f,false,false},{"Torch",0xe3e7,false,false}};
#define NTOGGLES (int)(sizeof(toggles)/sizeof(*toggles))
#define TORCH_LED "/sys/class/leds/e6:white:torch/brightness"
#define TORCH_MS (15*60*1000)

static const struct note *toast_note(struct ui *u){
	const struct note *n;int count=notify_list(&n);
	for(int i=0;i<count;i++){if(n[i].id==u->toast_id){return &n[i];}}
	return NULL;
}

/* a notification icon in the atlas  */
static int icon_slot(struct ui *u,const char *name){
	int k=-1,old=0;
	for(int i=0;i<NOTE_SLOTS && k<0;i++){
		if(!strcmp(u->nicons[i].name,name)){k=i;}
		else if(u->nicons[i].used<u->nicons[old].used){old=i;}
	}
	if(k<0){
		struct nicon *c=&u->nicons[k=old];
		unsigned char *big=icon_load(name,40),*small=big ? icon_load(name,20) : NULL;
		snprintf(c->name,sizeof(c->name),"%s",name);
		c->ok=big && small;
		if(c->ok){
			int i=APP_SLOTS+k,ax=i%(ATLAS_W/ICON)*ICON,ay=GLYPHS_H+i/(ATLAS_W/ICON)*ICON;
			for(int y=0;y<40;y++){memcpy(u->pixels+((size_t)(ay+y)*ATLAS_W+ax)*4,big+(size_t)y*40*4,40*4);}

			for(int y=0;y<20;y++){for(int x=0;x<20;x++){
				const unsigned char *p=small+((size_t)y*20+x)*4;unsigned char *d=u->pixels+((size_t)(ay+y)*ATLAS_W+ax+42+x)*4;
				float luma=p[3] ? (.3f*p[0]+.59f*p[1]+.11f*p[2])/p[3] : 0;
				d[0]=d[1]=d[2]=d[3]=(unsigned char)(p[3]*(.35f+.65f*fminf(luma,1)));
			}}
			dirty_rows(u,ay,ay+40);
		}
		free(big);free(small);
	}
	u->nicons[k].used=++u->nicon_tick;
	return u->nicons[k].ok ? k : -1;
}

/* the note's own icon, else the icon of the app that sent it, -1 = the default bell */
int note_slot(struct ui *u,const struct note *n){
	int k=n->icon[0] ? icon_slot(u,n->icon) : -1;
	for(int i=0;i<u->napps && k<0;i++){
		struct app *a=&u->apps[i];
		if(a->icon_name && n->app[0] && (!strcasecmp(a->name,n->app) || !strcasecmp(a->icon_name,n->app))){k=icon_slot(u,a->icon_name);}
	}
	return k;
}

/* size 40 (colour) or 20 (status bar: only the shape, white like android) from a slot, the glyph ic without one */
void note_icon(struct ui *u,struct layer *l,float cx,float cy,int slot,uint32_t ic,int size,float a){
	bool small=size==20;
	if(slot<0){icon(u,l,cx,cy,ic,size*3/4,small ? white(.9f*a) : rgb(theme_accent,a));return;}
	int i=APP_SLOTS+slot;
	quad_atlas(l,i%(ATLAS_W/ICON)*ICON+(small ? 42 : 0),GLYPHS_H+i/(ATLAS_W/ICON)*ICON,size,size,roundf(cx-size/2.f),roundf(cy-size/2.f),size,size,white(small ? .9f*a : a),2);
}

/* icon, title and one line of text, cut to the screen */
static void note_row(struct ui *u,struct layer *l,float x,float y,float w,uint32_t ic,int slot,const char *title,const char *sub,float a){
	char buf[200];
	note_icon(u,l,x+26,y+34,slot,ic,40,a);
	fit_text(u,F_TEXT,title,19,w-74,buf,sizeof(buf));
	text(u,l,F_TEXT,x+58,y+30,buf,19,white(a),0);
	fit_text(u,F_TEXT,sub,15,w-74,buf,sizeof(buf));
	text(u,l,F_TEXT,x+58,y+53,buf,15,white(.65f*a),0);
}

/* icon, track and knob */
static void slider(struct ui *u,struct layer *l,int k,float x,float y,float w){
	int v=level_get(k);float a=v<0 ? .42f : 1,tx=x+44,tw=w-56,cy=y+20,f=v<0 ? 0 : tw*v/100.f;
	icon(u,l,x+18,cy,k==LEVEL_BRIGHTNESS ? I_BRIGHTNESS : I_VOLUME,24,white(.85f*a));
	rect(l,tx,cy-3,tw,6,3,rgb(0x484848,a),rgb(0x484848,a));
	if(v<0){return;}
	rect(l,tx,cy-3,f,6,3,rgb(theme_accent,1),rgb(theme_accent2,1));
	rect(l,tx+f-10,cy-10,20,20,10,white(1),white(1));
	/* the item reaches past the track ends so 0 and 100 are easy to hit */
	item(u,L_SHADE,A_SLIDER,k,tx-12,y,tw+24,40);
}

static void detent(int was,int now){
	if(now==was){return;}
	if(now<=0 || now>=100){haptics_play(HAPTIC_CLICK);}
	else if(was/10!=now/10 || was<=0){haptics_play(HAPTIC_TICK);}
}

void slider_set(struct server *s,const struct item *it,double x){
	int was=level_get(it->arg);
	level_set(it->arg,(int)lround((x-it->x-12)*100/(it->w-24)));
	detent(was,level_get(it->arg));
	s->ui->dirty=true;schedule_repaint(s,true);
}

void slider_step(struct server *s,const struct item *it,int step){
	int was=level_get(it->arg);
	level_set(it->arg,was+step);
	detent(was,level_get(it->arg));
	s->ui->dirty=true;schedule_repaint(s,true);
}

/* the sheet's gradient at y, so the covers over the scrolled list match the background */
static struct col shade_col(float y){
	float t=clampf((y+screen_h*.25f)/(screen_h*1.25f),0,1);
	return rgb((uint32_t)(0x26-0x1c*t)*0x010101,.97f);
}

/* background behind the list, the list itself, then covers with the toggles above and the handle below */
void shade_build(struct ui *u){
	struct layer *bg=&u->layers[L_SHADE],*list=&u->layers[L_NOTES],*top=&u->layers[L_SHADE_TOP],*toast=&u->layers[L_TOAST];struct status st=u->st;
	float y0=-screen_h*.25f;
	/* side by side in landscape, one under the other in portrait*/
	bool wide=screen_w>screen_h;float extra=wide ? 44 : 84;
	u->list_top=STATUS+142+extra;u->list_bottom=screen_h-BOTTOM;
	rect(bg,0,u->list_top,screen_w,u->list_bottom-u->list_top,0,shade_col(u->list_top),shade_col(u->list_bottom));
	rect(top,0,y0,screen_w,u->list_top-y0,0,shade_col(y0),shade_col(u->list_top));
	rect(top,0,u->list_bottom,screen_w,screen_h-u->list_bottom,0,shade_col(u->list_bottom),shade_col(screen_h));
	float gw=(screen_w-24)/(float)NTOGGLES,tw=gw-12<88 ? gw-12 : 88;
	for(int i=0;i<NTOGGLES;i++){
		struct toggle *t=&toggles[i];float x=12+gw*i+(gw-tw)/2,y=STATUS+14;float a=t->na ? .42f : 1;
		if(t->on){rect(top,x,y,tw,60,10,rgb(theme_accent,a),rgb(theme_accent2,a));}
		else{rect(top,x,y,tw,60,10,rgb(0x484848,a),rgb(0x1f1f1f,a));}
		icon(u,top,x+tw/2,y+30,t->icon,32,white(a));
		text(u,top,F_TEXT,x+tw/2,y+82,t->name,14,white(.75f*a),1);
		item(u,L_SHADE,A_TOGGLE,i,x-4,y-4,tw+8,96);
	}
	for(int k=0;k<=LEVEL_VOLUME;k++){
		float sw=wide ? (screen_w-24)/2.f : screen_w-24;
		slider(u,top,k,12+(wide ? k*sw : 0),STATUS+108+(wide ? 0 : k*40),sw);
	}
	text(u,top,F_TEXT,16,STATUS+130+extra,"Notifications",15,white(.65f),0);
	float ny=u->list_top;
	struct{uint32_t icon;const char *title;char sub[96];bool show;}notes[3]={
		{I_USB,"USB connected","Shell on ttyGS0",st.usb},
		{st.charging ? I_CHARGING : I_BATTERY,"Battery","",st.pct>=0 || st.charge_mode==CHARGE_ERROR},
		{I_CARD,"Memory card","Root filesystem on mmcblk0p2",st.card}};
	if(st.pct>=0){snprintf(notes[1].sub,sizeof(notes[1].sub),"%d%%, %s",st.pct,st.charging ? "charging" : st.charger ? "charger connected" : "on battery");}
	if(st.charge_mode==CHARGE_ERROR){snprintf(notes[1].sub,sizeof(notes[1].sub),"Charging control unavailable");}
	else if(st.charge_mode>=0 && st.pct>=0){
		snprintf(notes[1].sub,sizeof(notes[1].sub),"%d%%, %s, %+d mA",st.pct,
			st.charge_mode==CHARGE_FULL ? "full" : st.charging ? "charging" : st.charger ? "charger connected" : "on battery",st.net_ma);
	}

	for(int i=0;i<3;i++){
		if(!notes[i].show){continue;}
		note_row(u,list,12,ny,screen_w-24,notes[i].icon,-1,notes[i].title,notes[i].sub,1);
		rect(list,12,ny+68,screen_w-24,1,0,white(.12f),white(.12f));
		ny+=70;
	}
	/* posted notes under the system ones, swiped sideways they go away */
	const struct note *posted;int nposted=notify_list(&posted);
	for(int i=0;i<nposted;i++){
		if(posted[i].id==u->swipe_id){u->swipe_y=ny;}
		else{note_row(u,list,12,ny,screen_w-24,I_NOTE,note_slot(u,&posted[i]),posted[i].title,posted[i].body,1);}
		rect(list,12,ny+68,screen_w-24,1,0,white(.12f),white(.12f));
		item(u,L_NOTES,A_NOTE,i,12,ny,screen_w-24,68);
		ny+=70;
	}
	u->notes_scroll.max=fmaxf(0,ny-u->list_bottom);

	/* toast: the newest posted note, slides out from under the status bar */
	const struct note *t=toast_note(u);
	if(t){
		rect(toast,8,STATUS+6,screen_w-16,TOAST_H,12,rgb(0x333333,.97f),rgb(0x1a1a1a,.97f));
		note_row(u,toast,8,STATUS+3,screen_w-16,I_NOTE,note_slot(u,t),t->title,t->body,1);
	}

	rect(top,screen_w/2.f-36,screen_h-14,72,6,3,white(.5f),white(.5f));
	item(u,L_SHADE,A_CLOSE,0,screen_w/2.f-80,screen_h-BOTTOM,160,BOTTOM);
}

void ui_notes_changed(struct server *s,uint32_t new_id){
	struct ui *u=s->ui;
	if(!u){return;}
	if(new_id){
		u->toast_id=new_id;
		if(!is_open(&u->shade)){spring_to(&u->toast,1);wl_event_source_timer_update(u->toast_hide,TOAST_MS);}
	}
	if(!toast_note(u)){spring_to(&u->toast,0);}
	u->dirty=true;schedule_repaint(s,true);
}

static int toast_timeout(void *data){
	struct server *s=data;const struct note *t=toast_note(s->ui);
	/* a critical toast waits for the user */
	if(t && t->critical){return 0;}
	spring_to(&s->ui->toast,0);schedule_repaint(s,true);
	return 0;
}

static const struct{int level;uint32_t icon;const char *name;}vol_rows[]={
	{LEVEL_VOLUME,I_VOLUME,"Media"},{LEVEL_RING,I_RING,"Ringtone"},{LEVEL_NOTIFY,I_NOTE,"Notifications"},{LEVEL_ALARM,I_ALARM,"Alarms"},
};
#define VOL_ROWS (int)(sizeof(vol_rows)/sizeof(*vol_rows))
#define VOL_H 76
#define VOL_ROW 68
#define VOL_BTN 48
#define VOL_BTN_GAP 16
#define VOL_PAD 24
#define VOL_TX 74
#define VOL_PCT_COL 84
#define VOL_PCT_ROW 72
#define JACK_OSD_H 58

static uint32_t sound_mode_icon(int mode){
	return mode==SOUND_MODE_DND ? I_DND : mode==SOUND_MODE_SILENT ? I_VIBRATE : I_NOTE;
}

static void sync_sound_toggle(int mode){
	toggles[T_SILENT].on=mode!=SOUND_MODE_NORMAL;
	toggles[T_SILENT].icon=sound_mode_icon(mode);
	toggles[T_SILENT].name=mode==SOUND_MODE_DND ? "DND" : mode==SOUND_MODE_SILENT ? "Silent" : "Sound";
}

static void osd_panel(struct ui *u,float *x,float *y,float *w,float *h){
	*w=fminf(screen_w-16,540);*h=VOL_H+u->osd_more.x*(VOL_ROWS-1)*VOL_ROW;
	*x=(screen_w-*w)/2;*y=STATUS+6-(1-u->osd.x)*(STATUS+12+*h);
}

static void osd_track(struct ui *u,int i,float *tx,float *tw,float *cy){
	float px,py,pw,ph;osd_panel(u,&px,&py,&pw,&ph);
	*tx=px+VOL_TX;
	if(!i){*tw=pw-VOL_TX-VOL_PCT_COL-2*VOL_BTN-VOL_BTN_GAP-VOL_PAD;*cy=py+VOL_H/2.f;}
	else{*tw=pw-VOL_TX-VOL_PCT_ROW-VOL_PAD;*cy=py+VOL_H+(i-1)*VOL_ROW+44;}
}

static void osd_button(struct ui *u,int more,float *cx,float *cy){
	float px,py,pw,ph;osd_panel(u,&px,&py,&pw,&ph);
	*cx=px+pw-VOL_PAD-VOL_BTN/2.f-(more ? 0 : VOL_BTN+VOL_BTN_GAP);*cy=py+VOL_H/2.f;
}

static void osd_arm(struct server *s){
	struct ui *u=s->ui;
	wl_event_source_timer_update(u->osd_hide,is_open(&u->osd_more) ? 0 : OSD_MS);
}

void osd_show(struct server *s){
	struct ui *u=s->ui;
	spring_to(&u->jack_osd,0);wl_event_source_timer_update(u->jack_hide,0);
	for(int i=0;i<VOL_ROWS;i++){u->osd_levels[i]=level_get(vol_rows[i].level);}
	spring_to(&u->osd,1);osd_arm(s);
	schedule_repaint(s,true);
}

static int osd_timeout(void *data){
	struct server *s=data;
	if(s->ui->osd_drag>=0 || is_open(&s->ui->osd_more)){osd_arm(s);return 0;}
	spring_to(&s->ui->osd,0);spring_to(&s->ui->osd_more,0);schedule_repaint(s,true);
	return 0;
}

static int jack_osd_timeout(void *data){
	struct server *s=data;
	spring_to(&s->ui->jack_osd,0);schedule_repaint(s,true);
	return 0;
}

void ui_headphones_connected(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	if(!is_open(&u->osd)){
		spring_to(&u->jack_osd,1);
		wl_event_source_timer_update(u->jack_hide,JACK_OSD_MS);
	}
	haptics_play(HAPTIC_TICK);
	schedule_repaint(s,true);
}

static void osd_set(struct server *s,int i,double x){
	struct ui *u=s->ui;float tx,tw,cy;osd_track(u,i,&tx,&tw,&cy);
	int was=u->osd_levels[i],v=(int)lround((x-tx)*100/tw);
	level_set(vol_rows[i].level,v);u->osd_levels[i]=level_get(vol_rows[i].level);
	if((vol_rows[i].level==LEVEL_RING || vol_rows[i].level==LEVEL_NOTIFY) && u->osd_levels[i]>0 && sound_mode()!=SOUND_MODE_NORMAL){
		config_set("silent","0");sync_sound_toggle(SOUND_MODE_NORMAL);u->dirty=true;
	}
	if(u->osd_levels[i]!=was){haptics_play(u->osd_levels[i]<=0 || u->osd_levels[i]>=100 ? HAPTIC_CLICK : was/10!=u->osd_levels[i]/10 ? HAPTIC_TICK : -1);}
	schedule_repaint(s,true);
}

bool osd_touch(struct server *s,double x,double y,int state){
	struct ui *u=s->ui;float px,py,pw,ph,bx,by;
	if(u->locked){return false;}
	if(!is_open(&u->osd) && u->osd_drag<0){
		if(is_open(&u->jack_osd) && state==1 && y>=STATUS && y<=STATUS+12+JACK_OSD_H){
			spring_to(&u->jack_osd,0);wl_event_source_timer_update(u->jack_hide,0);schedule_repaint(s,true);return true;
		}
		return false;
	}
	osd_arm(s);
	if(u->osd_drag>=0){
		if(state==2){osd_set(s,u->osd_drag,x);}
		else if(state==0){u->osd_drag=-1;schedule_repaint(s,true);}
		return true;
	}
	if(state!=1){return true;}
	osd_panel(u,&px,&py,&pw,&ph);
	if(x<px || x>=px+pw || y<py || y>=py+ph){spring_to(&u->osd,0);spring_to(&u->osd_more,0);schedule_repaint(s,true);return true;}
	for(int more=0;more<2;more++){
		osd_button(u,more,&bx,&by);
		if(fabs(x-bx)>VOL_BTN/2.f+4 || fabs(y-by)>VOL_BTN/2.f+4){continue;}
		if(more){spring_to(&u->osd_more,is_open(&u->osd_more) ? 0 : 1);haptics_play(HAPTIC_CLICK);osd_arm(s);}
		else{
			int next=(sound_mode()+1)%3;
			haptics_play(next==SOUND_MODE_DND ? HAPTIC_OFF : next==SOUND_MODE_SILENT ? HAPTIC_CLICK : HAPTIC_ON);
			shade_sound_mode(s,next);
		}
		schedule_repaint(s,true);
		return true;
	}
	int rows=is_open(&u->osd_more) ? VOL_ROWS : 1;
	for(int i=0;i<rows;i++){
		float tx,tw,cy;osd_track(u,i,&tx,&tw,&cy);
		if(fabs(y-cy)<(i ? VOL_ROW : VOL_H)/2.f && x>=tx-16 && x<=tx+tw+16){u->osd_drag=i;osd_set(s,i,x);return true;}
	}
	return true;
}

void osd_draw(struct ui *u,struct layer *dyn){
	if(u->osd.x<=.01f){return;}
	float px,py,pw,ph,bx,by;osd_panel(u,&px,&py,&pw,&ph);
	rect(dyn,px,py,pw,ph,VOL_H/2.f,rgb(0x333333,.97f),rgb(0x1a1a1a,.97f));
	for(int i=0;i<VOL_ROWS;i++){
		float a=i ? clampf((u->osd_more.x-(i-1)*.25f)*4,0,1) : 1,tx,tw,cy;
		if(a<=.01f){continue;}
		osd_track(u,i,&tx,&tw,&cy);
		char buf[16];int v=u->osd_levels[i]<0 ? 0 : u->osd_levels[i];
		snprintf(buf,sizeof(buf),"%d%%",v);
		icon(u,dyn,px+VOL_PAD+18,cy,i || v ? vol_rows[i].icon : I_VOLUME_OFF,28,white(a));
		if(i){text(u,dyn,F_TEXT,tx,cy-18,vol_rows[i].name,16,white(.75f*a),0);}
		rect(dyn,tx,cy-3,tw,6,3,white(.25f*a),white(.25f*a));
		if(v){rect(dyn,tx,cy-3,tw*v/100.f,6,3,rgb(theme_accent,a),rgb(theme_accent2,a));}
		float r=u->osd_drag==i ? 12 : 9;
		rect(dyn,tx+tw*v/100.f-r,cy-r,2*r,2*r,r,white(a),white(a));
		if(!i){text(u,dyn,F_TEXT,tx+tw+VOL_PCT_COL/2.f,cy+6,buf,17,white(.9f*a),1);}
		else{text(u,dyn,F_TEXT,px+pw-VOL_PAD,cy+6,buf,17,white(.9f*a),2);}
	}
	int sm=sound_mode();
	for(int more=0;more<2;more++){
		osd_button(u,more,&bx,&by);
		bool on=!more && sm!=SOUND_MODE_NORMAL;
		rect(dyn,bx-VOL_BTN/2.f,by-VOL_BTN/2.f,VOL_BTN,VOL_BTN,VOL_BTN/2.f,on ? rgb(theme_accent,1) : white(.12f),on ? rgb(theme_accent2,1) : white(.12f));
		icon(u,dyn,bx,by,more ? I_MORE : sound_mode_icon(sm),26,white(1));
	}
}

void jack_osd_draw(struct ui *u,struct layer *dyn){
	if(u->jack_osd.x<=.01f){return;}
	static const char *const msg="Headphones connected";
	float tw=text(u,dyn,F_TEXT,0,-100,msg,18,white(0),0);
	float w=fminf(screen_w-16,56+tw+24),h=JACK_OSD_H;
	float x=(screen_w-w)/2,y=STATUS+6-(1-u->jack_osd.x)*(STATUS+12+h);
	rect(dyn,x,y,w,h,h/2.f,rgb(0x333333,.97f),rgb(0x1a1a1a,.97f));
	icon(u,dyn,x+30,y+h/2.f,I_HEADSET,26,white(1));
	text(u,dyn,F_TEXT,x+54,y+h/2.f+6,msg,18,white(.95f),0);
}

static const char *const symbols[]={"€","£","¥","$","&","^","|","~","`","[","]","{","}","<",">","\\","°","§","«","»","–","—","…","•","±","×","÷","№","ё","Ё","¡","¿"};
#define NSYMBOLS (int)(sizeof(symbols)/sizeof(*symbols))
#define SYM_COLS 8
#define SYM_CELL 40

static void symbols_panel(struct ui *u,float *x,float *y,float *w,float *h){
	*w=SYM_COLS*SYM_CELL+16;*h=(NSYMBOLS+SYM_COLS-1)/SYM_COLS*SYM_CELL+16;
	*x=(screen_w-*w)/2;*y=screen_h-*h-12+(1-u->sym.x)*(*h+24);
}

void ui_symbols(struct server *s){
	struct ui *u=s->ui;
	if(!u){return;}
	bool on=!is_open(&u->sym);

	if(on && (!s->focus || u->home)){return;}
	spring_to(&u->sym,on ? 1 : 0);
	if(on){u->sym_focus=0;}
	schedule_repaint(s,true);
}

static void symbol_pick(struct server *s,int i){
	const char *p=symbols[i];
	spring_to(&s->ui->sym,0);schedule_repaint(s,true);
	input_type(s,utf8(&p));
}

bool symbols_key(struct server *s,uint32_t key,uint32_t state){
	struct ui *u=s->ui;int f=u->sym_focus;
	if(!is_open(&u->sym)){return false;}
	if(!state){return true;}
	if(key==KEY_LEFT && f%SYM_COLS){f--;}
	else if(key==KEY_RIGHT && f%SYM_COLS<SYM_COLS-1 && f+1<NSYMBOLS){f++;}
	else if(key==KEY_UP && f>=SYM_COLS){f-=SYM_COLS;}
	else if(key==KEY_DOWN && f+SYM_COLS<NSYMBOLS){f+=SYM_COLS;}
	else if(key==KEY_OK || key==KEY_ENTER){symbol_pick(s,f);return true;}
	else if(key!=KEY_LEFT && key!=KEY_RIGHT && key!=KEY_UP && key!=KEY_DOWN){

		spring_to(&u->sym,0);schedule_repaint(s,true);
		return key==KEY_ESC || key==KEY_BACKSPACE;
	}
	u->sym_focus=f;schedule_repaint(s,true);
	return true;
}

bool symbols_touch(struct server *s,double x,double y){
	struct ui *u=s->ui;float px,py,pw,ph;
	if(!is_open(&u->sym)){return false;}
	symbols_panel(u,&px,&py,&pw,&ph);
	int c=(int)floor((x-px-8)/SYM_CELL),r=(int)floor((y-py-8)/SYM_CELL),i=r*SYM_COLS+c;
	if(c>=0 && c<SYM_COLS && r>=0 && i<NSYMBOLS){symbol_pick(s,i);}
	else{spring_to(&u->sym,0);schedule_repaint(s,true);}
	return true;
}

void symbols_draw(struct ui *u,struct layer *dyn){
	float px,py,pw,ph;
	if(u->sym.x<=.01f){return;}
	symbols_panel(u,&px,&py,&pw,&ph);
	rect(dyn,px,py,pw,ph,16,rgb(0x333333,.97f),rgb(0x1a1a1a,.97f));
	for(int i=0;i<NSYMBOLS;i++){
		float x=px+8+(i%SYM_COLS)*SYM_CELL,y=py+8+(i/SYM_COLS)*SYM_CELL;
		if(i==u->sym_focus){rect(dyn,x+2,y+2,SYM_CELL-4,SYM_CELL-4,8,rgb(theme_accent,1),rgb(theme_accent2,1));}
		text(u,dyn,F_TEXT,x+SYM_CELL/2.f,y+SYM_CELL/2.f+7,symbols[i],20,white(1),1);
	}
}

bool toast_shown(struct ui *u){return is_open(&u->toast) && toast_note(u);}

void open_shade(struct server *s,bool on){
	struct ui *u=s->ui;
	spring_to(&u->shade,on ? 1 : 0);u->focus=-1;
	if(on){spring_to(&u->toast,0);u->dirty=true;}
	schedule_repaint(s,true);
}

/* the row leaves the shade layer and follows the swipe spring */
void swipe_start(struct ui *u,uint32_t id){
	u->swipe_id=id;u->swipe_out=false;u->swipe=(struct spring){0,0,0};u->dirty=true;
}
void swipe_away(struct ui *u,float dir){u->swipe_out=true;spring_to(&u->swipe,dir>0 ? 1.2f : -1.2f);}

void shade_step(struct ui *u,float dt){
	if(u->swipe_id && u->gesture!=G_NOTE){
		spring_step(&u->swipe,dt,u->swipe_out ? 500 : 400);
		/* out of sight: closed for real; back home: drawn by the shade layer again */
		if(u->swipe_out && fabsf(u->swipe.x)>=1){uint32_t id=u->swipe_id;u->swipe_id=0;u->dirty=true;notify_close(id);}
		else if(!u->swipe_out && !spring_moving(&u->swipe)){u->swipe_id=0;u->dirty=true;}
	}
}

void shade_draw_swipe(struct ui *u,struct layer *dyn){
	if(u->swipe_id && u->shade.x>0){
		const struct note *n;int count=notify_list(&n),i=0;
		while(i<count && n[i].id!=u->swipe_id){i++;}
		/* closed by its app meanwhile */
		if(i==count){u->swipe_id=0;u->dirty=true;}
		else{note_row(u,dyn,12+u->swipe.x*screen_w,u->swipe_y-(1-u->shade.x)*screen_h-u->notes_scroll.x,screen_w-24,I_NOTE,note_slot(u,&n[i]),n[i].title,n[i].body,clampf(1-fabsf(u->swipe.x),0,1));}
	}
}

static bool torch_write(bool on){
	int fd=open(TORCH_LED,O_WRONLY|O_CLOEXEC);
	if(fd<0){return false;}
	bool ok=write(fd,on ? "1\n" : "0\n",2)==2;
	close(fd);
	return ok;
}

void shade_torch(struct server *s,bool on){
	if(!torch_write(on)){on=false;}
	toggles[T_TORCH].on=on;s->ui->dirty=true;
	wl_event_source_timer_update(s->ui->torch_off,on ? TORCH_MS : 0);
	schedule_repaint(s,true);
}

static int torch_timeout(void *data){shade_torch(data,false);return 0;}

/* 3-state sound mode: 0=normal, 1=silent, 2=dnd */
void shade_sound_mode(struct server *s,int mode){
	if(mode<SOUND_MODE_NORMAL || mode>SOUND_MODE_DND){mode=SOUND_MODE_NORMAL;}
	int was=sound_mode();
	char buf[16];
	if(was==SOUND_MODE_NORMAL && mode!=SOUND_MODE_NORMAL){
		int rv=level_get(LEVEL_RING),nv=level_get(LEVEL_NOTIFY);
		if(rv>0){snprintf(buf,sizeof(buf),"%d",rv);config_set("ring_volume_saved",buf);}
		if(nv>0){snprintf(buf,sizeof(buf),"%d",nv);config_set("notification_volume_saved",buf);}
		level_set(LEVEL_RING,0);level_set(LEVEL_NOTIFY,0);
	}else if(was!=SOUND_MODE_NORMAL && mode==SOUND_MODE_NORMAL){
		if(level_get(LEVEL_RING)==0){
			int rv=config_get("ring_volume_saved",buf,sizeof(buf)) ? atoi(buf) : 50;
			level_set(LEVEL_RING,rv>0 ? rv : 50);
		}
		if(level_get(LEVEL_NOTIFY)==0){
			int nv=config_get("notification_volume_saved",buf,sizeof(buf)) ? atoi(buf) : 50;
			level_set(LEVEL_NOTIFY,nv>0 ? nv : 50);
		}
	}else if(mode!=SOUND_MODE_NORMAL){
		level_set(LEVEL_RING,0);level_set(LEVEL_NOTIFY,0);
	}
	snprintf(buf,sizeof(buf),"%d",mode);
	config_set("silent",buf);
	sync_sound_toggle(mode);
	for(int i=0;i<VOL_ROWS;i++){s->ui->osd_levels[i]=level_get(vol_rows[i].level);}
	s->ui->dirty=true;
	if(mode!=SOUND_MODE_NORMAL){sound_stop(s->ui->ring_pid);s->ui->ring_pid=0;}
	if(mode==SOUND_MODE_DND){haptics_ring(false);}
	schedule_repaint(s,true);
}

void shade_init(struct server *s){
	s->ui->toast_hide=wl_event_loop_add_timer(s->loop,toast_timeout,s);
	s->ui->osd_hide=wl_event_loop_add_timer(s->loop,osd_timeout,s);
	s->ui->jack_hide=wl_event_loop_add_timer(s->loop,jack_osd_timeout,s);
	s->ui->osd_drag=-1;
	s->ui->torch_off=wl_event_loop_add_timer(s->loop,torch_timeout,s);
	toggles[T_TORCH].na=access(TORCH_LED,W_OK)!=0;
	sync_sound_toggle(sound_mode());
	notify_init(s);
}

void shade_finish(struct ui *u){
	if(toggles[T_TORCH].on){torch_write(false);toggles[T_TORCH].on=false;}
	wl_event_source_remove(u->toast_hide);wl_event_source_remove(u->osd_hide);wl_event_source_remove(u->jack_hide);wl_event_source_remove(u->torch_off);
	notify_finish();
}