// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "image.h"
#include "video.h"
#include "libryui.h"

#define THUMBS 120		/* kept in memory, about 50 KB each */
#define STILLS 3		/* the picture in the viewer and its neighbours */
#define MOST 1700
#define DEPTH 4
#define ZOOM_MAX 6.f
#define SKIP 5

struct item{char *path;bool video,tried,busy,gone,kept;time_t when;off_t size;double seconds;unsigned char *thumb;uint32_t used;ryui_node *node[2];};
static struct item **items;
static int nitems,cap_items,thumb_pw,thumb_ph;
static time_t scanned;

static struct ryui_caps caps(void){struct ryui_caps c={.size=sizeof(c)};ryui_caps(&c);return c;}
static const char *name_of(const char *path){const char *s=strrchr(path,'/');return s ? s+1 : path;}

/* the worker: one picture at a time */
enum{J_THUMB,J_STILL,J_DETAIL};
struct job{struct item *it;char *path;int kind,w,h;unsigned char *rgb;uint16_t *px;int rw,rh,fw,fh;double seconds;};
static pthread_mutex_t job_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_cond=PTHREAD_COND_INITIALIZER;
static struct job *job;
static bool working;
static void job_done(void *data);
static void still_drop(const struct item *it);

/* w x h of a picture around the point mx, my of it, smoothed, as 565 with an ordered dither */
static void resample(const unsigned char *rgb,int sw,int sh,float mx,float my,float scale,uint16_t *out,int w,int h){
	static const uint8_t bayer[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
	int inc=(int)(65536/scale),x0=(int)((mx*sw-w/2.f/scale)*65536),y0=(int)((my*sh-h/2.f/scale)*65536);
	int most_x=(sw-1)<<16,most_y=(sh-1)<<16;
	for(int y=0;y<h;y++){
		int64_t fy=y0+(int64_t)y*inc;fy=fy<0 ? 0 : fy>most_y ? most_y : fy;
		int sy=(int)(fy>>16),ky=(int)(fy>>8)&255;
		const unsigned char *a=rgb+(size_t)sy*sw*3,*b=sy+1<sh ? a+sw*3 : a;
		uint16_t *d=out+(size_t)y*w;int64_t fx=x0;
		for(int x=0;x<w;x++,fx+=inc){
			int px=(int)(fx<0 ? 0 : fx>most_x ? most_x : fx),sx=px>>16,kx=px>>8&255,n=sx+1<sw ? 3 : 0,t=bayer[(y&3)*4+(x&3)],c[3];
			const unsigned char *p=a+sx*3,*q=b+sx*3;
			for(int i=0;i<3;i++){c[i]=((p[i]*(256-kx)+p[i+n]*kx)*(256-ky)+(q[i]*(256-kx)+q[i+n]*kx)*ky)>>16;}
			int r=c[0]+t/2,g=c[1]+t/4,l=c[2]+t/2;
			d[x]=(uint16_t)((r>255 ? 255 : r)>>3<<11|(g>255 ? 255 : g)>>2<<5|(l>255 ? 255 : l)>>3);
		}
	}
}

/* the whole picture as large as fits w x h */
static void read_still(struct job *j){
	int w=j->w,h=j->h;
	if(j->it->video){j->rw=w;j->rh=w*9/16;j->fw=j->rw;j->fh=j->rh;j->rgb=video_still(j->path,j->rw,j->rh,&j->seconds);}
	else{j->rgb=image_read(j->path,w,h,&j->rw,&j->rh,&j->fw,&j->fh);}
	if(!j->rgb){return;}
	float k=fminf((float)w/j->rw,(float)h/j->rh);
	w=(int)(j->rw*k+.5f);h=(int)(j->rh*k+.5f);w=w<2 ? 2 : w&~1;h=h<1 ? 1 : h;
	if((j->px=malloc((size_t)w*h*2))){resample(j->rgb,j->rw,j->rh,.5f,.5f,(float)w/j->rw,j->px,w,h);j->rw=w;j->rh=h;}
	free(j->rgb);j->rgb=NULL;
}

static void *worker(void *data){
	(void)data;
	for(;;){
		pthread_mutex_lock(&job_lock);
		while(!job){pthread_cond_wait(&job_cond,&job_lock);}
		struct job *j=job;job=NULL;
		pthread_mutex_unlock(&job_lock);
		if(j->kind==J_STILL){read_still(j);}
		else if(j->kind==J_DETAIL){j->rgb=image_read(j->path,j->w,j->h,&j->rw,&j->rh,&j->fw,&j->fh);}
		else if(j->it->video){j->rgb=video_still(j->path,j->w,j->h,&j->seconds);}
		else{j->rgb=image_load(j->path,j->w,j->h);}
		ryui_post(job_done,j);
	}
	return NULL;
}

static bool job_start(struct item *it,int kind,int w,int h){
	struct job *j=calloc(1,sizeof(*j));
	if(!j || !(j->path=strdup(it->path))){free(j);return false;}
	j->it=it;j->kind=kind;j->w=w;j->h=h;it->busy=working=true;
	pthread_mutex_lock(&job_lock);job=j;pthread_cond_signal(&job_cond);pthread_mutex_unlock(&job_lock);
	return true;
}

/* the list */
static void item_free(struct item *it){
	if(it->busy){it->gone=true;return;}
	still_drop(it);ryui_forget(it->thumb);free(it->thumb);free(it->path);free(it);
}

static int kind_of(const char *name){
	const char *x=strrchr(name,'.');
	if(!x){return 0;}
	return !strcasecmp(x,".jpg") || !strcasecmp(x,".jpeg") || !strcasecmp(x,".png") ? 1 : !strcasecmp(x,".h264") || !strcasecmp(x,".264") ? 2 : 0;
}

static void add_item(const char *path,const struct stat *st,int kind){
	for(int i=0;i<nitems;i++){
		struct item *it=items[i];
		if(strcmp(it->path,path)){continue;}
		if(it->when==st->st_mtime && it->size==st->st_size){it->kept=true;return;}
	}
	if(nitems==cap_items){
		int cap=cap_items ? cap_items*2 : 64;struct item **n=realloc(items,(size_t)cap*sizeof(*n));
		if(!n){return;}
		items=n;cap_items=cap;
	}
	struct item *it=calloc(1,sizeof(*it));
	if(!it || !(it->path=strdup(path))){free(it);return;}
	it->video=kind==2;it->when=st->st_mtime;it->size=st->st_size;it->kept=true;
	items[nitems++]=it;
}

static void scan(const char *dir,int depth){
	DIR *d=opendir(dir);
	if(!d){return;}
	for(struct dirent *e;(e=readdir(d));){
		char path[1024];struct stat st;int kind=kind_of(e->d_name);
		if(e->d_name[0]=='.' || snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)>=(int)sizeof(path) || stat(path,&st)){continue;}
		if(S_ISDIR(st.st_mode)){if(depth<DEPTH){scan(path,depth+1);}}
		else if(S_ISREG(st.st_mode) && kind && st.st_size){add_item(path,&st,kind);}
	}
	closedir(d);
}

