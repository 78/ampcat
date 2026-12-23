import json,math
ink=0x182c3b;blue=0x006777;g=0x59717c;light=0xb8cbce
def tx(x,y,s,size=3,c=ink,an=0):D.append(['text',c,x,y,size,s,an])
def path(p,c=ink,w=.33,fill=False):D.append(['fill' if fill else 'line',c,w,p])
def line(x,y,u,v,c=ink,w=.25):path([['M',x,y],['L',u,v]],c,w)
def arr(x,y,d=1,vert=False):
 dx,dy=(0,1) if vert else (1,0)
 path([['M',x,y]]+[['L',x+2.1*d*dx+j*dy,y+2.1*d*dy+j*dx]for j in (-.42,.42)],blue,.12,True)
def dh(x,X,y,y0,s,dir=-1):
 line(x,y,X,y,blue,.17)
 for j,k in [(x,1),(X,-1)]:line(j,y0,j,y+dir*1.5,blue,.14);arr(j,y,k)
 tx((x+X)/2,y-2.25,s,2.7,blue,.5)
def dv(x,y,Y,x0,s):
 line(x,y,x,Y,blue,.17);dr=1 if x>x0 else -1
 for j,k in [(y,1),(Y,-1)]:line(x0,j,x+1.4*dr,j,blue,.14);arr(x,j,k,1)
 tx(x+dr*1.55,(y+Y)/2,s,2.65,blue,0 if dr>0 else 1)
def section(cx,y,total,slot,depth,rad,th,sub=''):
 h=th*5;L=total*2.5;w=slot*2.5;d=depth*5;r=rad*5;K=.55228475
 p=[['M',cx-L,y],['L',cx-w,y],['L',cx-w,y+d-r],['B',cx-w,y+d-r+K*r,cx-w+r-K*r,y+d,cx-w+r,y+d],['L',cx+w-r,y+d],['B',cx+w-r+K*r,y+d,cx+w,y+d-r+K*r,cx+w,y+d-r],['L',cx+w,y],['L',cx+L,y],['L',cx+L,y+h-5],['B',cx+L,y+h-5+K*5,cx+L-5+K*5,y+h,cx+L-5,y+h],['L',cx-L+5,y+h],['B',cx-L+5-K*5,y+h,cx-L,y+h-5+K*5,cx-L,y+h-5],['L',cx-L,y]]
 path(p,0xe4edef,.2,True);path(p)
 dh(cx-w,cx+w,y-5,y,'%.2f'%slot)
 dv(cx+L+4,y,y+h,cx+L,'%.2f'%th)
 tx(cx,y+h+4.6,'口深 %.3f  R%.2f'%(depth,rad)+('  ('+sub+')' if sub else ''),2.45,blue,.5)
