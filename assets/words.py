#!/usr/bin/env python3
# yet another helper yay
import bz2,gzip,math,os,re,sys
from collections import Counter,defaultdict

HERE=os.path.dirname(os.path.abspath(__file__))
KLetters={"en":"a-z","ru":"а-яё","fi":"a-zåäö"}
KNames={"tom","mary","том","тома","тому","томом","томе","мэри","tomin","tomia","tomille","tomilla","tomilta","marin","maria","sami","yanni","ziri"}
lang,words_gz,sentences,nwords,ncontexts=*sys.argv[1:4],int(sys.argv[4]),int(sys.argv[5])
word=re.compile("[%s]+(?:['-][%s]+)*"%((KLetters[lang]+KLetters[lang].upper(),)*2))
fold=lambda w:w.lower().replace("ё","е")

listed={}
for line in gzip.open(words_gz,"rt",encoding="utf-8"):
	m=re.match(r" word=([^,]+),f=(\d+)",line)
	if not m or "possibly_offensive" in line or "not_a_word" in line or not word.fullmatch(m[1]) or len(m[1])>24:continue
	if len(m[1])==1 and m[1] not in "aIвикосуяaоu":continue
	listed[m[1]]=max(listed.get(m[1],0),1.15**int(m[2]))
total=sum(listed.values())

said,pairs=Counter(),defaultdict(Counter)
for line in bz2.open(sentences,"rt",encoding="utf-8"):
	for part in re.split(r"[.!?:;()\"«»]+",line.split("\t")[2].replace("’","'")):
		last="^"
		for i,m in enumerate(re.finditer(r"[^\s,]+|,",part)):
			w=m[0]
			if not word.fullmatch(w):last=None;continue
			if i==0 and w not in listed or i==0 and w.lower() in listed:w=w.lower() if w!="I" else w
			if fold(w) in KNames or w not in listed:last=None;continue
			said[w]+=1
			if last:pairs[last][w]+=1
			last=w.lower()
heard=sum(said.values())
score={w:.4*p/total+.6*said[w]/heard for w,p in listed.items() if fold(w) not in KNames}
best={}
for w,p in score.items():
	if len(w)>1 and w.isupper():p*=.2
	k=(fold(w),"ё" in w.lower() and fold(w) in listed)
	if k not in best or p>score[best[k]]:best[k]=w
top=sorted(best.values(),key=lambda w:-score[w])[:nwords]
known=set(top)
low,high=math.log(score[top[-1]]),math.log(score[top[0]])
level=lambda w:chr(32+round((math.log(score[w])-low)/(high-low)*94))
follow,use={},{}
for c in {"^"}|{w.lower() for w in top}:
	n=sum(pairs[c].values())
	next_=[w for w,k in pairs[c].most_common(60) if w in known and k>=5 and k/n>=(.001 if c=="^" else .01)][:40 if c=="^" else 16]
	if next_:follow[c]=next_;use[c]=sum(pairs[c][w] for w in next_)
for i,c in enumerate(sorted(follow,key=lambda c:-use[c])):
	if i>=ncontexts:del follow[c]
	elif i>=400:follow[c]=follow[c][:6]
os.makedirs(HERE+"/words",exist_ok=True)
with open(HERE+"/words/"+lang,"w",encoding="utf-8") as f:
	for w in sorted(top,key=lambda w:(fold(w).encode(),w)):f.write(w+level(w)+"\n")
	f.write("\n")
	for c in sorted(follow,key=lambda c:(fold(c).encode(),c)):f.write(c+" "+" ".join(follow[c])+"\n")
print(lang,len(top),"words",len(follow),"contexts, the rarest:",*top[-6:])
