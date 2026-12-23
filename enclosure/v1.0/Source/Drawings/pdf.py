from reportlab.pdfgen.canvas import Canvas
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
import json,glob
pdfmetrics.registerFont(TTFont('Heiti','/System/Library/Fonts/STHeiti Medium.ttc'))
for n in glob.glob('AC4G*.json'):
 c=Canvas(n[:-5]+'.pdf',pagesize=(297*mm,210*mm))
 c.setTitle('AmpCat 4L-G / '+n[:-5])
 c.scale(mm,mm)
 for t,color,*v in json.load(open(n)):
  rgb=[((color>>b)&255)/255 for b in (16,8,0)]
  c.setStrokeColorRGB(*rgb);c.setFillColorRGB(*rgb)
  if t=='text':
   x,y,z,s,align=v;c.setFont('Heiti',z)
   c.drawString(x-align*c.stringWidth(s,'Heiti',z),210-y-z*.34,s)
  else:
   w,pts=v;c.setLineWidth(w)
   p=c.beginPath()
   for op,*q in pts:
    if op=='O':p.circle(q[0],210-q[1],q[2]);continue
    q[1::2]=[210-a for a in q[1::2]]
    {'M':p.moveTo,'L':p.lineTo,'B':p.curveTo}[op](*q)
   c.drawPath(p,stroke=int(t!='fill'),fill=int(t=='fill'))
 c.showPage();c.save()

