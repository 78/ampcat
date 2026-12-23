from OCC.Core.gp import gp_Ax2,gp_Dir
import csv,math,os,json,sys
from OCC.Core.gp import gp_Pnt as P,gp_Vec as V,gp_Trsf
from OCC.Core.BRepPrimAPI import *
from OCC.Core.BRepAlgoAPI import *
from OCC.Core.BRepBuilderAPI import *
from OCC.Core.BRepFilletAPI import BRepFilletAPI_MakeFillet
from OCC.Extend.TopologyUtils import TopologyExplorer
from OCC.Core.BRepCheck import BRepCheck_Analyzer
from OCC.Core.BRepMesh import BRepMesh_IncrementalMesh
from OCC.Core.BRep import BRep_Tool,BRep_Builder
from OCC.Core.TopLoc import TopLoc_Location
from OCC.Core.TopAbs import TopAbs_REVERSED
from OCC.Core.TopoDS import TopoDS_Compound
from OCC.Core.BRepGProp import brepgprop
from OCC.Core.GProp import GProp_GProps
from OCC.Extend.DataExchange import write_step_file
def box(x,y,z,X,Y,Z,r=0,ax=0):
 b=BRepPrimAPI_MakeBox(P(x,y,z),P(X,Y,Z)).Shape()
 if r:
  ff=BRepFilletAPI_MakeFillet(b)
  for e in TopologyExplorer(b).edges():
   a,c=[BRep_Tool.Pnt(v).Coord()for v in TopologyExplorer(e).vertices()]
   if abs(a[ax]-c[ax])>1e-6:ff.Add(r,e)
  return ff.Shape()
 return b
def cyl(x,y,z,r,h):return BRepPrimAPI_MakeCylinder(gp_Ax2(P(x,y,z),gp_Dir(0,0,1)),r,h).Shape()
def cut(a,b):return BRepAlgoAPI_Cut(a,b).Shape()
def common(a,b):return BRepAlgoAPI_Common(a,b).Shape()
def fuse(a,b):return BRepAlgoAPI_Fuse(a,b).Shape()
def compound(sh):
 b=BRep_Builder();c=TopoDS_Compound();b.MakeCompound(c)
 for s in sh:b.Add(c,s)
 return c
def vol(s):
 p=GProp_GProps();brepgprop.VolumeProperties(s,p);return p.Mass()
def prism(pts,z,h):
 p=BRepBuilderAPI_MakePolygon()
 for x,y in pts:p.Add(P(x,y,z))
 p.Close();return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(p.Wire()).Face(),V(0,0,h)).Shape()
parts=[]
def add(n,s,m,g=0):
 parts.append((n,s,m,g))
 return s
def cable(x,X,w,h,zc,r):return box(x,6.5-w/2,zc-h/2,X,6.5+w/2,zc+h/2,r)
# All dimensions mm. PCB midplane = 0. Vertical closure; split plane glue allowance .06.
from OCC.Core.BRepAdaptor import BRepAdaptor_Curve
from OCC.Core.BRepExtrema import BRepExtrema_DistShapeShape
from OCC.Core.Bnd import Bnd_Box
from OCC.Core.BRepBndLib import brepbndlib
def bounds(s):
 b=Bnd_Box();brepbndlib.AddOptimal(s,b,False,False);return b.Get()
def floor_round(s,r):
 f=BRepFilletAPI_MakeFillet(s)
 for e in TopologyExplorer(s).edges():
  b=bounds(e)
  if b[5]-b[2]<1e-6 and b[3]-b[0]>25:f.Add(r,e)
 return f.Shape()
# Unibody collar-free enclosure (40.60 x 14.50 x 5.80 mm, X = -3.95..+36.65, Z = -2.80..+3.00, >= 0.80 mm main faces, flat floor + stepped J1 cradle).
body=cable(-3.95,36.65,14.50,5.80,.10,1.0)
air=floor_round(box(-.50,-.16,-2.00,36.15,13.16,2.20,.55,2),.40)
body=cut(body,air)
body=cut(body,box(-2.95,2.08,-1.96,.20,10.92,1.98,.55,2))
body=cut(body,cable(-4.50,-2.75,8.56,2.72,0,1.35))
body=cut(body,cable(35.50,38,9.60,3.70,.35,.82))
body=cut(body,cyl(24.40,6.72,1.85,1.25,1.35))
def clean(s):
 from OCC.Core.ShapeUpgrade import ShapeUpgrade_UnifySameDomain
 u=ShapeUpgrade_UnifySameDomain(s,True,True,False);u.Build()
 sh=u.Shape();solids=list(TopologyExplorer(sh).solids());assert len(solids)==1
 return solids[0]
