import json,math,glob,collections
from collections import defaultdict,Counter
mm=.0254
def read(folder):
 da={};tombs=0
 for f in glob.glob(folder+'/pcb/*.epcb2')+glob.glob(folder+'/sch/*/*.esch2'):
  for l in open(f):
   if '||' not in l:continue
   h,p=l.rstrip().split('||',1);h=json.loads(h);t=h['type'];i=h.get('id');p=p.rstrip('|')
   if t=='DOCHEAD':w=json.loads(p);kind=w['docType'];uid=w['uuid']
   key=(kind,uid,t,i)
   if not p:
    tombs+=1;da.pop(key,None);continue
   da[key]=json.loads(p)
 c={};a=defaultdict(dict);s=defaultdict(dict);f=defaultdict(list);meta={};pad=defaultdict(dict);V=[];T=[];O=[];pour=[];N={}
 for (k,u,t,i),p in da.items():
  if k=='SCH_PAGE' and t=='ATTR':s[p['parentId']][p['key']]=p['value']
  if k=='FOOTPRINT':
   if t=='META':meta[u]=p['title']
   if t in ('FILL','POLY','PAD','HOLE'):f[u].append((t,p))
  if k!='PCB':continue
  if t=='COMPONENT':c[i]=p
  if t=='ATTR':a[p['parentId']][p['key']]=p['value']
  if t=='PAD_NET':_,pa,pn,_=json.loads(i);pad[pa][pn]=p['padNet']
  if t=='VIA':V.append(p)
  if t=='LINE':T.append(p)
  if t=='POLY' and p['layerId']==11:O.append(p['path'])
  if t=='POURED':pour.append(len(p['pourFill']))
 by={a[i]['Designator']:i for i in c}
 ref={v['Designator']:v.get('Supplier Part') for v in s.values()if v.get('Designator')}
 return locals()
import sys,hashlib,os
from pathlib import Path
root=Path(sys.argv[1])
A=read(str(root/'ampcat_4L_G'))
print('PCB SHA256',hashlib.sha256(next((root/'ampcat_4L_G/pcb').glob('*epcb2')).read_bytes()).hexdigest())

def rot(x,y,a):
 a=math.radians(a);return x*round(math.cos(a))-y*round(math.sin(a)),x*round(math.sin(a))+y*round(math.cos(a))
for d in (A,):
 globals().update(d)
 bb={};side={};holes=[]
 for k,j in by.items():
  cp=c[j]; side[k]=cp['layerId']
  def tr(x,y):
   rx,ry=rot(x, y if side[k]==1 else -y,cp['angle']);return mm*(rx+cp['x']),mm*(ry+cp['y'])
  for t,p in f[a[j]['Footprint']]:
   if t=='PAD' and k=='J2' and p['layerId']==12:
    x,y=tr(p['centerX'],p['centerY']);h=p['hole'];w=h['width']*mm/2;b=h['height']*mm/2
    holes.append((p['num'],[x-w,y-b,x+w,y+b]))
   if t not in ('FILL','POLY') or p['layerId']!=48:continue
   for path in ([p['path']] if t=='POLY' else p['path']):
    if not isinstance(path,list) or 'ARC'in path or path[0]=='CIRCLE':continue
    z=[u for u in path if type(u)!=str]
    for x,y in zip(z[::2],z[1::2]):
     x,y=tr(x,y)
     l=bb.get(k,[50,50,-50,-50]);bb[k]=[min(x,l[0]),min(y,l[1]),max(x,l[2]),max(y,l[3])]
 def gap(b,v):return math.hypot(max(0,b[0]-v[2],v[0]-b[2]),max(0,b[1]-v[3],v[1]-b[3]))
 import csv
 pads=[]
 with open('parts.csv','w')as fp:
  out=csv.writer(fp);out.writerow('Designator,Side,X,Y,Angle,Footprint,Mount'.split(','))
  for k,j in by.items():
   cp=c[j]
   out.writerow([k,('Top' if side[k]==1 else 'Bottom'),round(cp['x']*mm,5),round(cp['y']*mm,5),cp['angle'],meta[a[j]['Footprint']],int(k[:2]!='TP')])
   for t,p in f[a[j]['Footprint']]:
    if t!='PAD' or p['layerId']==12:continue
    x,y=tr(p['centerX'],p['centerY']);pa=p['defaultPad']
    if 'width' not in pa or not pa['width']:print('unsupported',k,p['num']);continue
    hx,hy=map(abs,rot(mm*pa['width']/2,mm*pa['height']/2,cp['angle']+p['padAngle']))
    pads.append([k,pad[j].get(p['num'],'') or k+'.'+p['num'],side[k] if p['layerId']==1 else 3-side[k],[x-hx,y-hy,x+hx,y+hy]])
   if k not in bb: print('MISSING',k);continue
   if k[0] in 'UYQJ' or k in ['D1','D4','LED1'] or min(bb[k][1],13-bb[k][3])<.25:print(k,side[k],[round(q,3)for q in bb[k]])
 print(len(pads),holes)
 for i,(r,n,l,(x,y,X,Y)) in enumerate(pads):
  for q,w,o,(u,v,U,W) in pads[:i]:
   if l==o and min(U,X)>max(u,x) and min(W,Y)>max(v,y):assert n==w,(r,q,n,w)
 verify={v['Ref']:v for v in csv.DictReader(open(root/'verification/placement.tsv'),delimiter='\t')}
 assert set(verify)==set(by)
 for k,l,x,y,a,f1,m in list(csv.reader(open("parts.csv")))[1:]:
  q=verify[k];assert l.lower()==q['Side'] and math.dist((float(x),float(y)),(float(q['X_mm']),float(q['Y_mm'])))<.00002 and (float(a)-float(q['Angle']))%360==0
 print('PLACEMENT VERIFIED',len(by))
 json.dump([bb,pads],open('bb.json','w'))
