// ============================================================================
//  Finds the things people zoom in on: people, vehicles, objects and writing.
//  Used only while compressing. Tiny neural-network runner + two small networks.
// ============================================================================
#include "net.h"
struct Map{ int c=0,h=0,w=0; vector<float> d; void init(int C,int H,int W){c=C;h=H;w=W;d.assign((size_t)C*H*W,0.f);} float*ch(int i){return &d[(size_t)i*h*w];} const float*ch(int i)const{return &d[(size_t)i*h*w];} };
struct Net{ const int(*ops)[10]; int nOps,nT; const int*outs; int nOut; vector<vector<float>> W; vector<vector<float>> B;
    Net(const int(*o)[10],int no,int nt,const int*ou,int nou,const unsigned long long*w,const float*f):ops(o),nOps(no),nT(nt),outs(ou),nOut(nou){
        size_t p=0; const float*q=f; for(int i=0;i<no;i++){ if(o[i][0]>1)continue; int C=o[i][4],k=o[i][5],gi=o[i][9]/o[i][8]; vector<float> v((size_t)C*gi*k*k),b(C); for(int c=0;c<C;c++){ float s=*q++; b[c]=*q++; for(int j=0;j<gi*k*k;j++,p++) v[(size_t)c*gi*k*k+j]=s*(float)(signed char)(w[p/8]>>(8*(p%8))&255); } W.push_back(move(v)); B.push_back(move(b)); } } };
INL void axpyB(float*__restrict o,const float*i,float w,int n){ for(int x=0;x<n;x++) o[x]+=w*i[x]; }
// Four outputs at a time for P neighbouring pixels: inputs were packed side by side, so everything stays in registers.
template<class V> INL void kern4(const float*__restrict x,const float*__restrict w,int gi,const float*b,float*const*o){
#ifdef __clang__
#pragma clang fp contract(fast)      // phones: multiply and add in one step
#endif
    const int L=sizeof(V)/4; V a[4][2]; for(int c=0;c<4;c++)a[c][0]=a[c][1]=V{}+b[c];
    for(int i=0;i<gi;i++,x+=2*L,w+=4){ V p=ld<V>(x),q=ld<V>(x+L); a[0][0]+=p*w[0];a[0][1]+=q*w[0];a[1][0]+=p*w[1];a[1][1]+=q*w[1];a[2][0]+=p*w[2];a[2][1]+=q*w[2];a[3][0]+=p*w[3];a[3][1]+=q*w[3]; }
    for(int c=0;c<4;c++){ st<V>(o[c],a[c][0]); st<V>(o[c]+L,a[c][1]); } }
