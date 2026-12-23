"""AmpCat 4L-G • top face, J2 left, Y down, mm. Generates filled engraving contours."""
from shapely.geometry import Point,Polygon,LineString,box
from shapely.ops import unary_union
from pathlib import Path
import math,re
ink=[]
def dot(x,y,r):ink.append(Point(x,y).buffer(r,quad_segs=18))
def draw(s,w=.225):
 a=iter(s.split());p=[]
 for c in a:
  def pt():return (float(next(a)),float(next(a)))
  if c=='M':p.append(pt())
  elif c=='L':p.append(pt())
  elif c=='C':
   v=p[-1],pt(),pt(),pt()
   for i in range(1,25):
    t=i/24
    p.append(tuple(sum(k*z for k,z in zip(ax,[(1-t)**3,3*t*(1-t)**2,3*t*t*(1-t),t**3])) for ax in zip(*v)))
  elif c=='Z':p.append(p[0])
  else:raise ValueError(c)
 ink.append(LineString(p).buffer(w/2,cap_style=1,join_style=1) if w else Polygon(p).buffer(0))
# Head, with a slight turn to the left
from shapely.affinity import rotate,translate,scale
head=[]
def start_head():
 global ink
 ink=[]
def end_head():
 global ink
 for p in ink:head.append(translate(rotate(p,10,origin=(17.14,6.86)),3.52,.35))
 ink=head
start_head()

# Broad face and ears
draw('M 14.45 5.65 C 14.2 4.86 14.27 3.37 14.64 3.12 C 14.89 2.96 15.83 3.82 16.19 4.11 C 16.98 3.94 17.78 4.01 18.37 4.21 C 19.18 3.61 19.98 3.24 20.12 3.53 C 20.34 3.9 20.21 5.35 19.96 6.15 C 20.99 8.04 19.67 9.48 17.22 9.53 C 14.86 9.58 13.14 7.81 14.45 5.65 Z',.255)
draw('M 14.89 4.04 L 15.55 4.5 L 14.84 5.01 Z',0)
draw('M 19.64 4.29 L 19.51 5.24 L 18.94 4.72 Z',0)
for x,y in [(15.15,6.86),(17.71,6.86)]:
 ink.append(Point(x,y).buffer(.335).difference(Point(x+.10,y-.105).buffer(.094)))
draw('M 16.17 7.34 L 16.66 7.34 L 16.41 7.59 Z',0)
draw('M 15.91 7.74 C 15.99 7.99 16.32 7.99 16.41 7.67 C 16.48 8.01 16.91 8.06 17.01 7.74',.17)
draw('M 16.41 7.51 L 16.41 7.7',.16)
for x,y,dx,dy in [(14.95,7.48,-.59,-.04),(15.09,7.98,-.58,.1),(18.26,7.55,1.10,-.18),(18.27,8.03,.91,.21)]:
 draw(f'M {x} {y} L {x+dx} {y+dy}',.16)
for x,y,dx,h in [(16.22,4.16,.24,.74),(17.04,4.06,0,1.04),(17.89,4.15,-.21,.74)]:
 draw(f'M {x-.2} {y} C {x-.21} {y+.37} {x+dx-.09} {y+h} {x+dx} {y+h} C {x+dx+.11} {y+h} {x+.20} {y+.35} {x+.2} {y} Z',0)
end_head()
# Far paw lifted above the ball and near paw still below
draw('M 17.8 6.06 C 17.27 5.62 16.16 5.13 15.65 5.23 C 14.85 5.39 14.98 6.36 15.58 6.53 C 16.41 6.8 16.96 7.57 17.47 7.75',.25)
draw('M 15.52 6.45 C 15.49 6.29 15.59 6.15 15.7 6.11',.18)
draw('M 18.76 9.31 C 18.32 9.35 17.33 8.78 16.27 8.59 C 15.1 8.38 14.98 9.64 15.84 9.95 C 17.31 10.47 18.76 11.49 20.79 10.96 C 21.32 10.82 21.81 10.49 22.15 9.8',.25)
draw('M 15.76 9.88 C 15.76 9.71 15.86 9.53 16.01 9.47',.18)
draw('M 16.24 10.04 L 16.45 9.71',.18)
# Rear paw suspended in midair
draw('M 23.68 6.92 C 24.86 6.63 26.26 7.49 26.86 8.38 C 27.65 9.47 28.3 9.47 29.09 9.62 C 30.09 9.81 29.8 11.02 29.02 11.03 C 28.17 11.05 27.32 10.95 26.31 10.49',.26)
draw('M 24.8 9.14 C 25.54 9.17 26.09 9.82 26.35 10.55 C 26.56 11.15 27.29 11.24 27.62 11.71 C 28.11 12.41 27.33 12.97 26.66 12.7 C 25.6 12.27 25.01 11.53 24.17 11.45 C 23.16 11.36 22.45 11.45 21.18 10.84',.265)
draw('M 26.52 12.62 L 26.81 12.31',.17)
draw('M 28.6 11 L 28.6 10.7',.17)
draw('M 25.09 7.14 C 25.17 7.56 24.95 8.22 24.77 8.12 C 24.58 8.05 24.68 7.43 24.61 7.04 Z',0)
# Flowing tail
draw('M 26.29 7.79 C 27.77 7.81 28.53 6.43 27.95 5.77 C 27.55 5.32 26.86 5.65 26.63 5.16 C 26.41 4.69 26.88 4.21 27.62 4.26 C 30.51 4.46 30.21 8.54 27.62 9.13',.255)
draw('M 28.32 5.81 C 28.55 5.61 28.87 5.52 29.2 5.56',.195)
draw('M 28.41 6.48 C 28.81 6.39 29.13 6.48 29.39 6.64',.195)
# Sparkle & jump lines
for ang in [-52,-9,38]:
 a=math.radians(ang);c=math.cos(a);s=math.sin(a)
 draw(f'M {12.25-1.94*c} {7.47+1.94*s} L {12.25-2.61*c} {7.47+2.61*s}',.22)
