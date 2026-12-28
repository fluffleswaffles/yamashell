// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include "font.h"
#include "config.h"

#define ASSETS "/usr/share/yamashell/"
#define SCAN_MAX 512
#define SCAN_DEPTH 4

static const struct{const char *env,*path,*conf;}defs[F_COUNT]={
	{"YAMASHELL_FONT",ASSETS "Ubuntu-Regular.ttf","font"},{"YAMASHELL_FONT_LIGHT",ASSETS "Ubuntu-Light.ttf","font_light"},{"YAMASHELL_ICONS",ASSETS "MaterialIcons-Regular.ttf",NULL},
};

static FT_Face open_face(FT_Library ft,const char *name){
	char path[FONT_PATH];FT_Face f=NULL;long index=0;
	snprintf(path,sizeof(path),"%s",name);
	char *hash=strrchr(path,'#'),*end;
	if(hash && hash[1]){index=strtol(hash+1,&end,10);if(!*end){*hash=0;}else{index=0;}}
	return FT_New_Face(ft,path,index,&f) ? NULL : f;
}

/* capital height over the em */
static float capitals(FT_Face f){
	if(!f->units_per_EM || !FT_Get_Char_Index(f,'H') || FT_Load_Char(f,'H',FT_LOAD_NO_SCALE)){return 0;}
	return (float)f->glyph->metrics.height/f->units_per_EM;
}

/* what the ui needs from a text face */
static bool usable(FT_Face f){
	return FT_IS_SCALABLE(f) && FT_Get_Char_Index(f,'a') && FT_Get_Char_Index(f,'H') && FT_Get_Char_Index(f,'0') && capitals(f)>0;
}

bool fonts_load(struct fonts *f){
	bool changed=false;
	if(!f->ft && FT_Init_FreeType(&f->ft)){f->ft=NULL;return false;}
	for(int i=0;i<F_COUNT;i++){
		if(!f->spare[i]){
			const char *path=getenv(defs[i].env) ? getenv(defs[i].env) : defs[i].path;
			if(!(f->spare[i]=open_face(f->ft,path))){fprintf(stderr,"yamashell: no font %s\n",path);}
			f->fit[i]=1;
		}
		char conf[FONT_PATH]="";
		if(defs[i].conf && !config_get(defs[i].conf,conf,sizeof(conf))){conf[0]=0;}
		if(!strcmp(conf,f->conf[i])){continue;}
		memcpy(f->conf[i],conf,sizeof(conf));changed=true;
		if(f->face[i]){FT_Done_Face(f->face[i]);}
		f->face[i]=conf[0] ? open_face(f->ft,conf) : NULL;f->fit[i]=1;
		if(f->face[i] && !usable(f->face[i])){FT_Done_Face(f->face[i]);f->face[i]=NULL;}
		if(conf[0] && !f->face[i]){fprintf(stderr,"yamashell: font %s not usable, the default instead\n",conf);}
		float want=f->face[i] && f->spare[i] ? capitals(f->spare[i]) : 0;
		if(want>0){f->fit[i]=fminf(fmaxf(want/capitals(f->face[i]),.6f),1.6f);}
	}
	return changed;
}

enum{X_CURRENCY,X_EMOJI};
static FT_Face extra(struct fonts *f,int i){
	static const char *const files[][2]={{"YAMASHELL_FONT_CURRENCY",ASSETS "NotoSans-currency.ttf"},{"YAMASHELL_EMOJI",ASSETS "NotoColorEmoji-small.ttf"}};
	if(!f->tried[i] && f->ft){
		const char *path=getenv(files[i][0]) ? getenv(files[i][0]) : files[i][1];
		f->tried[i]=true;f->extra[i]=open_face(f->ft,path);
		if(i==X_EMOJI && f->extra[i] && (!f->extra[i]->num_fixed_sizes || FT_Select_Size(f->extra[i],0))){FT_Done_Face(f->extra[i]);f->extra[i]=NULL;}
		if(!f->extra[i]){fprintf(stderr,"yamashell: no font %s\n",path);}
	}
	return f->extra[i];
}

static bool has(FT_Face f,uint32_t cp){return f && FT_Get_Char_Index(f,cp);}

bool fonts_is_emoji(struct fonts *f,int face,uint32_t cp){
	return cp>0x2000 && face!=F_ICON && !has(f->face[face],cp) && !has(f->spare[face],cp) && has(extra(f,X_EMOJI),cp);
}