top=add('AC4G-01-Top',clean(common(body,box(-5,-3,.03,38,16,6))),0,3)
btm=add('AC4G-02-Base',clean(common(body,box(-5,-3,-4,38,16,-.03))),0,-3)
for y in [-.66,13.25]:add('Bond',box(-3.77,y,-.03,36.47,y+.41,.03),6,-2)
# Short diffusion insert, optional for first mechanical fit
lens=add('AC4G-01-Lens',clean(fuse(cyl(24.40,6.72,1.85,1.52,.35),cyl(24.40,6.72,2.10,1.19,.85))),7,2)
board=prism([(0.025,0),(35.70,0),(36,.3),(36,1.85),(29.50,1.85),(29.50,11.15),(36,11.15),(36,12.7),(35.70,13),(0.025,13),(0.025,9.5502),(-0.875,9.5502),(-0.875,3.4502),(0.025,3.4502)],-.4,.8)
tongue=BRepFilletAPI_MakeFillet(board)
for e in TopologyExplorer(board).edges():
 v=bounds(e)
 if v[3]<-.874 and v[5]-v[2]>.79:tongue.Add(.20,e)
board=tongue.Shape()
for x in (29.899125,33.89894):
 for y in (.88017,12.11983):
  l=.499985 if x<31 else .69999
  board=cut(board,box(x-l,y-.25,-1,x+l,y+.25,1,.24999,2))
  add('J2_tab',box(x-l+.13,y-.11,-.95,x+l-.13,y+.11,.77),2)
  y1,y2=(y+.11,2.03) if y<6 else (10.97,y-.11)
  add('J2_flange',box(x-l+.13,y1,.47,x+l-.13,y2,.69),2)
add('PCB',board,3)
# J1 U261-241N-4BS60 factory 3D profile: 6.70 mm exposed 8.25x2.40 plug + 8.48x3.57 stepped rear block (-2.75..-0.05) locked inside shell cradle
j1_plug=cut(cable(-10.65,-2.65,8.25,2.40,0,1.19),cable(-11,-3.10,7.89,2.04,0,1.01))
j1_rear=cut(box(-2.75,2.26,-1.76,-.05,10.74,1.81,.48,2),box(-.90,3.43,-.42,0,9.57,.42))
add('J1',clean(fuse(j1_plug,j1_rear)),2)
add('J1_insert',cut(cable(-10.55,-3.10,7.88,2.03,0,1.00),cable(-11,-4,6.95,1.02,0,.50)),4)
for j in range(12):
 y=3.75+j*.5
 for z in [-.506,.45]:add('J1_pin',box(-10.25,y-.11,z,-5,y+.11,z+.056),8)
# J2 C2906290, 3.16 high with mounting plane 1.60 above bottom
add('J2',cut(cable(29.50,36.00,8.94,3.16,.38,1.48),cable(29.95,37,8.34,2.56,.38,1.275)),2)
add('J2_insert',cable(30.48,35.53,6.68,.70,.38,.24),4)
add('J2_back',cable(29.95,30.48,8.32,2.54,.38,1.26),4)
for y in [-3.2,-2.4,-1.75,-1.25,-.75,-.25,.25,.75,1.25,1.75,2.4,3.2]:
 for z in (-.016,.73):add('J2_pin',box(30.48,6.385+y,z,35.16,6.615+y,z+.046),8)
bb,pads=json.load(open('bb.json'))
groups=[]
for k,net,l,(x,y,X,Y) in pads:
 z=.40 if l==1 else -.445
 shape=box(x,y,z,X,Y,z+.045)
 for i in reversed(range(len(groups))):
  m,o,a,b,A,B,t,col=groups[i]
  if l==o and net==m and min(X,A)>max(x,a) and min(Y,B)>max(y,b):
   shape=fuse(shape,t);groups.pop(i)
   x,y,X,Y=min(a,x),min(b,y),max(A,X),max(B,Y)
 groups.append((net,l,x,y,X,Y,shape,8 if k.startswith('TP') else 9))
