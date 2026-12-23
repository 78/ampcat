import ezdxf,json
from ezdxf import bbox
from shapely.geometry import Polygon, Point, GeometryCollection,box
from pathlib import Path
from xml.etree.ElementTree import parse
from math import isclose
art=Path('enclosure/v1.0/Artwork')
out=art/'CNC-20261218'
out.mkdir(exist_ok=True)
dest=out/'AC4G-01-Top-Laser-Position.dxf'
w,h,cx,cy,r=json.load(open('tmp/laser/dims.json'))
old=ezdxf.readfile(art/'AC4G-Laser.dxf')
assert old.units==4 and len(old.modelspace())==36
doc=ezdxf.new('R2000',units=4)
doc.header['$MEASUREMENT']=1
doc.header['$INSBASE']=(0.,0.,0.)
ref='REF_NO_LASER'
eng='ENGRAVE'
doc.layers.add(ref,color=1,plot=False)
doc.layers.add(eng,color=7)
m=doc.modelspace()
m.add_lwpolyline([(0,0),(w,0),(w,h),(0,h)],close=True,dxfattribs={'layer':ref,'color':1})
m.add_circle((cx,cy),r,dxfattribs={'layer':ref,'color':1})
def points(e):
 assert e.dxftype()=='LWPOLYLINE' and e.closed and not e.has_arc and not e.has_width
 return [(float(x),float(y)) for x,y in e.get_points('xy')]
original=[points(e) for e in old.modelspace()]
for pts in original:
 m.add_lwpolyline(pts,close=True,dxfattribs={'layer':eng,'color':7})
doc.set_modelspace_vport(height=28,center=(w/2,h/2))
m.dxf.extmin=(0.,0.,0.)
m.dxf.extmax=(w,h,0.)
doc.header['$EXTMIN']=(0.,0.,0.)
doc.header['$EXTMAX']=(w,h,0.)
doc.saveas(dest)
d=ezdxf.readfile(dest)
audit=d.audit()
print('audit',len(audit.errors),len(audit.fixes))
assert d.units==4 and not audit.errors and not audit.fixes
m=d.modelspace()
assert len(m)==38
refs=[e for e in m if e.dxf.layer==ref]
frame,hole=refs
assert d.layers.get(ref).dxf.plot==0 and all(e.dxf.color==1 for e in refs)
assert points(frame)==[(0,0),(w,0),(w,h),(0,h)]
assert hole.dxftype()=='CIRCLE' and tuple(hole.dxf.center)==(cx,cy,0.) and hole.dxf.radius==r
engpts=[points(e) for e in m if e.dxf.layer==eng]
assert engpts==original
bb=bbox.extents(m)
print('extents',bb, d.header['$EXTMIN'],d.header['$EXTMAX'])
def combine(rings):
 g=GeometryCollection()
 for pts in rings:
  p=Polygon(pts)
  assert p.is_valid
  g=g.symmetric_difference(p)
 return g
mark=combine(engpts)
svg=combine([[(float(v.split()[0]),h-float(v.split()[1])) for v in s[1:].split('L')] for s in parse(art/'AC4G-Laser.svg').getroot()[0].get('d').split('Z')[:-1]])
assert mark.symmetric_difference(svg).area<1e-7
gap=mark.distance(Point(cx,cy))-r
print('marking',len(engpts),'closed paths',sum(map(len,engpts)),'vertices. hole edge gap',gap,'mm')
assert gap>0.58 and box(0,1,w,h-1).contains(mark)
def path(rings):
 return ''.join('M'+'L'.join(f'{x},{y}' for x,y in pts)+'Z' for pts in rings)
Path('tmp/laser/review.svg').write_text(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-0.8 -0.8 42.2 16.1" width="1266" height="483"><rect x="-1" y="-1" width="43" height="17" fill="white"/><g transform="translate(0 {h}) scale(1 -1)"><path d="{path(engpts)}" fill-rule="evenodd" fill="#222"/><g fill="none" stroke="#db3434" stroke-width=".07"><path d="{path([points(frame)])}"/><circle cx="{hole.dxf.center.x}" cy="{hole.dxf.center.y}" r="{hole.dxf.radius}"/></g></g></svg>')
print(dest)