bool fonts_emoji(struct fonts *f,uint32_t cp,int px,struct emoji *e){
	FT_Face t=extra(f,X_EMOJI);
	if(px<1 || !has(t,cp) || FT_Load_Char(t,cp,FT_LOAD_COLOR|FT_LOAD_RENDER) || t->glyph->bitmap.pixel_mode!=FT_PIXEL_MODE_BGRA){return false;}
	const FT_Bitmap *b=&t->glyph->bitmap;
	int sw=(int)b->width,sh=(int)b->rows;
	float k=(float)px/t->size->metrics.y_ppem;
	*e=(struct emoji){(int)lroundf(sw*k),(int)lroundf(sh*k),(int)lroundf(t->glyph->bitmap_left*k),(int)lroundf(t->glyph->bitmap_top*k),t->glyph->advance.x/64.f*k,NULL};
	if(e->w<1 || e->h<1 || !(e->rgba=malloc((size_t)e->w*e->h*4))){return false;}
	for(int y=0;y<e->h;y++){for(int x=0;x<e->w;x++){
		int x0=x*sw/e->w,x1=(x+1)*sw/e->w,y0=y*sh/e->h,y1=(y+1)*sh/e->h;unsigned sum[4]={0},n=0;
		if(x1<=x0){x1=x0+1;}
		if(y1<=y0){y1=y0+1;}
		for(int j=y0;j<y1;j++){for(int i=x0;i<x1;i++){const unsigned char *p=b->buffer+j*b->pitch+i*4;for(int c=0;c<4;c++){sum[c]+=p[c];}n++;}}
		unsigned char *d=e->rgba+((size_t)y*e->w+x)*4;
		d[0]=sum[2]/n;d[1]=sum[1]/n;d[2]=sum[0]/n;d[3]=sum[3]/n;
	}}
	return true;
}

FT_GlyphSlot fonts_glyph(struct fonts *f,int face,uint32_t cp,int px){
	FT_Face t=f->face[face];
	if(t && FT_Get_Char_Index(t,cp) && !FT_Set_Char_Size(t,0,(FT_F26Dot6)lroundf(px*f->fit[face]*64),72,72) &&
		!FT_Load_Char(t,cp,FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT) && t->glyph->bitmap.pixel_mode==FT_PIXEL_MODE_GRAY){return t->glyph;}
	t=f->spare[face] ? f->spare[face] : f->spare[F_TEXT];
	if(face!=F_ICON && cp>' ' && !has(t,cp) && has(extra(f,X_CURRENCY),cp)){t=f->extra[X_CURRENCY];}
	if(!t || FT_Set_Pixel_Sizes(t,0,(FT_UInt)px) || FT_Load_Char(t,cp,FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT)){return NULL;}
	return t->glyph;
}

void fonts_free(struct fonts *f){
	for(int i=0;i<F_COUNT;i++){if(f->face[i]){FT_Done_Face(f->face[i]);}if(f->spare[i]){FT_Done_Face(f->spare[i]);}}
	for(int i=0;i<2;i++){if(f->extra[i]){FT_Done_Face(f->extra[i]);}}
	if(f->ft){FT_Done_FreeType(f->ft);}
	memset(f,0,sizeof(*f));
}

/* scan */
static void find(const char *dir,char **files,int *n,int depth){
	DIR *d=opendir(dir);struct dirent *e;
	if(!d){return;}
	while(*n<SCAN_MAX && (e=readdir(d))){
		char path[FONT_PATH];struct stat st;const char *x=strrchr(e->d_name,'.');
		if(e->d_name[0]=='.' || snprintf(path,sizeof(path),"%s/%s",dir,e->d_name)>=(int)sizeof(path)-8 || strpbrk(path,"\t\n") || stat(path,&st)){continue;}
		if(S_ISDIR(st.st_mode)){if(depth<SCAN_DEPTH){find(path,files,n,depth+1);}}
		else if(S_ISREG(st.st_mode) && x && (!strcasecmp(x,".ttf") || !strcasecmp(x,".otf") || !strcasecmp(x,".ttc"))){
			if((files[*n]=strdup(path))){(*n)++;}
		}
	}
	closedir(d);
}

static void clean(char *out,size_t n,const char *s){
	snprintf(out,n,"%s",s ? s : "");
	for(char *p=out;*p;p++){if((unsigned char)*p<' '){*p=' ';}}
}