static int newest(const void *a,const void *b){
	const struct item *x=*(struct item *const *)a,*y=*(struct item *const *)b;
	return x->when!=y->when ? (x->when<y->when ? 1 : -1) : strcmp(y->path,x->path);
}

static void drop_item(int i){item_free(items[i]);memmove(items+i,items+i+1,(size_t)(--nitems-i)*sizeof(*items));}

static void rescan(void){
	const char *home=getenv("HOME"),*dirs[]={"Pictures","Videos","Downloads"};
	for(int i=0;i<nitems;i++){items[i]->kept=false;}
	for(size_t i=0;i<sizeof(dirs)/sizeof(*dirs);i++){char dir[600];snprintf(dir,sizeof(dir),"%s/%s",home ? home : "",dirs[i]);scan(dir,0);}
	for(int i=nitems-1;i>=0;i--){if(!items[i]->kept){drop_item(i);}}
	if(nitems){qsort(items,(size_t)nitems,sizeof(*items),newest);}
	scanned=time(NULL);
}

static void size_text(char *s,size_t n,off_t size){
	if(size<1024*1024){snprintf(s,n,_("%lld KB"),(long long)(size+1023)/1024);}
	else{snprintf(s,n,_("%.1f MB"),size/1048576.);}
}
static void time_text(char *s,size_t n,double sec){int t=(int)(sec+.5);snprintf(s,n,"%d:%02d",t/60,t%60);}
static void day_text(char *s,size_t n,time_t t,bool year){
	struct tm tm;localtime_r(&t,&tm);
	if(year){snprintf(s,n,"%d %s %d",tm.tm_mday,ryui_month(tm.tm_mon),tm.tm_year+1900);}
	else{snprintf(s,n,"%s, %d %s",ryui_weekday(tm.tm_wday,false),tm.tm_mday,ryui_month(tm.tm_mon));}
}

/* the viewer: the current picture, the ones beside it ready for a swipe */
struct still{struct item *it;uint16_t *px;int w,h,fw,fh;bool failed;uint32_t serial;};
static struct still stills[STILLS];
static ryui_node *root,*viewer;
static struct item *cur;
static struct player *player;
static bool above;		/* the hardware's picture is on the screen */
static bool chrome=true,every;
static float chrome_k=1,covered;static uint32_t chrome_ms;
static unsigned char *pic;		/* the photo in more detail, for zooming: pw x ph */
static int pw,ph;static bool pic_tried;
static float zoom=1,zoom_to=1,mid_x=.5f,mid_y=.5f,to_x=.5f,to_y=.5f;	/* the point of the photo in the middle of the screen */
static uint16_t *shot;			/* the zoomed part of it as the screen shows it */
static int shot_w,shot_h;static uint32_t serials,moved_ms;static bool crisp;
static float area_w,area_h,drag,slide,from_x,from_y,last_x,last_y;static int sliding;
static uint32_t tapped,sought;static bool moved,scrub;static double scrub_at;

