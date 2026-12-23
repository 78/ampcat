from PIL import Image,ImageDraw,ImageFilter,ImageFont
import numpy as np, math
navy='#182736';gray='#4c6270';accent='#037d82';line='#bcced0';warm='#c85421';paper='#f7f9fa'
def font(n,b=False,zh=False):
 return ImageFont.truetype(('/System/Library/Fonts/STHeiti '+('Medium' if b else 'Light')+'.ttc') if zh else '/Library/Fonts/SF-Pro-Display-'+('Semibold' if b else 'Regular')+'.otf',n)
def text(x,y,s,sz=30,c=navy,b=False,a='lm'):
 d.text((x,y),s,font=font(sz,b,any(ord(k)>127 for k in s)),anchor=a,fill=c)
def ln(pts,c=line,w=2):d.line(pts,c,w)
def canvas(w=2200,h=1700,color=paper):
 global im,d
 im=Image.new('RGB',(w,h),color);d=ImageDraw.Draw(im)
def head(title,page):
 text(80,74,'AmpCat',49,navy,1);text(284,74,'4L-G    /    MECHANICAL STUDY    ·    36 mm PCB',25,accent,1)
 text(2120,74,page,26,gray,1,'rm');ln([(80,122),(2120,122)])
 text(80,200,title,52,navy,1)
def end(s,y):
 ln([(80,y),(2120,y)]);text(80,y+53,s,26,gray);text(2120,y+53,'CONCEPT     /     mm',24,accent,1,'rm')
def put(n,x,y,w,shadow=False):
 p=Image.open(n+'.png');p=p.resize((w,round(p.height*w/p.width)),Image.Resampling.LANCZOS)
 if shadow:
  for a,dy,r in [(.22,35,41),(.16,20,20)]:
   m=p.getchannel('A').filter(ImageFilter.GaussianBlur(r)).point(lambda v:v*a)
   im.paste('#25313e',(x,y+dy,x+p.width,y+dy+p.height),m)
 im.paste(p,(x,y),p)
def save(n):
 im.save('out/'+n+'.png');i=im.copy();i.thumbnail((940,820));i.save(n+'s.jpg',quality=92)
def badge(x,y,n):
 d.ellipse((x-26,y-26,x+26,y+26),fill=accent,outline='white',width=3);text(x,y,str(n),28,'white',True,'mm')
def dim(x1,x2,y,y0,s):
 for x,u in [(x1,1),(x2,-1)]:
  ln([(x,y0),(x,y+(-11 if y<y0 else 11))],gray)
  d.polygon([(x,y),(x+u*16,y-6),(x+u*16,y+6)],gray)
 ln([(x1,y),(x2,y)],gray)
 text((x1+x2)/2,y-25,s,26,navy,1,'mm')
def vdim(x,a,b,x0,s):
 for y,u in [(a,1),(b,-1)]:
  ln([(x0,y),(x+11,y)],gray);d.polygon([(x,y),(x-6,y+u*16),(x+6,y+u*16)],gray)
 ln([(x,a),(x,b)],gray);text(x+15,(a+b)/2,s,26,navy,1)
# Hero, floor shadow follows the actual unibody model's underside
canvas(2100,1390)
y,x=np.mgrid[:1390,:2100];bg=230+16*np.exp(-((x-540)**2+(y-110)**2)/1500000.)-8*y/1390
im=Image.fromarray(np.stack([bg,bg+3,bg+6],-1).astype('uint8'));d=ImageDraw.Draw(im)
def xy(x,y,z):
 a=-4*math.pi/5;e=33*math.pi/180;return (1022+2020/55*(math.cos(a)*(x-13.4)+math.sin(a)*(y-6.5)),735-2020/55*(-math.sin(a)*math.sin(e)*(x-13.4)+math.cos(a)*math.sin(e)*(y-6.5)+math.cos(e)*(z-.2)))
for dd,blur,amt in [(0,13,95),(29,41,65),(75,83,48)]:
 m=Image.new('L',im.size);t=ImageDraw.Draw(m)
 for x1,x2,y1,y2,alpha in [(-3.95,36.65,1,12,amt),(-10.5,-3.95,2.5,10.5,amt*.35)]:
  t.polygon([(x+dd,y+dd*.5)for x,y in [xy(X,Y,-2.8) for X,Y in [(x1,y1),(x1,y2),(x2,y2),(x2,y1)]]],int(alpha))
 im.paste('#182739',(0,0,*im.size),m.filter(ImageFilter.GaussianBlur(blur)))
put('hero',12,88,2020)
text(94,103,'AmpCat',77,navy,True);text(410,111,'4L-G',36,accent,1)
text(97,182,'单色激光雕刻    /    跃起追光',32,gray)
text(2002,1287,'40.6 × 14.5 × 5.8 mm',46,navy,True,'rm');text(2002,1343,'铝壳外形，含公头总长 47.30 mm',25,gray,False,'rm')
save('01-Exterior')

canvas(2200,1800);head('整机装配与拆分','02     /     EXPLODED VIEW')
X,Y,W=32,240,1220
put('newex',X,Y,W)
p=W/640
for i,(a,b,dx,dy) in enumerate([(364,159,74,-49),(205,252,-70,6),(370,355,62,-43),(108,390,-54,37),(291,487,54,41),(391,601,91,39)],1):
 x=X+a*p;y=Y+b*p;xx=x+dx*p;yy=y+dy*p
 ln([(x,y),(xx,yy)],accent,3);d.ellipse((x-6,y-6,x+6,y+6),accent);badge(xx,yy,i)
