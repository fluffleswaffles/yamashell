#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# translations without the gettext tools: po.py pot   extracts _(), N_() and P_() from the sources, and Name= from the .desktop files
#                                                      with X-GNOME-Gettext-Domain=yamashell, into yamashell.pot
#                                          po.py update LANG.po adds new text to a translation, keeps the old as #~
#                                          po.py mo DIR [PODIR] compiles every LANG.po (here) into DIR/LANG/LC_MESSAGES/yamashell.mo
#                                          po.py pseudo DIR makes language qps from yamashell.pot: [Åççéñtéd~~] text, to find what isn't translated
# a translation whose printf arguments differ from the English is left out (it would crash), with a warning
import os,re,struct,sys

HERE=os.path.dirname(os.path.abspath(__file__))
TOP=os.path.dirname(HERE)
DOMAIN='yamashell'
SKIP={'third_party','tests','po','docs'}
KEYS={'_':1,'N_':1,'P_':2}
ESC={'n':'\n','t':'\t','r':'\r','a':'\a','b':'\b','f':'\f','v':'\v','\\':'\\','"':'"',"'":"'",'?':'?'}

def c_string(src,i):
	"""the literal at src[i]=='"', as bytes, and where it ends"""
	out=bytearray();i+=1
	while src[i]!='"':
		c=src[i]
		if c=='\\':
			n=src[i+1]
			if n=='x':
				m=re.match(r'[0-9a-fA-F]+',src[i+2:]);out.append(int(m.group(),16)&255);i+=2+len(m.group());continue
			if n in '01234567':
				m=re.match(r'[0-7]{1,3}',src[i+1:]);out.append(int(m.group(),8));i+=1+len(m.group());continue
			out+=ESC.get(n,n).encode();i+=2;continue
		out+=c.encode();i+=1
	return bytes(out),i+1

def tokens(src):
	"""(kind,value,line,pos): strings (adjacent ones joined), identifiers, punctuation, translator comments"""
	i=0;line=1;n=len(src)
	while i<n:
		c=src[i]
		if c=='\n':line+=1;i+=1
		elif c.isspace():i+=1
		elif src.startswith('/*',i):
			e=src.find('*/',i+2);e=n if e<0 else e+2;text=src[i+2:e-2]
			if 'TRANSLATORS:' in text:yield 'note',' '.join(text.split('TRANSLATORS:',1)[1].split()),line,i
			line+=src.count('\n',i,e);i=e
		elif src.startswith('//',i):
			e=src.find('\n',i);e=n if e<0 else e;text=src[i+2:e]
			if 'TRANSLATORS:' in text:yield 'note',text.split('TRANSLATORS:',1)[1].strip(),line,i
			i=e
		elif c=='#' and (i==0 or src[i-1]=='\n'):
			while i<n and src[i]!='\n':i+=2 if src[i]=='\\' else 1
		elif c=='"':
			start=line;val=b''
			while True:
				s,i=c_string(src,i);val+=s
				j=i
				while j<n and src[j].isspace():j+=1
				if j<n and src[j]=='"':line+=src.count('\n',i,j);i=j;continue
				break
			yield 'str',val,start,i
		elif c=="'":
			e=i+1
			while src[e]!="'":e+=2 if src[e]=='\\' else 1
			i=e+1
		elif c.isalpha() or c=='_':
			m=re.match(r'\w+',src[i:]);yield 'id',m.group(),line,i;i+=len(m.group())
		else:yield 'p',c,line,i;i+=1

def extract(path,rel,found,order):
	src=open(path,encoding='utf-8').read()
	toks=list(tokens(src));note=None
	for k,(kind,val,line,_) in enumerate(toks):
		if kind=='note':note=val;continue
		if kind=='p' and val==';':note=None;continue
		if kind!='id' or val not in KEYS or k+2>=len(toks) or toks[k+1][1]!='(':continue
		args=[];j=k+2
		while len(args)<KEYS[val] and j<len(toks) and toks[j][0]=='str':
			args.append(toks[j][1].decode('utf-8'));j+=1
			if j<len(toks) and toks[j][1]==',':j+=1
		if len(args)<KEYS[val]:continue
		add(found,order,tuple(args),'%s:%d'%(rel,line),note)

def add(found,order,key,ref,note):
	if key not in found:found[key]={'refs':[],'notes':[]};order.append(key)
	found[key]['refs'].append(ref)
	if note and note not in found[key]['notes']:found[key]['notes'].append(note)

DESKTOP_NOTE="an app's name, under its icon in the dock and in the app list: about 8 characters fit"
def desktop(found,order):
	"""Name= of the .desktop files the shell translates through this catalog"""
	d=os.path.join(TOP,'assets','applications')
	for f in sorted(os.listdir(d)) if os.path.isdir(d) else []:
		if not f.endswith('.desktop'):continue
		lines=open(os.path.join(d,f),encoding='utf-8').read().split('\n')
		if 'X-GNOME-Gettext-Domain='+DOMAIN not in lines:continue
		for k,l in enumerate(lines,1):
			if l.startswith('Name='):add(found,order,(l[5:],),'assets/applications/%s:%d'%(f,k),DESKTOP_NOTE)