static int index_of(const struct item *it){for(int i=0;i<nitems;i++){if(items[i]==it){return i;}}return -1;}
static struct item *beside(int d){int i=index_of(cur)+d;return cur && i>=0 && i<nitems ? items[i] : NULL;}
/* without it the page looks at the player once a second */
static void look(void *data){(void)data;ryui_wake(1);}
static void wake(void){ryui_post(look,NULL);}

static struct still *still_of(const struct item *it){for(int i=0;it && i<STILLS;i++){if(stills[i].it==it){return &stills[i];}}return NULL;}
static void still_free(struct still *s){ryui_forget(s->px);free(s->px);*s=(struct still){0};}
static void still_drop(const struct item *it){struct still *s=still_of(it);if(s){still_free(s);}}

static void view_drop(void){
	if(player){int w,h;uint32_t n;ryui_forget(player_picture(player,&w,&h,&n));}
	player_close(player);player=NULL;above=false;ryui_awake(false);
	free(pic);pic=NULL;pic_tried=false;ryui_forget(shot);free(shot);shot=NULL;
	pw=ph=shot_w=shot_h=0;zoom=zoom_to=1;mid_x=mid_y=to_x=to_y=.5f;crisp=scrub=false;drag=slide=0;sliding=0;tapped=0;
}

static void view_show(struct item *it){
	view_drop();cur=it;
	if(!it){for(int i=0;i<STILLS;i++){still_free(&stills[i]);}return;}
	if(it->video){player=player_open(it->path,wake);if(player){player_all(player,every);}}
	ryui_refresh();
}

static void job_done(void *data){
	struct job *j=data;struct item *it=j->it;
	working=it->busy=false;
	if(it->gone){free(j->rgb);free(j->px);item_free(it);}
	else if(j->kind==J_THUMB){
		if(j->w!=thumb_pw || j->h!=thumb_ph){free(j->rgb);j->rgb=NULL;}
		else{it->tried=true;}
		it->thumb=j->rgb;it->used=ryui_ms();
		if(j->seconds>0){it->seconds=j->seconds;}
	}
	else if(j->kind==J_STILL){
		struct still *s=NULL;
		for(int i=0;i<STILLS && !s;i++){if(stills[i].it!=cur && (!stills[i].it || (stills[i].it!=beside(1) && stills[i].it!=beside(-1)))){s=&stills[i];}}
		if(!viewer || !s || (it!=cur && it!=beside(1) && it!=beside(-1))){free(j->px);}
		else{still_free(s);*s=(struct still){it,j->px,j->rw,j->rh,j->fw,j->fh,!j->px,++serials};}
	}
	else if(it==cur && viewer && j->rgb && !pic){pic=j->rgb;pw=j->rw;ph=j->rh;}
	else{free(j->rgb);}
	free(j->path);free(j);
	ryui_refresh();
}

static float bar_y(void){return area_h-covered-(covered>0 ? 12 : 16);}

/* the hardware's picture is above the page: with the controls out it stays between them */
static bool stage(float x,float y,float w,float h,float *r){
	struct player_state v;player_state(player,&v);
	if(!v.hardware || v.width<=0){return false;}
	/* the tools are gone before the rest has faded */
	static float small;float top=0,room=h;
	if(chrome){small=bar_y()-14-58;}
	if(chrome || chrome_k>0){top=58;room=small;}
	if(room<40){return false;}
	float dw=fminf(w,room*v.width/v.height),dh=dw*v.height/v.width;
	r[0]=x+(w-dw)/2;r[1]=y+top+(room-dh)/2;r[2]=dw;r[3]=dh;
	return true;
}
static bool place_video(void){
	float r[4];int px[4];
	bool on=!drag && !sliding && stage(0,0,area_w,area_h,r) && ryui_overlay(r[0],r[1],r[2],r[3],px);
	return player_show(player,on ? px : NULL);
}

static float fit_w(const struct still *s,float w,float h){return fminf(w,h*s->w/s->h);}

static void keep_inside(void){
	const struct still *s=still_of(cur);
	if(!s || !s->px){return;}
	float fw=fit_w(s,area_w,area_h)*zoom_to,fh=fw*s->h/s->w,mx=fw>area_w ? area_w/2/fw : .5f,my=fh>area_h ? area_h/2/fh : .5f;
	to_x=fminf(fmaxf(to_x,mx),1-mx);to_y=fminf(fmaxf(to_y,my),1-my);
}

