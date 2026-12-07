// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "alarms.h"
#include "config.h"

static bool alarms_path(char *path,size_t n){
	if(!config_dir(path,n)){return false;}
	strncat(path,"/alarms.conf",n-strlen(path)-1);
	return true;
}

static void label(char *out,size_t n,const char *s){
	while(*s==' '){s++;}
	snprintf(out,n,"%s",s);
	out[strcspn(out,"\r\n")]=0;
}

bool alarms_load(struct alarms *a){
	char path[600],line[160];
	memset(a,0,sizeof(*a));
	if(!alarms_path(path,sizeof(path))){return false;}
	FILE *f=fopen(path,"r");
	if(!f){return true;}
	while(fgets(line,sizeof(line),f)){
		int h,m,days,on,at=0;long long t;
		if(sscanf(line,"alarm %d:%d %d %d %n",&h,&m,&days,&on,&at)==4 && at && a->count<ALARM_LIMIT && h>=0 && h<24 && m>=0 && m<60){
			struct alarm *x=&a->list[a->count++];
			*x=(struct alarm){h,m,days&127,on!=0,""};
			label(x->label,sizeof(x->label),line+at);
		}
		else if(sscanf(line,"timer %lld %ld",&t,&a->total)>=1){a->timer=(time_t)t;}
		else if(sscanf(line,"paused %ld %ld",&a->paused,&a->total)>=1){a->timer=0;}
		else if(sscanf(line,"snooze %lld %n",&t,&at)==1 && at){a->snooze=(time_t)t;label(a->snooze_label,sizeof(a->snooze_label),line+at);}
	}
	fclose(f);
	return true;
}

bool alarms_save(const struct alarms *a){
	char path[600],tmp[640];
	if(!alarms_path(path,sizeof(path))){return false;}
	snprintf(tmp,sizeof(tmp),"%s.%u",path,(unsigned)getpid());
	int fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0){return false;}
	FILE *f=fdopen(fd,"w");if(!f){close(fd);unlink(tmp);return false;}
	for(int i=0;i<a->count;i++){
		const struct alarm *x=&a->list[i];
		fprintf(f,"alarm %02d:%02d %d %d %s\n",x->hour,x->minute,x->days,x->on,x->label);
	}
	if(a->timer){fprintf(f,"timer %lld %ld\n",(long long)a->timer,a->total);}
	else if(a->paused){fprintf(f,"paused %ld %ld\n",a->paused,a->total);}
	if(a->snooze){fprintf(f,"snooze %lld %s\n",(long long)a->snooze,a->snooze_label);}
	bool ok=!ferror(f);if(fflush(f) || fsync(fd)){ok=false;}if(fclose(f)){ok=false;}
	if(ok){ok=!rename(tmp,path);}if(!ok){unlink(tmp);}return ok;
}

time_t alarm_next(const struct alarm *alarm,time_t after){
	struct tm base;localtime_r(&after,&base);
	for(int d=0;d<=7;d++){
		struct tm tm=base;
		tm.tm_mday+=d;tm.tm_hour=alarm->hour;tm.tm_min=alarm->minute;tm.tm_sec=0;tm.tm_isdst=-1;
		time_t t=mktime(&tm);
		if(t<=after){continue;}
		if(!alarm->days || alarm->days&1<<(tm.tm_wday+6)%7){return t;}
	}
	return 0;
}

void alarm_days(int days,char *out,size_t n){
	static const char *const names[]={"Mon","Tue","Wed","Thu","Fri","Sat","Sun"};
	if(!days){snprintf(out,n,"Once");return;}
	if(days==127){snprintf(out,n,"Every day");return;}
	if(days==31){snprintf(out,n,"Mon–Fri");return;}
	if(days==96){snprintf(out,n,"Weekends");return;}
	*out=0;
	for(int i=0;i<7;i++){
		if(!(days&1<<i)){continue;}
		size_t len=strlen(out);
		snprintf(out+len,n-len,"%s%s",len ? ", " : "",names[i]);
	}
}

time_t alarms_next(const struct alarms *a,time_t after){
	time_t best=a->snooze>after ? a->snooze : 0;
	for(int i=0;i<a->count;i++){
		if(!a->list[i].on){continue;}
		time_t t=alarm_next(&a->list[i],after);
		if(t && (!best || t<best)){best=t;}
	}
	return best;
}
