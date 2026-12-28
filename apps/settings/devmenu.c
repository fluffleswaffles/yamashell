// SPDX-License-Identifier: GPL-2.0-only
/* settings' developer menu */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "sensors.h"
#include "libryui.h"
#include "devmenu.h"

#define POLL_MS 60
#define STALE_MS 500
#define PROX_FULL 255
#define LUX_WHITE 1000.f
#define G 9.80665f
#define PAD 16
#define GAP 12
#define PANEL 82
#define TILT 220
#define LEFT 228
#define TEXT ryui_color(RYUI_NORMAL)
#define ACCENT ryui_color(RYUI_PRIMARY)

struct reading{bool ok[S_COUNT],over[S_COUNT];float v[S_COUNT][3];};
static struct reading got;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_t thread;
static volatile bool running;
static struct sensor *sensors[S_COUNT];
static volatile uint32_t drawn;
static float up[3]={0,0,1};
static int base=-1;

static void hold(bool on){
	for(int k=0;k<S_COUNT;k++){
		if(on && !sensors[k]){sensors[k]=sensor_open(k);}
		else if(!on){sensor_close(sensors[k]);sensors[k]=NULL;}
	}
}

static void *reader(void *arg){
	bool held=false;
	(void)arg;
	while(running){
		bool shown=ryui_ms()-drawn<STALE_MS;
		if(shown!=held){hold(shown);held=shown;}
		if(held){
			struct reading r={0};
			for(int k=0;k<S_COUNT;k++){errno=0;r.ok[k]=sensor_read(sensors[k],r.v[k]);r.over[k]=!r.ok[k] && errno==ERANGE;}
			pthread_mutex_lock(&lock);got=r;pthread_mutex_unlock(&lock);
		}
		nanosleep(&(struct timespec){0,POLL_MS*1000000L},NULL);
	}
	hold(false);
	return NULL;
}

void dev_open(void){
	if(running){return;}
	base=-1;got=(struct reading){0};
	up[0]=up[1]=0;up[2]=1;
	drawn=ryui_ms();running=true;
	if(pthread_create(&thread,NULL,reader,NULL)){running=false;}
}

void dev_close(void){
	if(running){running=false;pthread_join(thread,NULL);}
}

bool dev_step(float dt){
	if(!running){return false;}
	if(ryui_presence()!=RYUI_AWAY){drawn=ryui_ms();}
	struct reading r;
	pthread_mutex_lock(&lock);r=got;pthread_mutex_unlock(&lock);
	if(r.ok[S_ACCEL]){
		const float *a=r.v[S_ACCEL];
		float n=sqrtf(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]),k=1-expf(-dt*12);
		if(n>1){for(int i=0;i<3;i++){up[i]+=(a[i]/n-up[i])*k;}}
	}
	int raw=(int)r.v[S_PROX][0];
	if(r.ok[S_PROX] && (base<0 || raw<base)){base=raw;}
	return true;
}

static void missing(float x,float y,float w,float h){ryui_paint_text(x+w/2,y+h/2+12,w-16,_("Not found"),RYUI_MEDIUM,1,TEXT,.5f);}

static float dot3(const float *a,const float *b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}

static void draw_box(float cx,float cy,float size){
	static const float half[3]={.5f,1,.16f};
	static const float screen[4]={-.42f,.02f,.42f,.9f};
	float u[3],t[3]={0,-1,1},r[3],n=sqrtf(dot3(up,up));
	for(int i=0;i<3;i++){u[i]=up[i]/n;}
	float d=dot3(t,u);
	for(int i=0;i<3;i++){t[i]-=d*u[i];}
	n=sqrtf(dot3(t,t));
	if(n<.2f){t[0]=1;t[1]=t[2]=0;d=dot3(t,u);for(int i=0;i<3;i++){t[i]-=d*u[i];}n=sqrtf(dot3(t,t));}
	for(int i=0;i<3;i++){t[i]/=n;}
	r[0]=u[1]*t[2]-u[2]*t[1];r[1]=u[2]*t[0]-u[0]*t[2];r[2]=u[0]*t[1]-u[1]*t[0];
	const float ce=cosf(.35f),se=sinf(.35f);
	float corner[8][3];
	for(int i=0;i<8;i++){
		corner[i][0]=i&1 ? half[0] : -half[0];corner[i][1]=i&2 ? half[1] : -half[1];corner[i][2]=i&4 ? half[2] : -half[2];
	}
	static const int edges[12][2]={{0,1},{2,3},{0,2},{1,3},{4,5},{6,7},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7}};
	float lines[16][2][3];int nl=0;uint32_t accent=ACCENT;
	for(int e=0;e<12;e++){memcpy(lines[nl][0],corner[edges[e][0]],sizeof(float)*3);memcpy(lines[nl][1],corner[edges[e][1]],sizeof(float)*3);nl++;}
	float sx[4]={screen[0],screen[2],screen[2],screen[0]},sy[4]={screen[1],screen[1],screen[3],screen[3]};
	for(int e=0;e<4;e++){
		lines[nl][0][0]=sx[e];lines[nl][0][1]=sy[e];lines[nl][0][2]=half[2];
		lines[nl][1][0]=sx[(e+1)%4];lines[nl][1][1]=sy[(e+1)%4];lines[nl][1][2]=half[2];nl++;
	}
	for(int l=0;l<nl;l++){
		bool front=lines[l][0][2]>0 && lines[l][1][2]>0,glass=l>=12;
		int steps=glass ? 12 : 16;
		for(int s=0;s<=steps;s++){
			float p[3],f=(float)s/steps;
			for(int i=0;i<3;i++){p[i]=lines[l][0][i]+(lines[l][1][i]-lines[l][0][i])*f;}
			float a=dot3(p,r),b=dot3(p,u),c=dot3(p,t);
			float y=b*ce-c*se,depth=c*ce+b*se,k=4/(4-depth);
			float px=cx+a*size*k,py=cy-y*size*k,rad=(front ? 2.6f : 2.f)*k,alpha=fminf(fmaxf(.55f+depth*.45f,.25f),1);
			uint32_t col=glass ? accent : front ? 0xdddddd : 0x9a9a9a;
			ryui_paint_fill(px-rad,py-rad,2*rad,2*rad,rad,col,alpha);
		}
	}
}

