// SPDX-License-Identifier: GPL-2.0-only
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>
#include "yamashell.h"
#include "level.h"
#include "config.h"

int sound_mode(void){
	char v[8];
	if(!config_get("silent",v,sizeof(v))){return SOUND_MODE_NORMAL;}
	int m=atoi(v);
	return m==SOUND_MODE_DND ? SOUND_MODE_DND : m ? SOUND_MODE_SILENT : SOUND_MODE_NORMAL;
}
bool sound_silent(void){return sound_mode()!=SOUND_MODE_NORMAL;}
bool sound_dnd(void){return sound_mode()==SOUND_MODE_DND;}

pid_t sound_play(int kind){
	static const int levels[]={LEVEL_RING,LEVEL_NOTIFY,LEVEL_ALARM};
	static const char *const names[]={"ring","notification","alarm"};
	if(kind!=SOUND_ALARM && sound_silent()){return 0;}
	if(level_get(levels[kind])==0){return 0;}
	const char *player=NULL;
	const char *players[]={"/usr/bin/modem-play","/usr/bin/pw-play","/usr/bin/paplay","/usr/bin/ogg123"};
	for(unsigned i=0;i<sizeof(players)/sizeof(*players);i++){if(!access(players[i],X_OK)){player=players[i];break;}}
	bool tone=!player && !access("/usr/bin/modem-tone",X_OK);
	if(!player && !tone){return 0;}
	pid_t pid=fork();
	if(!pid){
		/* the decoder keeps up with modem-pcm (-10) while a ringing modem is busy */
		setpriority(PRIO_PROCESS,0,-10);
		setsid();sigset_t mask;sigemptyset(&mask);sigprocmask(SIG_SETMASK,&mask,NULL);
		if(tone){execl("/usr/bin/modem-tone","modem-tone",kind==SOUND_NOTIFICATION ? "notification" : "ring",(char *)NULL);_exit(127);}
		const char *file=kind==SOUND_NOTIFICATION ? "/usr/share/yamashell/sounds/notif-ponderous.ogg" : "/usr/share/yamashell/sounds/ringtone-alarm-synth.ogg";
		if(player==players[0]){execl(player,player,names[kind],file,(char *)NULL);}
		else{execl(player,player,file,(char *)NULL);}
		_exit(127);
	}
	return pid>0 ? pid : 0;
}

void sound_stop(pid_t pid){if(pid>1){kill(-pid,SIGTERM);}}