static bool settled(void){return zoom==zoom_to && mid_x==to_x && mid_y==to_y;}

/* once nothing moves, the zoomed part is drawn again from the detailed picture */
static void sharpen(void){
	const struct still *s=still_of(cur);float k=caps().scale;
	if(!pic || !s || !s->px){return;}
	float fw=fit_w(s,area_w,area_h)*zoom,fh=fw*s->h/s->w;int w=(int)(fminf(area_w,fw)*k)&~1,h=(int)(fminf(area_h,fh)*k);
	if(w<2 || h<1){return;}
	if(w!=shot_w || h!=shot_h){
		ryui_forget(shot);free(shot);shot=malloc((size_t)w*h*2);shot_w=shot ? w : 0;shot_h=shot ? h : 0;
		if(!shot){return;}
	}
	resample(pic,pw,ph,mid_x,mid_y,fw*k/pw,shot,w,h);
	serials++;crisp=true;
}

static void paint_one(struct item *it,float x,float y,float w,float h){
	const struct still *s=still_of(it);float cx=x+w/2,cy=y+h/2;bool here=it==cur;
	struct player_state v={0};
	if(here && player){
		int vw,vh;uint32_t n;const uint16_t *px=player_picture(player,&vw,&vh,&n);player_state(player,&v);
		if(above){return;}
		float r[4];
		if(px && !drag && !sliding && stage(x,y,w,h,r)){ryui_paint_image(r[0],r[1],r[2],r[3],vw,vh,px,n);return;}
		if(px){float dw=fminf(w,h*v.width/v.height),dh=dw*v.height/v.width;ryui_paint_image(cx-dw/2,cy-dh/2,dw,dh,vw,vh,px,n);return;}
	}
	if(s && s->px){
		float dw=fit_w(s,w,h),dh=dw*s->h/s->w;
		if(here && zoom>1){
			if(crisp){float k=caps().scale;ryui_paint_image(cx-shot_w/k/2,cy-shot_h/k/2,shot_w/k,shot_h/k,shot_w,shot_h,shot,serials);return;}
			dw*=zoom;dh*=zoom;
			ryui_paint_image(dw>w ? cx-mid_x*dw : cx-dw/2,dh>h ? cy-mid_y*dh : cy-dh/2,dw,dh,s->w,s->h,s->px,s->serial);
			return;
		}
		ryui_paint_image(cx-dw/2,cy-dh/2,dw,dh,s->w,s->h,s->px,s->serial);
		return;
	}
	if((s && s->failed) || v.failed || (here && it->video && !player)){
		ryui_paint_icon(cx,cy-24,RYUI_I_ERROR,40,0xffffff,.5f);
		ryui_paint_wrapped(cx,cy+20,w-48,it->video ? _("This video cannot be played") : _("This picture cannot be opened"),RYUI_MEDIUM,1,0xffffff,.75f);
	}
	else{ryui_paint_spinner(cx,cy,22,1);}
}

static void paint_chrome(float x,float y,float w,float h,float a){
	uint32_t white=0xffffff;char t[96],s[64];struct tm tm;struct player_state v={0};
	ryui_paint_shade(x,y,w,84,.65f*a,0);
	localtime_r(&cur->when,&tm);day_text(s,sizeof(s),cur->when,true);
	ryui_paint_text(x+16,y+30,w-110,s,RYUI_MEDIUM,0,white,a);
	snprintf(t,sizeof(t),"%02d:%02d",tm.tm_hour,tm.tm_min);ryui_paint_text(x+16,y+50,0,t,RYUI_SMALL,0,white,.75f*a);
	snprintf(t,sizeof(t),"%d / %d",index_of(cur)+1,nitems);ryui_paint_text(x+w-16,y+30,0,t,RYUI_SMALL,2,white,.75f*a);
	ryui_paint_shade(x,y+h-covered-60,w,covered+60,0,.8f*a);
	if(player){player_state(player,&v);}
	if(!player || !v.ready){
		if(zoom_to>1){snprintf(t,sizeof(t),"%.1f\xc3\x97",zoom_to);ryui_paint_text(x+w-16,y+h-covered-12,0,t,RYUI_SMALL,2,white,.9f*a);}
		return;
	}
	double at=scrub ? scrub_at : v.at;float f=v.length>0 ? (float)fmin(at/v.length,1) : 0,by=y+bar_y(),bx=x+58,bw=w-116;
	time_text(t,sizeof(t),at);ryui_paint_text(x+16,by+5,0,t,RYUI_SMALL,0,white,a);
	time_text(t,sizeof(t),v.length);ryui_paint_text(x+w-16,by+5,0,t,RYUI_SMALL,2,white,a);
	ryui_paint_fill(bx,by-2,bw,4,2,white,.3f*a);ryui_paint_fill(bx,by-2,bw*f,4,2,white,a);
	float r=scrub ? 10 : 7;ryui_paint_fill(bx+bw*f-r,by-r,2*r,2*r,r,white,a);
	if(v.playing && v.shown){
		/* TRANSLATORS: how many of the video's pictures are shown each second */
		snprintf(t,sizeof(t),_("%d of %.0f fps"),v.shown,v.fps);ryui_paint_text(x+w-16,y+50,w/2,t,RYUI_SMALL,2,white,.75f*a);
	}
}