template<class V> INL void fullConv(const Map&in,Map&o,const float*w,const float*b,int k,int s,int p,int y0,int y1){   // every input feeds every output
    const int P=2*sizeof(V)/4,gi=in.c,go=o.c,K=gi*k*k; vector<float> pk((size_t)K*P),wp((size_t)(go+3)/4*4*K,0.f); vector<float> bb((go+3)/4*4,0.f); for(int c=0;c<go;c++){ bb[c]=b[c]; float*z=&wp[(size_t)(c/4)*4*K+c%4]; const float*v=w+(size_t)c*K; for(int i=0;i<K;i++)z[4*i]=v[i]; }
    const bool flat=k==1&&s==1; const int W=flat?(y1-y0)*o.w:o.w; float tmp[4][16];
    for(int y=flat?0:y0;y<(flat?1:y1);y++) for(int x=0;x<W;x+=P){ const int m=min(P,W-x); float*d=pk.data();
        if(flat){ const size_t at=(size_t)y0*in.w+x; for(int i=0;i<gi;i++,d+=P){ const float*q=in.ch(i)+at; if(m==P)memcpy(d,q,sizeof(float)*P); else for(int e=0;e<P;e++)d[e]=e<m?q[e]:0; } }
        else for(int i=0;i<gi;i++)for(int ky=0;ky<k;ky++){ const int Y=y*s-p+ky; const float*q=Y>=0&&Y<in.h?in.ch(i)+(size_t)Y*in.w:nullptr; for(int kx=0;kx<k;kx++,d+=P) for(int e=0;e<P;e++){ const int X=(x+e)*s-p+kx; d[e]=q&&e<m&&X>=0&&X<in.w?q[X]:0; } }
        const size_t oa=(size_t)(flat?y0:y)*o.w+x; for(int c=0;c<go;c+=4){ float*r[4]; const bool whole=m==P&&c+4<=go; for(int e=0;e<4;e++)r[e]=whole?o.ch(c+e)+oa:tmp[e]; kern4<V>(pk.data(),&wp[(size_t)c*K],K,&bb[c],r); if(!whole)for(int e=0;e<4&&c+e<go;e++)memcpy(o.ch(c+e)+oa,tmp[e],sizeof(float)*m); } }
}
INL void convB(const Map&in,Map&o,const float*w,const float*b,int k,int s,int p,int g,int c0,int c1){            // grouped: outputs c0..c1
    int gi=in.c/g,go=o.c/g; const size_t n=(size_t)o.h*o.w;
    for(int c=c0;c<c1;c++){ float*z=o.ch(c); for(size_t i=0;i<n;i++)z[i]=b[c]; }
    for(int c=c0;c<c1;c++) for(int i=0;i<gi;i++){ const float*q=in.ch(c/go*gi+i),*v=w+((size_t)c*gi+i)*k*k; float*z=o.ch(c);
        for(int y=0;y<o.h;y++){ float*__restrict r=z+(size_t)y*o.w; for(int ky=0;ky<k;ky++){ int Y=y*s-p+ky; if(Y<0||Y>=in.h)continue; const float*l=q+(size_t)Y*in.w; if(k==3&&s==1&&p==1&&in.w>2){ const float*f=v+ky*3; const int n=in.w; r[0]+=f[1]*l[0]+f[2]*l[1]; for(int x=1;x<n-1;x++) r[x]+=f[0]*l[x-1]+f[1]*l[x]+f[2]*l[x+1]; r[n-1]+=f[0]*l[n-2]+f[1]*l[n-1]; continue; } for(int kx=0;kx<k;kx++){ float f=v[ky*k+kx]; int off=kx-p; if(off>=in.w)continue; int x0=off<0?(-off+s-1)/s:0, x1=min(o.w,(in.w-1-off)/s+1); if(x1<=x0)continue; if(s==1) axpyB(r+x0,l+x0+off,f,x1-x0); else for(int x=x0;x<x1;x++) r[x]+=f*l[x*s+off]; } } } }
}
AVX static void convA(const Map&i,Map&o,const float*w,const float*b,int k,int s,int p,int g,int a,int e){ if(g==1)fullConv<V8>(i,o,w,b,k,s,p,a,e); else convB(i,o,w,b,k,s,p,g,a,e); }
static void convS(const Map&i,Map&o,const float*w,const float*b,int k,int s,int p,int g,int a,int e){ if(g==1)fullConv<V4>(i,o,w,b,k,s,p,a,e); else convB(i,o,w,b,k,s,p,g,a,e); }
static void conv(const Map&i,Map&o,const float*w,const float*b,int k,int s,int p,int g){ const int n=g==1?o.h:o.c; parFor(n,g==1?max(4,(n+15)/16):max(4,(n+15)/16),[&](int a,int e){ (g_avx?convA:convS)(i,o,w,b,k,s,p,g,a,e); }); }
// fast exp, good to about 1e-6; plain arithmetic so every CPU gives the same answer
INL float fexp(float x){ x=x<-60?-60:x>60?60:x; float n=(float)(int)(x*1.44269504f+(x<0?-.5f:.5f)); float r=x-n*0.693359375f+n*2.12194440e-4f; float y=1+r*(1+r*(.5f+r*(.16666667f+r*(.041666667f+r*.0083333333f)))); union{int i;float f;}u; u.i=((int)n+127)<<23; return y*u.f; }
static inline float sigm(float x){ return 1/(1+fexp(-x)); }
INL V4 pick(I4 m,V4 a,V4 b){ return (V4)((m&(I4)a)|(~m&(I4)b)); }
static void sigmAll(float*p,size_t n,bool times){       // same formula, four at a time
    size_t i=0; const V4 lo=V4{}-60,hi=V4{}+60,z=V4{}; for(;i+4<=n;i+=4){ V4 v=ld<V4>(p+i),x=-v; x=pick(x<lo,lo,x); x=pick(x>hi,hi,x); I4 k=__builtin_convertvector(x*1.44269504f+pick(x<z,z-.5f,z+.5f),I4); V4 f=__builtin_convertvector(k,V4); V4 r=x-f*0.693359375f+f*2.12194440e-4f; V4 y=1+r*(1+r*(.5f+r*(.16666667f+r*(.041666667f+r*.0083333333f)))); y*=(V4)((k+127)<<23); y=1/(1+y); st<V4>(p+i,times?v*y:y); }
    for(;i<n;i++){ float y=sigm(p[i]); p[i]=times?p[i]*y:y; } }
