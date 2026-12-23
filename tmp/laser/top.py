from OCC.Core.STEPControl import STEPControl_Reader
from OCC.Core.BRepCheck import BRepCheck_Analyzer
from OCC.Extend.TopologyUtils import TopologyExplorer
from OCC.Core.Bnd import Bnd_Box
from OCC.Core.BRepBndLib import brepbndlib
from OCC.Core.BRepAdaptor import BRepAdaptor_Curve
from OCC.Core.GeomAbs import GeomAbs_Circle
import json
a=STEPControl_Reader();assert a.ReadFile('enclosure/v1.0/CNC/AC4G-01-Top.step')==1
a.TransferRoots();s=a.OneShape();b=Bnd_Box();brepbndlib.Add(s,b)
assert BRepCheck_Analyzer(s).IsValid()
x0,y0,z0,x1,y1,z1=[round(x,5) for x in b.Get()]
print('STEP',x0,y0,z0,x1,y1,z1)
circles=set()
for e in TopologyExplorer(s).edges():
 c=BRepAdaptor_Curve(e)
 if c.GetType()==GeomAbs_Circle:
  q=c.Circle()
  x,y,z=q.Location().Coord()
  if abs(z-z1)<1e-6 and abs(q.Axis().Direction().Z())>.999:
   circles.add((x,y,q.Radius()))
print('Top circles',circles)
(x,y,r),=circles
dims=[round(v,5) for v in (x1-x0,y1-y0,x1-x,y1-y,r)]
print('J2 left, looking at outside face, DXF w h cx cy r',dims)
assert dims==[40.6,14.5,12.25,7.03,1.25]
json.dump(dims,open('tmp/laser/dims.json','w'))
