#include <cmath>
#include <cstdio>
#include <algorithm>
#include <thread>
#include <vector>
#include <atomic>
using namespace std;
struct V{float x,y,z;float& operator[](int i){return (&x)[i];}
V operator+(V v)const{return {x+v.x,y+v.y,z+v.z};}V operator-(V v)const{return {x-v.x,y-v.y,z-v.z};}
V operator*(float a)const{return {x*a,y*a,z*a};}V operator*(V a)const{return {x*a.x,y*a.y,z*a.z};}
float dot(V b)const{return x*b.x+y*b.y+z*b.z;}
V cross(V v)const{return {y*v.z-z*v.y,z*v.x-x*v.z,x*v.y-y*v.x};}
V norm()const{return *this*(1.f/sqrtf(dot(*this)+1e-25f));}};
struct Tri{V a,b,c,n,u,v;float m,g,id;}; vector<Tri>T;
struct Node{V lo,hi;int i,j,a,b;};Node B[250000];int nb;
int tree(int i,int j){
 int k=nb++;auto &o=B[k];o.lo={1e6,1e6,1e6};o.hi=o.lo*(-1);
 for(int l=i;l<j;l++)for(V v:{T[l].a,T[l].b,T[l].c})for(int a=0;a<3;a++){o.lo[a]=min(o.lo[a],v[a]);o.hi[a]=max(o.hi[a],v[a]);}
 o.i=i;o.j=j;if(j-i<=5)return k;V d=o.hi-o.lo;int a=d.x>d.y?0:1;if(d.z>d[a])a=2;
 int h=(i+j)/2;nth_element(T.begin()+i,T.begin()+h,T.begin()+j,[a](Tri &l,Tri&r){return (l.a+l.b+l.c)[a]<(r.a+r.b+r.c)[a];});
 o.a=tree(i,h);o.b=tree(h,j);return k;
}
struct Hit{float t;int i;float u,v;};
Hit trace(V p,V d,float far=200){
 V iv={1/(d.x+1e-18f),1/(d.y+1e-18f),1/(d.z+1e-18f)};
 int st[64],j=1;st[0]=0;Hit h{far,-1};
 while(j){
 auto &o=B[st[--j]];V a=(o.lo-p)*iv,b=(o.hi-p)*iv;
 float l=max(max(min(a.x,b.x),min(a.y,b.y)),max(min(a.z,b.z),.0001f));
 float r=min(min(max(a.x,b.x),max(a.y,b.y)),min(max(a.z,b.z),h.t));
 if(l>r+.00001f)continue;
 if(o.a){st[j++]=o.a;st[j++]=o.b;continue;}
 for(int z=o.i;z<o.j;z++){
 auto &q=T[z];V e=q.b-q.a,f=q.c-q.a,s=p-q.a,w=d.cross(f);float det=e.dot(w);if(fabs(det)<1e-11)continue;
 float u=s.dot(w)/det;if(u<0||u>1)continue;V k=s.cross(e);float v=k.dot(d)/det;if(v<0||u+v>1)continue;
 float t=f.dot(k)/det;if(t>.0001&&t<h.t)h={t,z,u,v};
 }}return h;}
