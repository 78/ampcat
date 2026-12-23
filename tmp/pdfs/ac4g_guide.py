from reportlab.pdfgen.canvas import Canvas
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from pathlib import Path
from xml.etree.ElementTree import parse
import re
A=Path("enclosure/v1.0/Artwork")
d=(A/'AC4G-Laser.dxf').read_text()
rings=[]
for part in d.split('LWPOLYLINE\n')[1:]:
 assert 'ENGRAVE' in part and '\n70\n1\n' in part
 pts=[(float(x),float(y))for x,y in re.findall(r'\n10\n([.0-9]+)\n20\n([.0-9]+)',part)]
 assert len(pts)==int(part.split('\n90\n')[1].splitlines()[0])
 rings.append(pts)
svg=[ [tuple(map(float,s.split())) for s in ring[1:].split('L')] for ring in parse(A/'AC4G-Laser.svg').getroot()[0].get('d').split('Z')[:-1]]
assert len(rings)==len(svg)==36
for a,b in zip(rings,svg):
 assert len(a)==len(b) and all(x==u and abs(14.5-y-v)<.000001 for (x,y),(u,v) in zip(a,b))
xs,ys=zip(*(p for ring in rings for p in ring))
print(len(xs),min(xs),max(xs),min(ys),max(ys))
pdfmetrics.registerFont(TTFont('zh','/System/Library/Fonts/STHeiti Medium.ttc'))
c=Canvas('output/pdf/AC4G-01-Laser-Position.pdf',pagesize=(297*mm,210*mm))
c.setTitle('AmpCat | AC4G-01-Top | 上盖激光打标定位图')
c.scale(mm,mm)
ink='#142E3F'; teal='#006E72';gray='#4A6273';pale='#AFBFCA';warn='#9B3F18'
def t(x,y,s,z=3.7,col=ink,a=0):
 c.setFont('zh',z);c.setFillColor(col);w=c.stringWidth(s,'zh',z)
 assert x-w*a>0 and x+w*(1-a)<297,(s,w)
 c.drawString(x-w*a,210-y-.34*z,s)
def line(x,y,u,v,col=teal,w=.24):
 c.setLineWidth(w);c.setStrokeColor(col);c.line(x,210-y,u,210-v)
def rect(x,y,w,h,color):
 c.setFillColor(color);c.rect(x,210-y-h,w,h,fill=1,stroke=0)
def arr(x,y,i,j):
 c.setFillColor(teal);p=c.beginPath();p.moveTo(x,210-y)
 for k in [-.62,.62]:p.lineTo(x+i*2.5+k*j,210-y-j*2.5+k*i)
 p.close();c.drawPath(p,fill=1,stroke=0)
t(13,13,'AmpCat    /    上盖激光打标定位图',6.6)
t(284,12,'AC4G-01-Top     /     4L-G     /     mm     /     5:1',4,teal,1)
line(13,21,284,21,w=.55)
t(13,29,'上盖外表面朝上，内腔朝下',4.35)
t(284,29,'仅供定位核对   ·   禁止将本页导入打标机',4.1,warn,1)
L=47;R=250;T=54;B=126.5;X=L+12.25*5;Y=T+7.47*5
rect(L,T,203,72.5,'#F1F5F7');c.setLineWidth(.4);c.setStrokeColor(gray);c.rect(L,210-B,203,B-T,stroke=1,fill=0)
for x in [L,X,R]:line(x,T-1,x,39)
for l,r,v in [(L,X,'12.25'),(X,R,'28.35')]:
 line(l,43,r,43);arr(l,43,1,0);arr(r,43,-1,0);t((l+r)/2,39,v,3.8,teal,.5)
line(X,T,X,Y-6.25,pale)
c.setFillColor('#A1E8E2');c.setStrokeColor(teal);c.setLineWidth(.31);c.circle(X,210-Y,6.25,stroke=1,fill=1)
for i,j in [(1,0),(0,1)]:line(X-1.55*i,Y-1.55*j,X+1.55*i,Y+1.55*j)
line(X,Y+6.25,X,114);t(X,118,'Ø2.50  导光孔，不打标',3.3,teal,.5)
p=c.beginPath()
for ring in rings:
 for i,(x,y) in enumerate(ring):(p.lineTo if i else p.moveTo)(L+x*5,210-B+5*y)
 p.close()
c.setFillColor('#101010');c.drawPath(p,stroke=0,fill=1,fillMode=0)
for x,j,port,desc in [(L,1,'J2  母座端','槽宽 9.60'),(R,-1,'J1  公头端','槽宽 8.56')]:
 line(x-32*j,89,x-1*j,89,teal,.5);arr(x-1*j,89,-j,0)
 t(x-18*j,81,port,4.45,teal,.5);t(x-18*j,96,desc,3.6,gray,.5)
for x in [L,R]:line(x,B+1,x,137)
line(L,135,R,135);arr(L,135,1,0);arr(R,135,-1,0)
rect(127,131,43,8,'#FFFFFF');t(148.5,134.8,'40.60 × 14.50',3.65,teal,.5)
line(13,144,284,144,pale)
t(13,153,'01    装夹与校对',4.4,teal)
t(151,153,'02    打标与首件确认',4.4,teal)
for x,rows in [(13,['从左到右依次为星点、导光孔、小猫、正读的 AmpCat 字标。','孔心距左端 12.25，距上边 7.47，距下边 7.03。','DXF 原点为本视图左下角，孔心坐标 (12.25, 7.03)。','若导入后原点丢失，图案最左点距左端 2.8883，最低点距下边 1.9514。']),(151,['仅用 AC4G-Laser.dxf，按 1:1 毫米导入，禁止镜像、缩放或自动居中。','阳极氧化后，在外表面按黑色区域填充打标，镂空处保留银色。','星点和孔旁三条光线需打标。青色孔、外框、引线及尺寸均不打标。','加工前请回传含上盖外形、导光孔和两端标识的叠图，确认后再打标。'])]:
 for i,s in enumerate(rows):
  assert c.stringWidth(s,'zh',3.52)<134,(s,c.stringWidth(s,'zh',3.52))
  t(x,163+i*8.1,s,3.52)
line(13,195,284,195,pale)
t(13,201,'核对方向时请使用本页外观视图。上盖 CNC 图为内腔视图，左右相反。',3.4,warn)
t(284,201,'AC4G   /   LASER    •    1 / 1',3.3,gray,1)
c.showPage();c.save()