static vector<Map> runNet(const Net&N,Map&&input){
    vector<Map> t(N.nT); vector<int> last(N.nT,0); for(int i=0;i<N.nOps;i++){ last[N.ops[i][2]]=i; if(N.ops[i][3]>=0)last[N.ops[i][3]]=i; } for(int i=0;i<N.nOut;i++)last[N.outs[i]]=1<<30;
    t[0]=move(input); int wi=0;
    for(int n=0;n<N.nOps;n++){ const int*o=N.ops[n]; const Map&a=t[o[2]]; Map&r=t[o[1]]; const Map*b=o[3]>=0?&t[o[3]]:nullptr;
        switch(o[0]){
        case 0:{ int k=o[5],s=o[6],p=o[7]; r.init(o[4],(a.h+2*p-k)/s+1,(a.w+2*p-k)/s+1); conv(a,r,N.W[wi].data(),N.B[wi].data(),k,s,p,o[8]); wi++; break; }
        case 1:{ r.init(o[4],a.h*2,a.w*2); const float*w=N.W[wi].data(); for(int c=0;c<r.c;c++){ float*z=r.ch(c); for(auto e=z+(size_t)r.h*r.w,q=z;q<e;q++)*q=N.B[wi][c]; for(int i=0;i<a.c;i++){ const float*q=a.ch(i),*v=w+((size_t)c*a.c+i)*4; for(int y=0;y<a.h;y++)for(int x=0;x<a.w;x++){ float f=q[(size_t)y*a.w+x]; float*u=z+(size_t)2*y*r.w+2*x; u[0]+=f*v[0];u[1]+=f*v[1];u[r.w]+=f*v[2];u[r.w+1]+=f*v[3]; } } } wi++; break; }
        case 2: r=a; for(auto&v:r.d)v=v>0?v:0; break;
        case 3: r=a; for(auto&v:r.d)v=v*min(1.f,max(0.f,v/6+.5f)); break;
        case 4: r=a; for(auto&v:r.d)v=min(1.f,max(0.f,v*(o[4]*1e-6f)+o[5]*1e-6f)); break;
        case 5: r=a; sigmAll(r.d.data(),r.d.size(),false); break;
        case 6: r=a; sigmAll(r.d.data(),r.d.size(),true); break;
        case 7: r=a; for(int c=0;c<r.c;c++){ float*z=r.ch(c); size_t m=(size_t)r.h*r.w; const float*q=b->ch(c); if(b->h*b->w==1) for(size_t i=0;i<m;i++)z[i]+=q[0]; else for(size_t i=0;i<m;i++)z[i]+=q[i]; } break;
        case 8:{ const Map*x=&a,*y=b; if(x->h*x->w<y->h*y->w)swap(x,y); r=*x; for(int c=0;c<r.c;c++){ float*z=r.ch(c); size_t m=(size_t)r.h*r.w; const float*q=y->ch(c); if(y->h*y->w==1) for(size_t i=0;i<m;i++)z[i]*=q[0]; else for(size_t i=0;i<m;i++)z[i]*=q[i]; } break; }
        case 9: r.c=a.c+b->c;r.h=a.h;r.w=a.w; r.d=a.d; r.d.insert(r.d.end(),b->d.begin(),b->d.end()); break;
        case 10:{ int s=o[4]; r.init(a.c,a.h*s,a.w*s); for(int c=0;c<r.c;c++){ float*z=r.ch(c); const float*q=a.ch(c); for(int y=0;y<r.h;y++)for(int x=0;x<r.w;x++)*z++=q[(size_t)(y/s)*a.w+x/s]; } break; }
        case 11:{ int k=o[4]/2; Map h; h.init(a.c,a.h,a.w); r.init(a.c,a.h,a.w); for(int c=0;c<a.c;c++){ const float*q=a.ch(c); float*u=h.ch(c),*z=r.ch(c); for(int y=0;y<a.h;y++)for(int x=0;x<a.w;x++){ float m=-1e30f; for(int i=max(0,x-k);i<=min(a.w-1,x+k);i++)m=max(m,q[(size_t)y*a.w+i]); u[(size_t)y*a.w+x]=m; } for(int y=0;y<a.h;y++)for(int x=0;x<a.w;x++){ float m=-1e30f; for(int i=max(0,y-k);i<=min(a.h-1,y+k);i++)m=max(m,u[(size_t)i*a.w+x]); z[(size_t)y*a.w+x]=m; } } break; }
        case 12: r.init(a.c,1,1); for(int c=0;c<a.c;c++){ float s=0; const float*q=a.ch(c); size_t m=(size_t)a.h*a.w; for(size_t i=0;i<m;i++)s+=q[i]; r.d[c]=s/m; } break;
        }
        for(int k=2;k<4;k++) if(o[k]>=0&&last[o[k]]==n) t[o[k]]=Map();
    }
    vector<Map> out; for(int i=0;i<N.nOut;i++)out.push_back(move(t[N.outs[i]])); return out;
}
// area-average resize of a window of the picture (rgb bytes) to w x h, as BGR floats
static void shrink(const u8*rgb,int W,int H,int x0,int y0,int sw,int sh,int w,int h,Map&o){
    (void)H; for(int y=0;y<h;y++){ int a=y0+(int)((i64)y*sh/h),b=max(a+1,y0+(int)((i64)(y+1)*sh/h)); for(int x=0;x<w;x++){ int c=x0+(int)((i64)x*sw/w),d=max(c+1,x0+(int)((i64)(x+1)*sw/w)); int s[3]={0}; for(int i=a;i<b;i++)for(int j=c;j<d;j++){ const u8*p=rgb+3*((size_t)i*W+j); s[0]+=p[0];s[1]+=p[1];s[2]+=p[2]; } float n=1.f/((b-a)*(d-c)); for(int k=0;k<3;k++) o.d[((size_t)k*o.h+y)*o.w+x]=s[2-k]*n; } } }