/* the tilt box at the left and the three sensors beside it, or under it on a narrow screen */
static bool wide(float w){return w-2*PAD-GAP>=2*200;}
float dev_height(float w){return wide(w) ? 3*PANEL+2*GAP+PAD : TILT+3*(PANEL+GAP)+PAD;}

void dev_draw(float ox,float top,float w,float hh){
	struct reading r;char buf[64];
	pthread_mutex_lock(&lock);r=got;pthread_mutex_unlock(&lock);
	float x=ox+PAD,y=top,lw,h,rx,rw,ch,ry;
	if(wide(w)){lw=fminf(LEFT,(w-2*PAD-GAP)/2);h=hh-PAD;rx=x+lw+GAP;rw=w-2*PAD-lw-GAP;ch=(h-2*GAP)/3;ry=y;}
	else{lw=w-2*PAD;h=hh-PAD-3*(PANEL+GAP);rx=x;rw=lw;ch=PANEL;ry=y+h+GAP;}

	/* tilt: the box */
	ryui_paint_panel(x,y,lw,h,RYUI_I_ROTATION,_("Accelerometer"),NULL,0);
	if(running && r.ok[S_ACCEL]){
		const float *a=r.v[S_ACCEL];
		draw_box(x+lw/2,y+h/2+4,56);
		snprintf(buf,sizeof(buf),"%.1f  %.1f  %.1f m/s\xc2\xb2  \xc2\xb7  %.2f g",a[0],a[1],a[2],sqrtf(dot3(a,a))/G);
		ryui_paint_text(x+lw/2,y+h-14,lw-16,buf,RYUI_SMALL,1,TEXT,.6f);
	}
	else{missing(x,y,lw,h);}

	if(running && r.ok[S_PROX]){
		int raw=(int)r.v[S_PROX][0];bool near=r.v[S_PROX][1]>0;
		float bw=rw-28,bx=rx+14,by=ry+ch-12;
		snprintf(buf,sizeof(buf),"%d",raw);
		ryui_paint_panel(rx,ry,rw,ch,RYUI_I_PROXIMITY,_("Proximity"),buf,0);
		int s=raw-(base<0 ? 0 : base);
		if(s<4){snprintf(buf,sizeof(buf),"> 10 cm");}
		else{snprintf(buf,sizeof(buf),"\xe2\x89\x88 %.0f cm",fminf(10,sqrtf((PROX_FULL-(float)base)/s)));}
		ryui_paint_text(rx+rw-14,ry+46,0,buf,RYUI_MEDIUM,2,TEXT,.9f);
		ryui_paint_text(rx+rw-14,ry+64,0,near ? _("Near") : _("Far"),RYUI_SMALL,2,near ? ACCENT : TEXT,near ? 1 : .55f);
		ryui_paint_meter(bx,by,bw,raw/255.f,base>0 ? base/255.f : -1);
	}
	else{ryui_paint_panel(rx,ry,rw,ch,RYUI_I_PROXIMITY,_("Proximity"),NULL,0);missing(rx,ry,rw,ch);}

	float ly=ry+ch+GAP;
	if(running && r.ok[S_LIGHT]){
		int lx=(int)r.v[S_LIGHT][0];
		float g=fminf(fmaxf(log10f(lx+1.f)/log10f(LUX_WHITE+1),0),1);
		/* the panel is as bright as the light it measures */
		snprintf(buf,sizeof(buf),"%d lux",lx);
		ryui_paint_panel(rx,ly,rw,ch,RYUI_I_LIGHT,_("Light"),buf,(uint32_t)lroundf(fmaxf(g,.01f)*255)*0x010101);
	}
	else{ryui_paint_panel(rx,ly,rw,ch,RYUI_I_LIGHT,_("Light"),NULL,0);missing(rx,ly,rw,ch);}

	float my=ly+ch+GAP;
	ryui_paint_panel(rx,my,rw,ch,RYUI_I_COMPASS,_("Magnetometer"),NULL,0);
	if(running && r.ok[S_MAGN]){
		const float *m=r.v[S_MAGN];
		snprintf(buf,sizeof(buf),"%.0f  %.0f  %.0f",m[0],m[1],m[2]);
		ryui_paint_text(rx+14,my+54,rw-28,buf,RYUI_MEDIUM,0,TEXT,1);
		snprintf(buf,sizeof(buf),_("|B| %.0f \xc2\xb5T, not calibrated"),sqrtf(dot3(m,m)));
		ryui_paint_text(rx+14,my+74,rw-28,buf,RYUI_SMALL,0,TEXT,.6f);
	}
	else if(running && r.over[S_MAGN]){
		ryui_paint_text(rx+14,my+54,rw-28,_("Overloaded"),RYUI_MEDIUM,0,ryui_color(RYUI_DANGER),1);
		ryui_paint_text(rx+14,my+74,rw-28,_("Too strong a field, a magnet nearby?"),RYUI_SMALL,0,TEXT,.6f);
	}
	else{missing(rx,my,rw,ch);}
}