static void paint(float x,float y,float w,float h){
	area_w=w;area_h=h;
	if(!cur){return;}
	float off=drag+slide;struct item *next=off<0 ? beside(1) : off>0 ? beside(-1) : NULL;
	paint_one(cur,x+off,y,w,h);
	if(next){paint_one(next,x+off+(off<0 ? w+16 : -w-16),y,w,h);}
	if(chrome_k>0){paint_chrome(x,y,w,h,chrome_k);}
	struct player_state v={0};
	if(player){player_state(player,&v);}
	if(above){return;}
	if(player ? v.ready && (!v.playing || chrome_k>0) : cur->video && still_of(cur)){
		float a=v.playing ? chrome_k : 1;
		ryui_paint_fill(x+off+w/2-34,y+h/2-34,68,68,34,0,.5f*a);ryui_paint_icon(x+off+w/2,y+h/2,v.playing ? RYUI_I_PAUSE : RYUI_I_PLAY,40,0xffffff,a);
	}
}

static void show_chrome(bool on){chrome_ms=ryui_ms();if(on!=chrome){chrome=on;ryui_refresh();}}

static void set_zoom(float z){
	const struct still *s=still_of(cur);
	if(player || !s || !s->px){return;}
	zoom_to=fminf(fmaxf(z,1),ZOOM_MAX);crisp=false;ryui_feel(RYUI_FEEL_TICK);
	if(zoom_to==1){to_x=to_y=.5f;}
	keep_inside();ryui_refresh();
}
static void pan(float dx,float dy,bool now){
	const struct still *s=still_of(cur);
	if(!s || !s->px){return;}
	float fw=fit_w(s,area_w,area_h)*zoom_to,fh=fw*s->h/s->w;
	to_x+=dx/fw;to_y+=dy/fh;keep_inside();crisp=false;moved_ms=ryui_ms();
	if(now){mid_x=to_x;mid_y=to_y;}
}

static void slide_end(void){int d=sliding;sliding=0;slide=0;struct item *it=beside(d);if(d && it){view_show(it);}}
static void go(int d){
	if(sliding){slide_end();}
	if(!beside(d)){ryui_feel(RYUI_FEEL_REJECT);return;}
	ryui_feel(RYUI_FEEL_TICK);
	if(player){player_play(player,false);}
	if(!caps().animations){view_show(beside(d));return;}
	sliding=d;slide=drag;drag=0;
}

static void toggle_play(void){
	struct player_state s;
	if(!player){return;}
	player_state(player,&s);player_play(player,!s.playing);ryui_feel(RYUI_FEEL_CLICK);show_chrome(true);ryui_refresh();
}
static void skip(int d){struct player_state s;player_state(player,&s);player_seek(player,s.at+d*SKIP);ryui_feel(RYUI_FEEL_TICK);show_chrome(true);}

static void deleted(int button){
	if(button!=1 || !cur){return;}
	int i=index_of(cur);
	if(unlink(cur->path)){ryui_alert(_("Could not delete the file"),cur->path,NULL,0,NULL);return;}
	ryui_feel(RYUI_FEEL_CONFIRM);
	still_drop(cur);view_drop();cur=NULL;drop_item(i);
	if(nitems){view_show(items[i<nitems ? i : nitems-1]);}
	else{ryui_back();}
	ryui_refresh();
}
static void ask_delete(ryui_node *n,void *data){
	(void)n;(void)data;const char *b[]={_("Cancel"),_("Delete")};
	if(player){player_play(player,false);}
	ryui_alert(cur->video ? _("Delete this video?") : _("Delete this photo?"),name_of(cur->path),b,2,deleted);
}

