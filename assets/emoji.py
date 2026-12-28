#!/usr/bin/env python3
"""shrinks NotoColorEmoji.ttf to the single code point emojis and writes emoji.list, one line per group.
needs fonttools and pillow

usage: emoji.py <NotoColorEmoji.ttf> <emoji-test.txt>
"""
import io
import os
import re
import sys
from fontTools import subset
from fontTools.ttLib import TTFont
from PIL import Image

HERE=os.path.dirname(os.path.abspath(__file__))
KHeight,KPpem,KColors=40,34,96

font=TTFont(sys.argv[1])
cmap=font.getBestCmap()
groups=[]
for line in open(sys.argv[2],encoding="utf-8"):
	if line.startswith("# group:"):
		groups.append([]);continue
	m=re.match(r"([0-9A-F ]+?)\s*; fully-qualified",line)
	if not m:continue
	cps=[int(x,16) for x in m[1].split()]
	if len(cps)>2 or (len(cps)==2 and cps[1]!=0xfe0f) or cps[0] not in cmap:continue
	groups[-1].append(cps)
groups=[g for g in groups if g]
flags=groups.pop() # few without the countries, they go with the symbols
groups[-1]+=flags

o=subset.Options(drop_tables=["GSUB","vhea","vmtx"],glyph_names=False,notdef_outline=True,name_IDs=[0,1,2,3,4,5,6,13,14])
s=subset.Subsetter(o)
s.populate(unicodes=sorted({c[0] for g in groups for c in g}))
s.subset(font)
font["cmap"].tables=[t for t in font["cmap"].tables if t.format!=14]

strike=font["CBLC"].strikes[0]
old=strike.bitmapSizeTable.ppemY
for table in font["CBDT"].strikeData:
	for g in table.values():
		im=Image.open(io.BytesIO(g.imageData)).convert("RGBA")
		k=KHeight/im.height
		im=im.convert("RGBa").resize((round(im.width*k),KHeight),Image.LANCZOS).convert("RGBA")
		out=io.BytesIO()
		im.quantize(KColors,method=Image.Quantize.FASTOCTREE,dither=Image.Dither.NONE).save(out,"PNG",optimize=True)
		g.imageData=out.getvalue()
		m=g.metrics
		m.height,m.width=im.height,im.width
		m.BearingX=round(m.BearingX*k);m.BearingY=round(m.BearingY*k);m.Advance=round(m.Advance*k)
b=strike.bitmapSizeTable
b.ppemX=b.ppemY=KPpem
for line in (b.hori,b.vert):
	for f in ("ascender","descender","widthMax","minOriginSB","minAdvanceSB","maxBeforeBL","minAfterBL"):
		setattr(line,f,round(getattr(line,f)*KPpem/old))
font.save(os.path.join(HERE,"NotoColorEmoji-small.ttf"))
with open(os.path.join(HERE,"emoji.list"),"w",encoding="utf-8") as f:
	for g in groups:f.write(" ".join("".join(map(chr,c)) for c in g)+"\n")
print([len(g) for g in groups],sum(map(len,groups)),"emojis")