for i,(t,a,b) in enumerate([
('铝合金上盖','6061 铝合金，40.6 × 14.5，主顶壁 0.80。','前端内铣阶梯抱持腔与 1.00 前唇，限制公头位移。'),
('圆形导光件','从内侧装入 Ø2.50 孔，法兰贴合内壁防脱。','端面磨砂，爪尖距孔边约 1.84。'),
('上侧软垫 × 2','贴在 U2 和 Q2 顶部，装配高度暂取 1.00。','选低硬度绝缘材料，辅助定位与缓冲。'),
('4L-G 板组件','36 × 13 × 0.8 四层板，含舌片长 36.875。','背面 1.54 间距烧录触点，合壳前完成烧录。'),
('下侧软垫与接缝胶','U1、Q1 下方软垫装配高度暂取 0.80。','两侧胶层按 0.06 预留，治具压合定位。'),
('铝合金底壳','平底主腔，底壁 0.80，侧壁 0.59。','底部不另开孔，试装时先用垫片定位。')],1):
 y=310+(i-1)*215;badge(1360,y,i);text(1407,y,t,37,navy,1);text(1407,y+56,a,27,gray);text(1407,y+100,b,27,gray)
 if i!=6:ln([(1407,y+152),(2118,y+152)])
end('建议装配顺序    底壳与下垫 → 板组件（公头底座落入前端阶梯槽） → 导光柱与上垫 → 试合与光学校验 → 点胶压合上下壳',1690)
save('02-Assembly')

canvas(2200,1830);head('外形尺寸与接口位置','03     /     ENVELOPE')
put('top',55,321,1330)
def xx(x):return 720-(x-13)*1330/50
dim(xx(36.65),xx(-3.95),301,409,'40.60')
vdim(1390,409,795,1050,'14.50')
dim(xx(-3.95),xx(-10.65),931,708,'6.70')
dim(xx(36.65),xx(-3.95),931,795,'40.60')
put('side',55,962,1330)
dim(xx(36.65),xx(-10.65),1326,1198,'47.30')
vdim(1390,1043,1198,1050,'5.80')
put('rear',1445,265,706)
put('end',1448,865,687)
text(1790,787,'母座端视角',31,gray,1,'mm');text(1790,1286,'母座端正视',31,gray,1,'mm')
ln([(80,1405),(2120,1405)])
for i,(t,q,s) in enumerate([('40.60 mm','一体铝壳主体','前端内置阶梯腔，沿用 V1.2-B 的公头结构。'),('6.70 mm','公头标准外露量','按实物复核插合深度和邻口线缆间隙。'),('47.30 mm','含插头的整机总长','壳体加长 7.00，宽度和厚度保持不变。')]):
 x=86+i*690;text(x,1477,t,46,accent,1);text(x,1550,q,34,navy,1);text(x,1616,s,27,gray)
end('以 4L-G 的 EDA 原点为基准。一体铝壳沿 X 从 −3.95 到 36.65，沿 Y 从 −0.75 到 13.75，沿 Z 从 −2.80 到 +3.00。',1720)
save('03-Dimensions')

canvas(2200,1730);head('剖面与试装间隙','04     /     FIT REVIEW')
text(2120,204,'公头在左    Y = 6.72 mm',30,gray,False,'rm')
put('section',58,238,2084)
for x,y,t in [(260,425,'外露舌管 6.70'),(508,398,'公头阶梯腔'),(1080,360,'上盖主壁 0.80'),(1575,357,'圆形导光件'),(1910,390,'下沉式母座')]:
 text(x,290,t,28,accent,1,'mm');ln([(x,317),(x,y)],accent,3)
for x,y,t in [(418,532,'前唇厚 1.00'),(823,490,'板厚 0.80'),(1230,596,'底壁 0.80'),(1590,573,'下侧绝缘'),(1910,552,'母座口内退 0.65')]:
 ln([(x,y),(x,660)],accent,3);text(x,694,t,28,accent,1,'mm')
ln([(80,756),(2120,756)])
text(80,827,'先验证导光件和触点位置，再粘合上下壳',41,accent,1)
for i,(name,label,desc) in enumerate([('t1','上侧   LED1 与导光孔同轴','中心 X 24.40、Y 6.72，发光面至导光件约 0.43 mm。'),('t2','下侧   烧录触点保留 1.54 mm 间距','由左至右为 NRST、GND、SWDIO、SWCLK。')]):
 xx=80+1055*i
 put(name,xx,895,880)
 text(xx,1485,label,34,navy,1);text(xx,1550,desc,28,gray)
end('简化包络复核    J1 至铝壳约 0.155，J2 顶部约 0.24，底面四颗高器件至底壳约 0.15。需用实物核对公差。',1620)
save('04-Section')
canvas(2100,1390);put('plug',0,0,2100,True)
text(94,103,'AmpCat',73,navy,True);text(410,111,'4L-G',36,accent,1)
text(97,186,'J1    /    公头端视角',32,gray)
text(1996,1284,'外露长度 6.70 mm',39,navy,True,'rm')
save('05-Left-Port')