draw('M 28.65 12.22 L 29.47 12.63',.19)
draw('M 29.9 11.65 L 31.1 11.95',.2)

def spark(x,y,r):
 q=[]
 for i in range(8):
  t=i*math.pi/4;u=r*(1 if not i%2 else .36)
  q.append((x+u*math.cos(t),y+u*math.sin(t)*1.25))
 ink.append(Polygon(q).buffer(.072))
spark(6.60,6.05,.65);spark(3.29,8.21,.33);dot(7.71,8.68,.165)
cut=len(ink)
# Hand drawn round wordmark
draw('M 28.19 8.53 L 28.91 6.31 C 28.98 6.08 29.13 6.08 29.2 6.31 L 29.92 8.53',.31)
draw('M 28.46 7.86 L 29.68 7.86',.29)
draw('M 30.49 8.53 L 30.49 6.99',.29)
draw('M 30.49 7.54 C 30.49 6.79 31.51 6.68 31.51 7.47 L 31.51 8.53',.29)
draw('M 31.51 7.55 C 31.51 6.79 32.53 6.68 32.53 7.47 L 32.53 8.53',.29)
draw('M 33.21 9.21 L 33.21 6.99',.29)
draw('M 33.21 7.76 C 33.21 6.62 34.52 6.62 34.52 7.76 C 34.52 8.87 33.21 8.87 33.21 7.76 Z',.29)
draw('M 36.62 6.55 C 36.08 5.71 35.07 6.18 35.07 7.37 C 35.07 8.55 36.07 9.02 36.65 8.17',.31)
draw('M 38.34 7.76 C 38.34 6.62 37.07 6.62 37.07 7.76 C 37.07 8.87 38.34 8.87 38.34 7.76 Z',.29)
draw('M 38.34 6.99 L 38.34 8.53',.29)
draw('M 39.20 6.44 L 39.20 8.1 C 39.2 8.44 39.35 8.58 39.66 8.5',.29)
draw('M 38.91 7.02 L 39.61 7.02',.29)
from shapely.affinity import translate
# Shift the wordmark closer to the tail
g=unary_union([translate(scale(p,.77,.86,origin=(28.0,7.5)),xoff=1.38) if i>=cut else scale(p,.925,.944,origin=(15.5,6.6)) if p.bounds[0]>14 else p for i,p in enumerate(ink)]).buffer(.013).buffer(-.013).simplify(.0035)
led=Point(12.25,7.47)
cat=unary_union([p for p in g.geoms if p.bounds[0]>14 and p.bounds[0]<28.8])
print('Paw clearance',cat.distance(led)-1.25)
print('Ink bounds',g.bounds,'hole clearance',g.distance(led)-1.25)
def path(p):
 return 'M'+'L'.join(f'{x:.4f} {y:.4f}'for x,y in p.coords[:-1])+'Z'
pieces=sorted(g.geoms,key=lambda z:-z.area)
print('Smallest areas',[(round(p.area,4),round(p.centroid.x,2),round(p.centroid.y,2)) for p in pieces[-6:]])
area=''.join(path(x) for p in pieces for x in [p.exterior,*p.interiors])
svg='<svg xmlns="http://www.w3.org/2000/svg" width="40.60mm" height="14.50mm" viewBox="0 0 40.6 14.5">'
mark='<path fill="#000000" fill-rule="evenodd" d="'+area+'"/>'
Path('out/Artwork/AC4G-Laser.svg').write_text(svg+mark+'</svg>')
Path('look.svg').write_text(svg+'<rect x="0" y="0" width="40.6" height="14.5" fill="#d7dce1"/>'+mark.replace('#000000','#303840')+'<circle cx="12.25" cy="7.47" r="1.25" fill="#677580"/><circle cx="12.25" cy="7.47" r="1.19" fill="#76fff5"/></svg>')

assert g.is_valid and g.distance(led)>1.55 and box(0,1,40.6,13.5).contains(g)
# DXF R2000. Closed contours, positive Y up. No positioning cuts.
dxf=[]
def tags(*args):dxf.extend(map(str,args))
tags(0,'SECTION',2,'HEADER',9,'$ACADVER',1,'AC1015',9,'$INSUNITS',70,4,0,'ENDSEC',0,'SECTION',2,'ENTITIES')
for p in pieces:
 for ring in [p.exterior,*p.interiors]:
  v=ring.coords[:-1]
  tags(0,'LWPOLYLINE',100,'AcDbEntity',8,'ENGRAVE',100,'AcDbPolyline',90,len(v),70,1)
  for x,y in v:tags(10,f'{x:.4f}',20,f'{14.5-y:.4f}')
tags(0,'ENDSEC',0,'EOF')
Path('out/Artwork/AC4G-Laser.dxf').write_text('\n'.join(dxf)+'\n')
