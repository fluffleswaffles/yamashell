// SPDX-License-Identifier: GPL-2.0-only
#include <string.h>
#include <linux/input.h>
#include "field.h"
#include "widgets.h"

void field_end(struct field *f){f->cursor=strlen(f->value);}
void field_init(struct field *f,char *value,unsigned capacity,bool numeric){*f=(struct field){value,capacity,0,numeric};field_end(f);}

static bool variation(const char *s){return !strncmp(s,"\xef\xb8\x8f",3);}
static unsigned back(const char *s,unsigned p){if(p){do{p--;}while(p && ((unsigned char)s[p]&0xc0)==0x80);}return p;}
static unsigned previous(struct field *f){unsigned p=back(f->value,f->cursor);return p && variation(f->value+p) ? back(f->value,p) : p;}
static unsigned next(struct field *f){unsigned p=f->cursor;if(f->value[p]){do{p++;}while(((unsigned char)f->value[p]&0xc0)==0x80);if(variation(f->value+p)){p+=3;}}return p;}

bool field_key(struct field *f,uint32_t key){
	unsigned length=strlen(f->value),p=f->cursor;
	if(key==KEY_LEFT){f->cursor=previous(f);}
	else if(key==KEY_RIGHT){f->cursor=next(f);}
	else if(key==KEY_HOME){f->cursor=0;}
	else if(key==KEY_END){f->cursor=length;}
	else if(key==KEY_BACKSPACE){unsigned start=previous(f);memmove(f->value+start,f->value+p,length-p+1);f->cursor=start;}
	else if(key==KEY_DELETE){memmove(f->value+p,f->value+next(f),length-next(f)+1);}
	else{return false;}
	return true;
}

bool field_text(struct field *f,const char *value){
	unsigned n=strlen(value),length=strlen(f->value);
	if(!n || length+n>=f->capacity){return false;}
	for(unsigned i=0;i<n;i++){
		if(f->numeric){if((value[i]<'0' || value[i]>'9') && value[i]!='*' && value[i]!='#' && !(value[i]=='+' && f->cursor==0 && i==0 && f->value[0]!='+')){return false;}}
		else if((unsigned char)value[i]<32 && value[i]!='\n'){return false;}
	}
	if(f->numeric && f->cursor==0 && f->value[0]=='+' && value[0]!='+'){return false;}
	memmove(f->value+f->cursor+n,f->value+f->cursor,length-f->cursor+1);memcpy(f->value+f->cursor,value,n);f->cursor+=n;return true;
}

static unsigned glyph_at(const char *s,unsigned p,char glyph[5]){
	unsigned end=p+1;while(((unsigned char)s[end]&0xc0)==0x80){end++;}
	memset(glyph,0,5);if(end-p<=4){memcpy(glyph,s+p,end-p);}
	return end;
}

static float word_width(const char *s,unsigned p,int size){
	float w=0;char glyph[5];
	while(s[p] && s[p]!=' ' && s[p]!='\n'){unsigned end=glyph_at(s,p,glyph);w+=ry_text(F_TEXT,0,0,glyph,size,C_WHITE,0,0);p=end;}
	return w;
}

/* the text set in lines of width, wrapped between words (a word wider than a line between its letters, a space hangs
 * past the end); up to stop, drawn at x,y when a>0, where it stopped in *out_x,*out_y */
static void flow(struct field *f,float width,int size,unsigned stop,float x0,float y0,float a,float *out_x,float *out_y){
	float x=0,y=0;char glyph[5];
	for(unsigned p=0;p<stop && f->value[p];){
		unsigned end=glyph_at(f->value,p,glyph);
		float w=ry_text(F_TEXT,0,0,glyph,size,C_WHITE,0,0);
		bool starts=glyph[0]!=' ' && glyph[0]!='\n' && (!p || f->value[p-1]==' ' || f->value[p-1]=='\n');
		if(glyph[0]=='\n' || (x>0 && glyph[0]!=' ' && x+(starts ? fminf(word_width(f->value,p,size),width) : w)>width)){x=0;y+=size+5;}
		if(glyph[0]!='\n'){if(a>0){ry_text(F_TEXT,x0+x,y0+y,glyph,size,C_WHITE,a,0);}x+=w;}
		p=end;
	}
	*out_x=x;*out_y=y;
}

void field_draw(struct field *f,float x,float y,float w,float h,int size,const char *placeholder,bool focused,bool multiline){
	ry_field(x,y,w,h,focused,false,1);
	float lw=multiline ? w-24 : 1e6f,cx,cy,ex,ey;flow(f,lw,size,f->cursor,0,0,0,&cx,&cy);
	float sx=multiline ? 0 : fmaxf(0,cx-(w-28)),sy=multiline ? fmaxf(0,cy-(h-size-20)) : 0;
	float b[4];ry_clip_save(b);ry_clip_in(x+10,y+6,x+w-10,y+h-6);
	if(!*f->value){char cut[256];ry_text(F_TEXT,x+12,y+size+8,ry_fit(&(struct ry_style){F_TEXT,size,1},placeholder,w-24,cut,sizeof(cut)),size,C_WHITE,.4f,0);}
	flow(f,lw,size,~0u,x+12-sx,y+size+8-sy,1,&ex,&ey);
	if(focused && app_caret()){ry_caret(x+12+cx-sx,y+8+cy-sy,size+3,1);}
	ry_clip_restore(b);
}