static void detail(ryui_node *p,int icon,const char *title,const char *text){ryui_node *n=ryui_row(p,title,text);ryui_icon(n,icon);ryui_wrap(n);}
static void build_details(ryui_node *p,void *data){
	(void)data;char t[700],s[64];struct tm tm;const struct still *st=still_of(cur);
	if(!cur){return;}
	detail(p,RYUI_I_FILE,_("Name"),name_of(cur->path));
	localtime_r(&cur->when,&tm);day_text(s,sizeof(s),cur->when,true);snprintf(t,sizeof(t),"%s, %02d:%02d",s,tm.tm_hour,tm.tm_min);
	detail(p,RYUI_I_HISTORY,_("Taken"),t);
	size_text(s,sizeof(s),cur->size);
	if(player){
		struct player_state v;player_state(player,&v);char l[16];time_text(l,sizeof(l),v.length);
		snprintf(t,sizeof(t),"%d \xc3\x97 %d, %.0f fps, %s",v.width,v.height,v.fps,s);detail(p,RYUI_I_VIDEO,_("Size"),t);
		detail(p,RYUI_I_TIMER,_("Length"),l);
	}else{
		if(st && st->fw){snprintf(t,sizeof(t),"%d \xc3\x97 %d, %s",st->fw,st->fh,s);}else{snprintf(t,sizeof(t),"%s",s);}
		detail(p,RYUI_I_WALLPAPER,_("Size"),t);
	}
	snprintf(t,sizeof(t),"%.*s",(int)(name_of(cur->path)-cur->path-1),cur->path);detail(p,RYUI_I_FOLDER,_("Folder"),t);
}
static void open_details(ryui_node *n,void *data){
	(void)n;(void)data;
	if(player){player_play(player,false);}
	show_chrome(true);
	ryui_node *p=ryui_page(_("Details"),false);ryui_page_build(p,build_details,NULL);ryui_push(p);
}

static void tap_play(ryui_node *n,void *data){(void)n;(void)data;toggle_play();}
static void tap_zoom(ryui_node *n,void *data){(void)n;(void)data;set_zoom(zoom_to>=4 ? 1 : zoom_to*2);}
static void tap_all(ryui_node *n,void *data){(void)n;(void)data;every=!every;player_all(player,every);ryui_feel(every ? RYUI_FEEL_ON : RYUI_FEEL_OFF);ryui_refresh();}

static void scrub_to(float x){
	struct player_state s;player_state(player,&s);
	scrub_at=fminf(fmaxf((x-58)/(area_w-116),0),1)*s.length;
	if(ryui_ms()-sought>150){sought=ryui_ms();player_seek(player,scrub_at);}
}

static bool finger(int state,double fx,double fy){
	float x=(float)fx,y=(float)fy;
	if(state==RYUI_DOWN){
		if(sliding){slide_end();}
		from_x=last_x=x;from_y=last_y=y;moved=false;
		struct player_state s={0};
		if(player){player_state(player,&s);}
		if(chrome && s.ready && fabsf(y-bar_y())<20){scrub=true;scrub_to(x);show_chrome(true);}
		return true;
	}
	if(state==RYUI_MOVE){
		if(scrub){scrub_to(x);show_chrome(true);return true;}
		if(fabsf(x-from_x)>10 || fabsf(y-from_y)>10){moved=true;}
		if(moved && zoom_to>1){pan(last_x-x,last_y-y,true);}
		else if(moved){drag=x-from_x;if(!beside(drag<0 ? 1 : -1)){drag*=.3f;}}
		last_x=x;last_y=y;return true;
	}
	if(scrub){scrub=false;if(state!=RYUI_CANCEL){player_seek(player,scrub_at);}return true;}
	if(state==RYUI_CANCEL){drag=0;return true;}
	if(moved){
		if(zoom_to==1 && fabsf(drag)>50 && beside(drag<0 ? 1 : -1)){go(drag<0 ? 1 : -1);}
		drag=0;return true;
	}
	if(player && hypotf(x-area_w/2,y-area_h/2)<44){
		struct player_state s;player_state(player,&s);
		if(chrome || !s.playing){toggle_play();return true;}
	}
	if(!player && tapped && ryui_ms()-tapped<300){
		const struct still *s=still_of(cur);tapped=0;
		if(s && s->px && zoom_to==1){
			float fw=fit_w(s,area_w,area_h),fh=fw*s->h/s->w;
			/* what is under the finger comes to the middle */
			to_x=(x-(area_w-fw)/2)/fw;to_y=(y-(area_h-fh)/2)/fh;set_zoom(2.5f);
		}else{set_zoom(1);}
	}
	else if(player){show_chrome(!chrome);}
	else{tapped=ryui_ms() ? ryui_ms() : 1;ryui_wake(310);}
	return true;
}