thread_local unsigned rng=1329;
float rand1(){rng^=rng<<13;rng^=rng>>17;rng^=rng<<5;return rng*2.32830644e-10f;}
V randv(){float a=rand1()*6.283185f,z=rand1()*2-1,r=sqrtf(1-z*z);return {r*cosf(a),r*sinf(a),z};}
V color[]={{203,208,216},{180,185,190},{197,199,202},{25,78,71},{35,38,44},{224,224,216},{83,88,95},{187,232,246},{230,174,75},{169,175,179},{191,142,91},{116,244,252},{116,169,180}};
unsigned char tex[1450][4060][4];
int mode,L;
float sq(float a){return a*a;}
V shade(V p,V d){
 if(mode==6)p.y=6.72;Hit h=trace(p,d);if(h.i<0)return {-1,-1,-1};
 auto &q=T[h.i];int m=q.m;V n=(q.n*(1-h.u-h.v)+q.u*h.u+q.v*h.v).norm();
 if(mode==6&&n.dot(d)>0)return (m==0?V{80,113,139}:m==3?V{22,109,91}:m==7?V{57,197,207}:m==2?V{81,85,93}:color[m])*(fmodf(p.x+p.z+50,.38f)<.06f?.78f:1.f);if(n.dot(d)>0)n=n*(-1);V x=p+d*h.t;
 float occ=0;
 for(int j=0;j<L;j++){
 V dir=(n+randv()).norm();
 float v=trace(x+n*.002f,dir,5).t;
 occ+=1/(1+v*1.3f)-.1333f;}
 float ao=1-min(.80f,occ/L*1.18f);
 float nz=n.z,ed=1+min(0.f,n.dot(d));
 V r=d-n*(2*d.dot(n));
 float z=r.z+.14f*r.x+.12f*r.y;
 float a=0.74+.23*nz-.065*n.x-.05*n.y+.14*sq(ed);
 if(m==0||m==2||m==9){
 float steel=.73+.14*nz-.045*n.x-.025*n.y+.27*expf(-sq((z-.56)/.29))-.25*expf(-sq((z+.34)/.22))+.24*expf(-sq((z+.82)/.17))+.26*sq(ed)+.072*cosf(x.x*.15+x.y*.11-1);
 if(m==2||m==9)steel=(steel-.77)*1.7+.72+.23*expf(-sq((r.x+.56)/.15));
 a=steel+(.032*(rand1()+rand1()-1));}
 V c=color[m]*a;
 if(m==4||m==3)c=c+V{11,12,14}*sq(ed);
 if(mode==3&&q.id)c=q.id==1?V{239,78,38}:V{255,197,50};
 if((m==0&&q.g==3||m==7)&&nz>.98&&x.z>2.91){
 int u=(36.65-x.x)*100,v=(x.y+.75)*100;
 if(u>=0&&u<4060&&v>=0&&v<1450){
 auto b=tex[v][u];float f=b[3]/255.f;if(f)c=c*(1-f)+V{float(b[0]),float(b[1]),float(b[2])}*f;
 if(m==7&&b[1]>225)ao=1;
 }}
 if(m==11||m==7&&q.g==2&&mode==1)c=color[m]; if(mode==0&&m==0&&x.z>2.98f){float f=.28f*expf(-.4f*(sq(x.x-24.4f)+sq(x.y-6.72f)));c=c+V{0,97,89}*f;}
 return c*ao;}
int main(int argc,char**s){
 mode=atoi(s[1]);int w=atoi(s[2]),h=atoi(s[3]);float az=atof(s[4])*.017453293,el=atof(s[5])*.017453293,scale=w/atof(s[6]);L=atoi(s[7]);
 V ctr{float(atof(s[8])),float(atof(s[9])),float(atof(s[10]))};
 auto f=fopen("tri","rb");Tri t;while(fread(&t,sizeof t,1,f)){
 int g=t.g;if((mode==3||mode==4)&&g!=0)continue;
 if(mode==5&&g>0&&g!=4)continue;
 if(mode==1){V k={g==4?-4.f:0,0,g==3?20.f:g==2?10.f:g==1?4.5f:g==-1?-6.f:g==-2?-9.f:g==-3?-13.f:0.f};
 t.a=t.a+k;t.b=t.b+k;t.c=t.c+k;}
 T.push_back(t);}fprintf(stderr,"read %lu\n",T.size());tree(0,T.size());fprintf(stderr,"tree\n");fread(tex,sizeof(tex),1,fopen("map","rb"));
 fprintf(stderr,"loaded\n");V view{sin(az)*cos(el),-cos(az)*cos(el),sin(el)},rt{cos(az),sin(az),0},up=view.cross(rt);
 vector<unsigned char> img(w*h*4);atomic<int> rows{0};vector<thread> ts;
 for(int i=0;i<8;i++)ts.emplace_back([&](){
 for(;;){int y=rows++;if(y>=h)break;rng=y+5432;
 for(int x=0;x<w;x++){
 V p=ctr+view*80+rt*((x+.5-w*.5)/scale)+up*((h*.5-y-.5)/scale);
 V a=shade(p,view*(-1));
 if(a.x>=0){int ix=4*(y*w+x);for(int k=0;k<3;k++)img[ix+k]=clamp(int(a[k]),0,255);img[ix+3]=255;}
 }}});
 for(auto &tt:ts)tt.join();fwrite(img.data(),1,img.size(),stdout);}
