from PIL import Image
import subprocess
def render(n,m,w,h,a,e,wide,l=7,x=9,y=6.5,z=1):
 p=subprocess.check_output(['./r']+list(map(str,[m,w,h,a,e,wide,l,x,y,z])))
 im=Image.frombytes('RGBA',(w,h),p);print(n,im.getbbox(),flush=True);im.save(n+'.png')