static void build_viewer(ryui_node *p,void *data){
	(void)data;covered=0;
	ryui_canvas_touch(ryui_canvas(p,-1,paint),finger);
	if(!chrome || !cur){return;}
	ryui_node *t=ryui_tools(p),*b;struct player_state s={0};
	covered=ryui_tools_over(t);
	if(cur->video){
		if(player){player_state(player,&s);}
		b=ryui_tool(t,s.playing ? RYUI_I_PAUSE : RYUI_I_PLAY,s.playing ? _("Pause") : _("Play"),false);ryui_on(b,tap_play,NULL);if(!s.ready){ryui_dim(b);}
		/* TRANSLATORS: play every picture of a video, slower than it was, instead of leaving some out */
		if(!s.hardware){b=ryui_tool(t,RYUI_I_STOPWATCH,_("Slow, all frames"),every);ryui_on(b,tap_all,NULL);if(!player){ryui_dim(b);}}
	}else{b=ryui_tool(t,RYUI_I_ZOOM,_("Zoom"),zoom_to>1);ryui_on(b,tap_zoom,NULL);}
	b=ryui_tool(t,RYUI_I_INFO,_("Details"),false);ryui_on(b,open_details,NULL);
	b=ryui_tool(t,RYUI_I_DELETE,_("Delete"),false);ryui_on(b,ask_delete,NULL);
}

/* v moves to where it should be; close enough is there */
static bool ease(float *v,float to,float dt,float speed,float near){
	if(*v==to){return false;}
	*v+=(to-*v)*(1-expf(-dt*speed));
	if(!caps().animations || fabsf(*v-to)<near){*v=to;}
	return true;
}

static bool want_still(struct item *it){
	float k=caps().scale;
	return it && !still_of(it) && !it->busy && job_start(it,J_STILL,(int)(area_w*k),(int)(area_h*k));
}

static bool view_step(float dt){
	static struct player_state was;bool m=ease(&chrome_k,chrome,dt,12,.02f);
	if(!cur){return m;}
	if(sliding){
		float to=-sliding*(area_w+16);
		m=true;ease(&slide,to,dt,14,3);
		if(slide==to){slide_end();}
	}
	if(player){
		struct player_state s;player_state(player,&s);
		m|=memcmp(&s,&was,sizeof(s))!=0 || !(s.ready || s.failed);
		if(s.hardware!=was.hardware){ryui_refresh();}
		ryui_awake(s.playing);
		bool on=place_video();
		if(on!=above){above=on;m=true;}
		if(s.ready!=was.ready || s.playing!=was.playing){if(!s.playing){chrome=true;}chrome_ms=ryui_ms();ryui_refresh();}
		if(s.playing && chrome && !scrub){if(ryui_ms()-chrome_ms>3000){show_chrome(false);}}
		was=s;
	}else{
		if(tapped && ryui_ms()-tapped>=300){tapped=0;show_chrome(!chrome);}
		bool z=ease(&zoom,zoom_to,dt,14,.01f);z|=ease(&mid_x,to_x,dt,14,.0005f);z|=ease(&mid_y,to_y,dt,14,.0005f);m|=z;
		if(zoom_to>1 && settled() && !crisp && pic){
			if(ryui_ms()-moved_ms>120){sharpen();m=true;}else{ryui_wake(60);}
		}
	}
	if(!working && !sliding && area_w>0){
		float k=caps().scale;struct player_state s={0};
		if(player){player_state(player,&s);}
		if(zoom_to>1 && !pic && !pic_tried && !cur->video){pic_tried=job_start(cur,J_DETAIL,(int)(area_w*k*2.5f),(int)(area_h*k*2.5f));}
		else if(!s.playing && !want_still(cur) && !want_still(beside(1))){want_still(beside(-1));}
	}
	return m || !(still_of(cur) || player);
}

static void view_closed(ryui_node *p,void *data){(void)p;(void)data;view_show(NULL);viewer=NULL;ryui_refresh();}

static void open_item(ryui_node *n,void *data){
	(void)n;chrome=true;chrome_k=1;chrome_ms=ryui_ms();area_w=0;
	view_show(data);
	viewer=ryui_page(NULL,false);ryui_page_bare(viewer);
	ryui_page_build(viewer,build_viewer,NULL);ryui_page_step(viewer,view_step);ryui_page_closed(viewer,view_closed,NULL);
	ryui_push(viewer);
}

static bool pressed(int act){
	if(!viewer || ryui_top()!=viewer || !cur){return false;}
	bool in=!player && zoom_to>1;float s=area_w*.2f;
	switch(act){
	case RYUI_ACT_LEFT:if(in){pan(-s,0,false);}else{go(-1);}return true;
	case RYUI_ACT_RIGHT:if(in){pan(s,0,false);}else{go(1);}return true;
	case RYUI_ACT_UP:if(player){skip(1);}else if(in){pan(0,-s,false);}else{set_zoom(2);}return true;
	case RYUI_ACT_DOWN:if(player){skip(-1);}else if(in){pan(0,s,false);}return true;
	case RYUI_ACT_ACTIVATE:case RYUI_ACT_SPACE:if(player){toggle_play();}else{tap_zoom(NULL,NULL);}return true;
	case RYUI_ACT_ZOOM_IN:set_zoom(zoom_to*1.5f);return true;
	case RYUI_ACT_ZOOM_OUT:set_zoom(zoom_to/1.5f);return true;
	case RYUI_ACT_BACK:if(in){set_zoom(1);return true;}return false;
	case RYUI_ACT_ERASE:ask_delete(NULL,NULL);return true;
	case RYUI_ACT_MENU:if(chrome){return false;}show_chrome(true);return true;
	}
	return false;
}

