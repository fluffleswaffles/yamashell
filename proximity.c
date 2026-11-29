// SPDX-License-Identifier: GPL-2.0-only
/* the proximity sensor in a call */
#include <stdio.h>
#include "yamashell.h"
#include "apps/common/sensors.h"

#define PROX_POLL_MS 150
#define PROX_FAR_MS 400

static struct{struct sensor *sensor;struct wl_event_source *timer;bool on,near;uint32_t far_since;}prox;

static void report(struct server *s,bool near){
	if(near==prox.near){return;}
	prox.near=near;
	power_proximity(s,near);
}

static int tick(void *data){
	struct server *s=data;float v[3];
	if(!prox.sensor){return 0;}
	if(sensor_read(prox.sensor,v)){
		uint32_t now=milliseconds();
		if(v[1]>0){prox.far_since=0;report(s,true);}
		else if(prox.near && !prox.far_since){prox.far_since=now;}
		else if(prox.near && now-prox.far_since>=PROX_FAR_MS){prox.far_since=0;report(s,false);}
	}
	wl_event_source_timer_update(prox.timer,PROX_POLL_MS);
	return 0;
}

void proximity_enable(struct server *s,bool on){
	if(on==prox.on){return;}
	prox.on=on;
	if(on){
		if(!(prox.sensor=sensor_open(S_PROX))){return;}
		if(!prox.timer){prox.timer=wl_event_loop_add_timer(s->loop,tick,s);}
		prox.far_since=0;
		if(prox.timer){wl_event_source_timer_update(prox.timer,PROX_POLL_MS);}
		fprintf(stderr,"yamashell: proximity on for the call\n");
		return;
	}
	if(prox.timer){wl_event_source_timer_update(prox.timer,0);}
	sensor_close(prox.sensor);prox.sensor=NULL;
	prox.far_since=0;
	report(s,false);
}