/* in a child */
static void probe(int fd,char **files,int from,int n){
	FT_Library ft;FILE *out=fdopen(fd,"w");
	if(!out || FT_Init_FreeType(&ft)){_exit(1);}
	alarm(20);
	for(int i=from;i<n;i++){
		fprintf(out,"@%d\n",i);fflush(out);
		long faces=1;
		for(long k=0;k<faces && k<32;k++){
			FT_Face f;char family[96],style[64];
			if(FT_New_Face(ft,files[i],k,&f)){break;}
			faces=f->num_faces;
			if(usable(f) && !FT_Set_Pixel_Sizes(f,0,24) && !FT_Load_Char(f,'a',FT_LOAD_RENDER|FT_LOAD_TARGET_LIGHT)){
				clean(family,sizeof(family),f->family_name);clean(style,sizeof(style),f->style_name);
				fprintf(out,"%s",files[i]);
				if(k){fprintf(out,"#%ld",k);}
				fprintf(out,"\t%s\t%s\n",family[0] ? family : strrchr(files[i],'/')+1,style);
			}
			FT_Done_Face(f);
		}
	}
	fprintf(out,"@%d\n",n);fflush(out);
	_exit(0);
}

static int by_name(const void *x,const void *y){
	const struct font_entry *a=x,*b=y;int c=strcasecmp(a->family,b->family);
	if(c){return c;}
	bool ra=!strcasecmp(a->style,"Regular"),rb=!strcasecmp(b->style,"Regular");
	return ra!=rb ? rb-ra : strcasecmp(a->style,b->style);
}

int fonts_scan(struct font_entry **out){
	const char *data=getenv("XDG_DATA_HOME"),*home=getenv("HOME");
	char user[2][FONT_PATH]={"",""},*files[SCAN_MAX];int nf=0,n=0,cap=0;
	struct font_entry *list=NULL;
	if(data && *data){snprintf(user[0],sizeof(user[0]),"%s/fonts",data);}
	else if(home){snprintf(user[0],sizeof(user[0]),"%s/.local/share/fonts",home);snprintf(user[1],sizeof(user[1]),"%s/.local/share/font",home);}
	const char *dirs[]={ASSETS "fonts","/usr/share/fonts",user[0],user[1]};
	for(size_t i=0;i<sizeof(dirs)/sizeof(*dirs);i++){if(dirs[i][0]){find(dirs[i],files,&nf,0);}}
	for(int from=0;from<nf;){
		int p[2],at=from;pid_t pid;
		if(pipe2(p,O_CLOEXEC)){break;}
		fflush(NULL);
		if(!(pid=fork())){close(p[0]);signal(SIGSEGV,SIG_DFL);signal(SIGBUS,SIG_DFL);signal(SIGABRT,SIG_DFL);probe(p[1],files,from,nf);}
		close(p[1]);
		FILE *in=pid>0 ? fdopen(p[0],"r") : NULL;char line[1024];
		while(in && fgets(line,sizeof(line),in)){
			line[strcspn(line,"\n")]=0;
			if(line[0]=='@'){at=atoi(line+1);continue;}
			char *family=strchr(line,'\t'),*style=family ? strchr(family+1,'\t') : NULL;
			if(!style){continue;}
			*family++=0;*style++=0;
			if(n==cap){
				struct font_entry *grown=realloc(list,sizeof(*list)*(size_t)(cap ? cap*2 : 16));
				if(!grown){break;}
				list=grown;cap=cap ? cap*2 : 16;
			}
			struct font_entry e={strdup(line),strdup(family),strdup(style)};
			if(!e.path || !e.family || !e.style){free(e.path);free(e.family);free(e.style);break;}
			list[n++]=e;
		}
		if(in){fclose(in);}else{close(p[0]);}
		if(pid<=0){break;}
		waitpid(pid,NULL,0);
		if(at<nf){fprintf(stderr,"yamashell: broken font %s\n",files[at]);}
		from=at+1; /* after the last file, or past the one that crashed */
	}
	for(int i=0;i<nf;i++){free(files[i]);}
	if(n){qsort(list,(size_t)n,sizeof(*list),by_name);}
	*out=list;return n;
}

void fonts_scan_free(struct font_entry *list,int n){
	for(int i=0;i<n;i++){free(list[i].path);free(list[i].family);free(list[i].style);}
	free(list);
}