for net,l,x,y,X,Y,t,col in groups:add('Contacts',t,col)
dims={}
for k,side,cx_s,cy_s,a_s,f,m in list(csv.reader(open('parts.csv')))[1:]:
 if k.startswith(('J','TP')):continue
 x,y,X,Y=bb[k];u=side=='Top';t=f.startswith(('C0','R0','L0'))
 if k in ('U7','U8','U9','U12'):
  cx,cy,ang=float(cx_s),float(cy_s),float(a_s)%180
  hx,hy=(1.525,0.875) if X-x>Y-y else (0.875,1.525)
  x,X,y,Y=cx-hx,cx+hx,cy-hy,cy+hy
 h=(.48 if '0402' in f else .73) if t else 1.45 if ('SOT-23-5' in f or 'SOT-23-6' in f) else 1.20 if k=='U6' else 1.15 if 'SOT' in f else .93 if 'SC-70' in f or k.startswith('D') else .80
 if k=='LED1':h=1.0
 if k in ['U14','U13','U10','U15']:h=dict(U14=1.10,U13=1.10,U10=1.10,U15=.75)[k]
 z,Z=(.445,.4+h)if u else (-.4-h,-.445)
 mat=10 if k[0]=='C' else 5 if k=='LED1' else 2 if k=='Y1' else 4
 if t:
  if X-x>Y-y:
   for xx in [x,X-.14]:add('tip',box(xx,y,z,xx+.14,Y,Z),9)
   x+=.14;X-=.14
  else:
   for yy in [y,Y-.14]:add('tip',box(x,yy,z,X,yy+.14,Z),9)
   y+=.14;Y-=.14
 dims[k]=add(k,box(x,y,z,X,Y,Z,.07 if not t else 0,2),mat)
 if k=='LED1':add('RGB',cyl(24.40,6.72,Z,.77,.018),11)
 
for k in ['U1','Q1','U2','Q2']:
 x,y,X,Y=bb[k];z,Z,g=(1.20,2.20,1) if k in ('U2','Q2') else (-2.00,-1.20,-1)
 add('Pad_'+k,box(x+.25,y+.25,z,X-.25,Y-.25,Z,.12,2),12,g)
def check():
 data=[]
 for n,s,m,g in parts:
  assert BRepCheck_Analyzer(s).IsValid(),n
  data.append((n,s,g,bounds(s)))
  if g:print(n,round(vol(s),3),[round(x,3)for x in bounds(s)],flush=True)
 def close(a,b,margin=0):
  return all(min(a[j+3],b[j+3])+margin>max(a[j],b[j]) for j in range(3))
 for i,(n,s,g,a) in enumerate(data):
  for l,p,h,b in data[:i]:
   if close(a,b,1e-6):
    v=vol(common(s,p))
    if v>1e-6:print('INTERSECT',n,l,round(v,6),a,b,flush=True)
    assert v<1e-6,(n,l)
 for shell in (top,btm,lens):
  pairs=[(BRepExtrema_DistShapeShape(shell,s).Value(),n)for n,s,g,b in data if not g]
  print('NEAREST',sorted(pairs)[:5],flush=True)
 for n,s,g,b in data:
  if n in ('J1','J2','LED1','D1','U6','U7','U8','U9','U12','Q1','U1','U10','U13','U14','U15','PCB','Q2','Q8','U2','RGB','Y1','Y2'):
   print('DIST',n,[round(BRepExtrema_DistShapeShape(u,s).Value(),4)for u in (top,btm,lens)],flush=True)
 j2_sh=next(s for n,s,_,_ in data if n=='J2')
 print('DIST_J2_U7',round(BRepExtrema_DistShapeShape(j2_sh,dims['U7']).Value(),4),flush=True)
check()
print('All modelled pairs checked. No overlap > 1e-6 mm3. Bodies:',len(parts))
def mesh(n,s,m,g):
 BRepMesh_IncrementalMesh(s,.008,False,.095,False)
 pts=[];ind=[]
 for f in TopologyExplorer(s,ignore_orientation=False).faces():
  loc=TopLoc_Location();t=BRep_Tool.Triangulation(f,loc);tr=loc.Transformation();off=len(pts)-1
  pts.extend([[round(z,5) for z in t.Node(i).Transformed(tr).Coord()]for i in range(1,t.NbNodes()+1)])
  for i in range(1,t.NbTriangles()+1):
   a,b,c=t.Triangle(i).Get()
   if f.Orientation()==TopAbs_REVERSED:b,c=c,b
   ind.append([a+off,b+off,c+off])
 return [n,m,g,pts,ind]
json.dump([mesh(*p) for p in parts],open('mesh.json','w'),separators=(',',':'))
from OCC.Core.BRepTools import breptools
def save(name,s):breptools.Write(s,""+name+".brep")
for n,s,m,g in parts:
 if n.startswith('AC4G-'):save(n,s)
save('AC4G-REF-Assembly',compound([s for n,s,m,g in parts]))
