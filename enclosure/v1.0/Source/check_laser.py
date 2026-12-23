from shapely.geometry import Polygon, Point,GeometryCollection
from shapely.affinity import scale,translate
from xml.etree.ElementTree import parse
import ezdxf
f=ezdxf.readfile('out/Artwork/AC4G-Laser.dxf')
print('DXF',f.dxfversion,'units',f.units)
check=f.audit()
print('Errors',len(check.errors),'fixes',len(check.fixes))
a=GeometryCollection()
for e in f.modelspace():
 assert e.closed
 a=a.symmetric_difference(Polygon(e.get_points('xy')))
b=GeometryCollection()
for p in parse('out/Artwork/AC4G-Laser.svg').getroot()[0].get('d').split('Z')[:-1]:
 b=b.symmetric_difference(Polygon([list(map(float,u.split()))for u in p[1:].split('L')]))
c=translate(scale(a,yfact=-1,origin=(0,0)),yoff=14.5)
print('SVG/DXF difference (mm2)',c.symmetric_difference(b).area)
print('All artwork to hole edge (mm)',b.distance(Point(12.25,7.47))-1.25)
paw=min(p.distance(Point(12.25,7.47))-1.25 for p in b.geoms if p.bounds[0]>14)
print('Cat to hole edge (mm)',paw)
print('Top view ink bounds, mm from top left (J2 left)',b.bounds)
assert f.units==4 and not check.errors and c.symmetric_difference(b).area<1e-6 and paw>1.8
