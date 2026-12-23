from PIL import Image
import numpy as np,json,subprocess
subprocess.run(['rsvg-convert','-w','4060','-h','1450','out/Artwork/AC4G-Laser.svg','-o','engrave.png'],check=True)
im=Image.open('engrave.png').convert('RGBA')
t=np.zeros((1450,4060,4),dtype=np.uint8)
t[:,:,:3]=[48,56,64]
t[:,:,3]=np.asarray(im)[:,:,3]
y,x=np.ogrid[:1450,:4060]
r=np.hypot(x-1224.5,y-746.5)
t[r<125]=[86,102,109,255]
t[r<=119]=[91,252,248,255]
t[:,:,0]=np.where(r<=119,91+121*np.exp(-(r/76)**2),t[:,:,0])
t.tofile('map')
Image.fromarray(t).save('print.png')
subprocess.run(['rsvg-convert','-w','2030','look.svg','-o','out/Artwork/Preview.png'],check=True)
if __name__=='__main__':
 with open('tri','wb') as out:
  for name,m,g,pts,ind in json.load(open('mesh.json')):
   pts=np.array(pts);ind=np.array(ind);p=pts[ind]
   N=np.cross(p[:,1]-p[:,0],p[:,2]-p[:,0]);N/=np.maximum(np.linalg.norm(N,axis=1)[:,None],1e-12)
   nv=np.zeros_like(pts)
   for j in range(3):np.add.at(nv,ind[:,j],N)
   nv/=np.maximum(np.linalg.norm(nv,axis=1)[:,None],1e-12)
   a=np.hstack([p.reshape(-1,9),nv[ind].reshape(-1,9),np.tile([m,g,1 if name in ('U7','U8','U9','U12') else 2 if name in ('LED1','J1','J2') else 0],(len(p),1))])
   a.astype('float32').tofile(out)