def po_quote(s):
	s=s.replace('\\','\\\\').replace('"','\\"').replace('\t','\\t').replace('\r','\\r')
	parts=s.split('\n')
	lines=[p+'\\n' for p in parts[:-1]]+([parts[-1]] if parts[-1] else [])
	if len(lines)<=1:return '"%s"'%(lines[0] if lines else '')
	return '""\n'+'\n'.join('"%s"'%l for l in lines)

FMT=re.compile(r'%(?:(\d+)\$)?[-+ #0\']*(?:\d+|\*)?(?:\.(?:\d+|\*))?(hh|h|ll|l|L|z|j|t)?([diouxXeEfFgGaAcspn%])')

def formats(s):
	"""argument number -> its type, or None when the text isn't a printf format"""
	args={};k=0
	for m in FMT.finditer(s):
		if m.group(3)=='%':continue
		if '*' in m.group(0):return None
		pos=int(m.group(1)) if m.group(1) else (k:=k+1)
		args[pos]=(m.group(2) or '')+('d' if m.group(3) in 'diouxXc' else 'f' if m.group(3) in 'eEfFgGaA' else m.group(3))
	return args

def collect():
	found={};order=[]
	for root,dirs,files in os.walk(TOP):
		dirs[:]=sorted(d for d in dirs if d not in SKIP and not d.startswith('.'))
		for f in sorted(files):
			if f.endswith(('.c','.h')):
				p=os.path.join(root,f);extract(p,os.path.relpath(p,TOP),found,order)
	desktop(found,order)
	return found,order

def entries(found,order,done={},nplurals=2):
	"""the template's entries, with the translations in done (msgid, msgid_plural) -> entry"""
	out=[]
	for key in order:
		e=found[key];t=done.get((key[0],key[1] if len(key)>1 else None),{})
		for n in e['notes']:out.append('#. '+n)
		out.append('#: '+' '.join(e['refs']))
		flags=(['fuzzy'] if 'fuzzy' in t.get('flags','') else [])+(['c-format'] if any(formats(a) for a in key) else [])
		if flags:out.append('#, '+', '.join(flags))
		out.append('msgid '+po_quote(key[0]))
		if len(key)>1:out+=['msgid_plural '+po_quote(key[1])]+['msgstr[%d] %s'%(i,po_quote(t.get('msgstr[%d]'%i,''))) for i in range(nplurals)]
		else:out.append('msgstr '+po_quote(t.get('msgstr','')))
		out.append('')
	return out

def pot():
	found,order=collect()
	out=['# yamashell translations template, made by po/po.py pot: do not edit, translate a copy as LANG.po',
		'msgid ""','msgstr ""','"Content-Type: text/plain; charset=UTF-8\\n"','"Plural-Forms: nplurals=2; plural=(n != 1);\\n"','']
	open(os.path.join(HERE,DOMAIN+'.pot'),'w',encoding='utf-8').write('\n'.join(out+entries(found,order)))
	print('%s.pot: %d strings'%(DOMAIN,len(order)))

def update(path):
	"""LANG.po follows the sources: translations kept, new text added empty, text gone from the sources kept as #~ at the end"""
	pot();found,order=collect()
	old=parse_po(path);done={(e['msgid'],e.get('msgid_plural')):e for e in old if e['msgid']}
	head=next((e['msgstr'] for e in old if not e['msgid']),'')
	m=re.search(r'nplurals\s*=\s*(\d+)',head);nplurals=int(m.group(1)) if m else 2
	top=[];lines=open(path,encoding='utf-8').read().split('\n')
	for l in lines:
		if not l.startswith('#'):break
		top.append(l)
	out=top+['msgid ""','msgstr '+po_quote(head),'']+entries(found,order,done,nplurals)
	keys={(k[0],k[1] if len(k)>1 else None) for k in order};gone=0
	kept=re.findall(r'(?m)(?:^#~.*\n?)+','\n'.join(lines))
	for e in old:
		k=(e['msgid'],e.get('msgid_plural'))
		if not e['msgid'] or k in keys:continue
		gone+=1;out+=['#~ msgid '+po_quote(e['msgid']).replace('\n','\n#~ ')]
		if 'msgid_plural' in e:out+=['#~ msgid_plural '+po_quote(e['msgid_plural']).replace('\n','\n#~ ')]+['#~ %s %s'%(f,po_quote(e[f]).replace('\n','\n#~ ')) for f in sorted(x for x in e if x.startswith('msgstr['))]
		else:out+=['#~ msgstr '+po_quote(e.get('msgstr','')).replace('\n','\n#~ ')]
		out.append('')
	out+=[b.rstrip('\n')+'\n' for b in kept]
	open(path,'w',encoding='utf-8').write('\n'.join(out))
	todo=lambda t:not t or 'fuzzy' in t['flags'] or not all(t[x] for x in t if x.startswith('msgstr'))
	new=sum(1 for k in order if todo(done.get((k[0],k[1] if len(k)>1 else None))))
	print('%s: %d strings, %d to translate, %d more no longer used (kept as #~ at the end)'%(os.path.basename(path),len(order),new,gone))