struct Box{ float x0,y0,x1,y1,p; int cls,tile; };
static void findTile(const Net&N,const u8*rgb,int W,int H,int x0,int y0,int sw,int sh,vector<Box>&out){
    const int S=416; float r=min((float)S/sw,(float)S/sh); Map im; im.init(3,S,S); fill(im.d.begin(),im.d.end(),114.f); shrink(rgb,W,H,x0,y0,sw,sh,max(1,(int)(sw*r)),max(1,(int)(sh*r)),im);
    Map f; f.init(12,S/2,S/2); static const int oy[4]={0,1,0,1},ox[4]={0,0,1,1}; for(int k=0;k<4;k++)for(int c=0;c<3;c++){ float*z=f.ch(k*3+c); const float*q=im.ch(c); for(int y=0;y<S/2;y++)for(int x=0;x<S/2;x++)*z++=q[(size_t)(2*y+oy[k])*S+2*x+ox[k]]; }
    vector<Map> o=runNet(N,move(f));
    for(auto&m:o){ int st=S/m.w; for(int y=0;y<m.h;y++)for(int x=0;x<m.w;x++){ auto v=[&](int c){return m.d[((size_t)c*m.h+y)*m.w+x];}; float ob=v(4); if(ob<0.2f)continue; int b=5; for(int c=6;c<85;c++)if(v(c)>v(b))b=c; float p=ob*v(b); if(p<0.25f)continue; float cx=(v(0)+x)*st/r,cy=(v(1)+y)*st/r,w=fexp(v(2))*st/r,h=fexp(v(3))*st/r; out.push_back({x0+cx-w/2,y0+cy-h/2,x0+cx+w/2,y0+cy+h/2,p,b-5,max(sw,sh)}); } }
}
// importance 0..1 for every 32x32 block
static vector<float> findObjects(const u8*rgb,int W,int H,int cw,int ch,bool dump=false){
    static const Net obj(kObjOps,kObjOpN,kObjN,kObjOut,sizeof kObjOut/sizeof(int),kObjW,kObjF), txt(kTxtOps,kTxtOpN,kTxtN,kTxtOut,1,kTxtW,kTxtF);
    struct T{int x,y,w,h;}; vector<T> tl; int L=max(W,H);
    for(int lv=0,t=L;lv<3;lv++,t/=2){ if(lv&&t<260)break; int nx=W>t?(int)ceil((W-t*.15)/(t*.85)):1, ny=H>t?(int)ceil((H-t*.15)/(t*.85)):1; for(int j=0;j<ny;j++)for(int i=0;i<nx;i++){ T q; q.w=min(W,t);q.h=min(H,t); q.x=nx>1?(int)((i64)(W-q.w)*i/(nx-1)):0; q.y=ny>1?(int)((i64)(H-q.h)*j/(ny-1)):0; tl.push_back(q); } }
    vector<vector<Box>> bx(tl.size()); Map tm; int tw=0,th=0;
    { double r=min(1.0,1280.0/L); tw=max(32,(int)lround(W*r/32)*32); th=max(32,(int)lround(H*r/32)*32); Map m; m.init(3,th,tw); shrink(rgb,W,H,0,0,W,H,tw,th,m); static const float mu[3]={.485f,.456f,.406f},sd[3]={.229f,.224f,.225f}; for(int c=0;c<3;c++){ float*z=m.ch(c); for(size_t k=0;k<(size_t)tw*th;k++)z[k]=(z[k]/255-mu[c])/sd[c]; } tm=move(runNet(txt,move(m))[0]); }
    parFor((int)tl.size(),1,[&](int i,int){ auto&q=tl[i]; findTile(obj,rgb,W,H,q.x,q.y,q.w,q.h,bx[i]); });
    vector<float> f((size_t)cw*ch,0.f);
    for(auto&v:bx)for(auto&b:v){ if(dump)printf("box %d %.2f %.0f %.0f %.0f %.0f\n",b.cls,b.p,b.x0,b.y0,b.x1,b.y1);
        float bw=b.x1-b.x0,bh=b.y1-b.y0; float w=min(1.f,b.p*1.6f)*(b.cls==0?1.f:.7f);           // people first
        w*=min(1.f,sqrt(0.06f*W*H/max(1.f,bw*bh)));                                              // small things need the help most
        for(int cy=0;cy<ch;cy++)for(int cx=0;cx<cw;cx++){ float ix=min(b.x1,cx*32+32.f)-max(b.x0,cx*32.f),iy=min(b.y1,cy*32+32.f)-max(b.y0,cy*32.f); if(ix<=0||iy<=0)continue; float cov=min(1.f,ix*iy/min(bw*bh,1024.f)*3); f[cy*cw+cx]=max(f[cy*cw+cx],w*cov); } }
    for(int cy=0;cy<ch;cy++)for(int cx=0;cx<cw;cx++){ int x0=cx*32*tw/W,x1=min(tw,(cx*32+32)*tw/W+1),y0=cy*32*th/H,y1=min(th,(cy*32+32)*th/H+1),n=0,k=0; for(int y=y0;y<y1;y++)for(int x=x0;x<x1;x++){ n++; k+=tm.d[(size_t)y*tw+x]>.3f; } if(n&&k*20>n) f[cy*cw+cx]=max(f[cy*cw+cx],min(1.f,k*6.f/n)); }
    return f;
}