for top in [True,False]:
 D=[];k='AC4G-01-Top' if top else 'AC4G-02-Base'
 name='上盖' if top else '底壳'
 height=2.97 if top else 2.77
 tx(11,12,'AmpCat   /   4L-G     '+name+'    '+k,5.6);tx(286,12,'CNC 首样    /    mm    /    主视 4:1    端视 5:1     A4',3.4,blue,1)
 line(10,19,287,19,blue,.55)
 tx(12,26,'内腔视图    合缝面朝向观察者，J1 一体阶梯抱持腔在左    ·    两端接口槽沿宽度居中',3.2)
 x,y=22,52;X,Y=x+162.4,y+58;cy=y+29
 # J1 lip and relief, inner view 4:1
 he=4*8.56*.5;hc=4*8.84*.5;hr=4*9.6*.5
 for j,sg in [(y,1),(Y,-1)]:
  te=cy-he*sg;tc=cy-hc*sg;tr=cy-hr*sg;v=j+sg*2.36;r=2.20
  line(x,j,x,te);line(x,te,x+4,te);line(x+4,te,x+4,tc);line(x+4,tc,x+13.8,tc)
  path([['M',x+13.8,tc],['L',x+13.8,v+r*sg],['B',x+13.8,v+.447715*r*sg,x+13.8+.447715*r,v,x+13.8+r,v]])
  line(X,j,X,tr);line(X,tr,X-2,tr)
  path([['M',X-2,tr],['L',X-2,v+r*sg],['B',X-2,v+.447715*r*sg,X-2.5-.447715*r,v,X-2.5-r,v]])
  line(x,j,X,j,ink,.33)
  line(x+16,v,X-4.2,v,ink,.33)
 line(x+4,cy-he,x+4,cy+he,g,.18);line(x+13.8,cy-hc,x+13.8,cy+hc,g,.18)
 if not top:line(X-2,cy-hr,X-2,cy+hr,g,.18)
 dh(x,X,y-13,y-.5,'40.60');dv(x-5.5,y,Y,x-1,'14.50')
 dh(x+13.8,X-2,Y+9,Y-2,'36.65   主内腔',1)
 dh(x,x+13.8,Y+9,Y-2,'3.45',1)
 dv(X+5.5,y+2.36,Y-2.36,X-2,'13.32')
 tx(27,81,'J1',2.6,g);tx(174,81,'J2',3,g)
 if top:
  u,v=x+28.35*4,y+7.47*4
  path([['O',u,v,5]]);line(u-9,v,u+9,v,g,.15);line(u,v-9,u,v+9,g,.15)
  dh(x,u,y-5,y,'28.35');line(u,y,u,v-10,blue,.14)
  dv(163,y,v,u+9,'7.47');line(u-3.54,v+3.54,u-11,v+11,blue,.20)
  tx(u-12,v+11,'Ø2.50 通孔',2.85,blue,1)
 else:tx(112,83,'主腔平底无孔（单深度） + 前端公头阶梯抱持槽',3.2,blue,.5)
 tx(205,26,'J1    公头前端面',3.2)
 section(245,43,14.5,8.56,1.330,1.35,height,'内阶梯 8.84×%.2f'%(1.95 if top else 1.93))
 tx(205,82,'J2    沉板母座端面',3.2)
 section(245,99,14.5,9.60,2.17 if top else 1.47,.82,height)
 tx(12,128,'J1 阶梯段长 2.45，前唇厚 1.00。主腔与阶梯交界详见 STEP。',2.8,g)
 tx(204,128,'端视图均以合缝面朝上，槽深从该面量取。',2.6,g)
 line(10,136,287,136,g)
 tx(12,143,'加工与验收要求',3.65,blue)
 tx(157,143,'关键尺寸    /    表面处理后',3.65,blue)
 L=['01   6061-T6 铝合金，细喷砂、本色哑银阳极。','02   外观及合缝面无夹痕。仅上盖外侧按另附图稿激光打标。','03   清除毛刺，锐边轻去毛刺 ≤ 0.05。保留合缝平面。','04   未标曲面、阶梯腔及开口过渡依同名 STEP。不得等比缩放。']
 R=['主腔深 %.2f（壁厚 0.80），J1 阶梯腔宽 8.84 深 %.2f，前壁 1.00。'%(2.17 if top else 1.97,1.95 if top else 1.93),'型腔平面内角 R0.55，主腔底 R0.40，外侧长边 R1.00。','目标公差 ±0.05，合缝面平面度 ≤ 0.05。首件请测量回报。','侧壁 0.59，J2 端壁 0.50。薄壁装夹及变形请先评估。']
 for i,(a,b) in enumerate(zip(L,R)):
  tx(12,152+7.25*i,a,3.0);tx(157,152+7.25*i,b,3.0)
 line(10,181,287,181,blue,.5)
 tx(12,189,'配套件   '+('AC4G-02-Base'if top else 'AC4G-01-Top'),3.3)
 tx(12,197,'合缝预留 0.06 胶层，单件高度已扣除半胶厚。',2.85,g)
 tx(158,189,'AC4G     /     '+name+'    •    机加工单件',3.3)
 tx(158,197,'尺寸单位 mm，图形为示意，禁止按图量取。',2.85,g)
 tx(286,193,'1 / 1',3,blue,1)
 json.dump(D,open(k+'.json','w'))