def po_unquote(s):
	s=s.strip()[1:-1];out='';i=0
	while i<len(s):
		if s[i]=='\\':out+=ESC.get(s[i+1],s[i+1]);i+=2
		else:out+=s[i];i+=1
	return out

def parse_po(path):
	entries=[];e=None;field=None
	def done():
		if e and 'msgid' in e:entries.append(e)
	for raw in open(path,encoding='utf-8'):
		l=raw.strip()
		if not l:continue
		if l.startswith('#'):
			if e and 'msgid' in e:done();e=None
			if e is None:e={'flags':''}
			if l.startswith('#,'):e['flags']+=l[2:]
			continue
		m=re.match(r'(msgctxt|msgid_plural|msgid|msgstr(?:\[(\d+)\])?)\s+(".*")$',l)
		if m:
			if m.group(1) in ('msgid','msgctxt') and e and 'msgid' in e:done();e=None
			if e is None:e={'flags':''}
			field=m.group(1);e[field]=po_unquote(m.group(3))
		elif l.startswith('"') and field:e[field]+=po_unquote(l)
	done()
	return entries

def mo(outdir,podir=HERE):
	os.makedirs(outdir,exist_ok=True)
	for f in sorted(os.listdir(podir)):
		if not f.endswith('.po'):continue
		lang=f[:-3].replace('-','_');table={}
		for e in parse_po(os.path.join(podir,f)):
			if 'fuzzy' in e['flags'] or 'msgctxt' in e:continue
			forms=[e[k] for k in sorted((k for k in e if k.startswith('msgstr[')),key=lambda k:int(k[7:-1]))] if 'msgid_plural' in e else [e.get('msgstr','')]
			if not e['msgid']:table[b'']=forms[0].encode();continue
			if not all(forms):continue
			src=formats(e.get('msgid_plural',e['msgid']))
			bad=[t for t in forms if src is not None and ((f2:=formats(t)) is None or any(src.get(k)!=v for k,v in f2.items()))]
			if bad:print('%s: "%s" left out, its %% arguments differ from the English'%(f,e['msgid']),file=sys.stderr);continue
			key=e['msgid'].encode()+(b'\0'+e['msgid_plural'].encode() if 'msgid_plural' in e else b'')
			table[key]=b'\0'.join(t.encode() for t in forms)
		write_mo(outdir,lang,table)

def write_mo(outdir,lang,table):
	keys=sorted(table);n=len(keys);o=28;t=o+8*n;data=t+8*n
	head=struct.pack('<7I',0x950412de,0,n,o,t,0,data);ot=b'';tt=b'';blob=b''
	for k in keys:ot+=struct.pack('<2I',len(k),data+len(blob));blob+=k+b'\0'
	for k in keys:tt+=struct.pack('<2I',len(table[k]),data+len(blob));blob+=table[k]+b'\0'
	d=os.path.join(outdir,lang,'LC_MESSAGES');os.makedirs(d,exist_ok=True)
	open(os.path.join(d,DOMAIN+'.mo'),'wb').write(head+ot+tt+blob)

ACCENT=str.maketrans('aceinouyACEINOUY','åçéîñöüýÅÇÉÎÑÖÜÝ')
def pseudo_text(s):
	"""accented, in brackets and a third longer; the printf parts stay as they are"""
	out='';last=0
	for m in FMT.finditer(s):out+=s[last:m.start()].translate(ACCENT)+m.group();last=m.end()
	out+=s[last:].translate(ACCENT)
	return '['+out+'~'*max(1,len(s)//3)+']'

def pseudo(outdir):
	"""language qps from yamashell.pot: English left on screen was missed, cut text will be cut when translated"""
	table={b'':b'Content-Type: text/plain; charset=UTF-8\nPlural-Forms: nplurals=2; plural=(n != 1);\n'}
	for e in parse_po(os.path.join(HERE,DOMAIN+'.pot')):
		if not e['msgid']:continue
		if 'msgid_plural' in e:table[(e['msgid']+'\0'+e['msgid_plural']).encode()]=(pseudo_text(e['msgid'])+'\0'+pseudo_text(e['msgid_plural'])).encode()
		else:table[e['msgid'].encode()]=pseudo_text(e['msgid']).encode()
	write_mo(outdir,'qps',table)

if __name__=='__main__':
	if sys.argv[1:]==['pot']:pot()
	elif len(sys.argv) in (3,4) and sys.argv[1]=='mo':mo(*sys.argv[2:])
	elif len(sys.argv)==3 and sys.argv[1]=='pseudo':pseudo(sys.argv[2])
	elif len(sys.argv)==3 and sys.argv[1]=='update':update(sys.argv[2])
	else:sys.exit('usage: po.py pot | po.py update LANG.po | po.py mo DIR [PODIR] | po.py pseudo DIR')