/* the grid: everything, photos, videos */
static bool belongs(const struct item *it,int tab){return !tab || it->video==(tab==2);}

static void build_tab(ryui_node *v,int tab){
	ryui_node *g=NULL;int day=-1,year=-1,cols=caps().portrait ? 3 : 5,n=0;
	time_t t=time(NULL);struct tm now;localtime_r(&t,&now);
	for(int i=0;i<nitems && n<MOST;i++){
		struct item *it=items[i];struct tm tm;
		if(!belongs(it,tab)){continue;}
		localtime_r(&it->when,&tm);n++;
		if(!g || tm.tm_yday!=day || tm.tm_year!=year){
			char s[64];day=tm.tm_yday;year=tm.tm_year;day_text(s,sizeof(s),it->when,year!=now.tm_year);
			ryui_section(v,year==now.tm_year && day==now.tm_yday ? _("Today") : s);
			g=ryui_grid(v,cols);ryui_grid_full(g);
			int w,h;ryui_thumb_size(g,&w,&h);
			if(w!=thumb_pw || h!=thumb_ph){
				thumb_pw=w;thumb_ph=h;
				for(int k=0;k<nitems;k++){ryui_forget(items[k]->thumb);free(items[k]->thumb);items[k]->thumb=NULL;items[k]->tried=false;}
			}
		}
		ryui_node *k=it->node[tab>0]=ryui_thumb(g,it->thumb,thumb_pw,thumb_ph,it->tried && !it->thumb,false);
		if(it->video){char len[16]="";if(it->seconds>0){time_text(len,sizeof(len),it->seconds);}ryui_thumb_label(k,RYUI_I_PLAY,len);}
		ryui_on(k,open_item,it);
	}
	if(!n){ryui_empty(v,tab==2 ? RYUI_I_VIDEO : RYUI_I_WALLPAPER,tab==1 ? _("No photos yet") : tab==2 ? _("No videos yet") : _("No photos or videos yet"));}
}

static void build_root(ryui_node *p,void *data){
	(void)data;
	for(int i=0;i<nitems;i++){items[i]->node[0]=items[i]->node[1]=NULL;}
	build_tab(ryui_tab(p,RYUI_I_APPS,_("All")),0);
	build_tab(ryui_tab(p,RYUI_I_WALLPAPER,_("Photos")),1);
	build_tab(ryui_tab(p,RYUI_I_VIDEO,_("Videos")),2);
}

static bool root_step(float dt){
	(void)dt;int have=0,tab=ryui_tab_index(root);struct item *load=NULL,*old=NULL;
	for(int i=0;i<nitems;i++){
		struct item *it=items[i];ryui_node *n=belongs(it,tab) ? it->node[tab>0] : NULL;
		if(n && ryui_visible(n)){it->used=ryui_ms();if(!it->tried && !it->busy && !load){load=it;}}
		else if(it->thumb && (!old || (int32_t)(it->used-old->used)<0)){old=it;}
		have+=it->thumb!=NULL;
	}
	if(!load || working || thumb_pw<=0){return false;}
	if(have>=THUMBS && old){ryui_forget(old->thumb);free(old->thumb);old->thumb=NULL;old->tried=false;}
	job_start(load,J_THUMB,thumb_pw,thumb_ph);
	return false;
}

static bool step(float dt){
	(void)dt;static int was=RYUI_FRONT;int is=ryui_presence();
	if(is!=was){
		if(is!=RYUI_FRONT && player){player_play(player,false);player_show(player,NULL);above=false;player_release(player);}
		/* the camera may have been at work */
		if(is==RYUI_FRONT && !viewer && time(NULL)!=scanned){rescan();ryui_refresh();}
		was=is;
	}
	return false;
}

int main(void){
	if(ryui_api_version()<RYUI_API_VERSION){fprintf(stderr,"libryui is too old\n");return 1;}
	ryui_translations("yamashell",NULL);
	rescan();
	pthread_t t;
	if(pthread_create(&t,NULL,worker,NULL)){perror("yamashell-gallery");return 1;}
	root=ryui_page(_("Gallery"),true);
	ryui_page_build(root,build_root,NULL);ryui_page_step(root,root_step);
	ryui_on_step(step);ryui_on_action(pressed);
	return ryui_run(_("Gallery"),"yamashell-gallery",root);
}
