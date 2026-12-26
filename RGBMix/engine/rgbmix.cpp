// ============================================================================
//  RGBMix (.rgm) - lossy photo codec built on "an image is a mix of R, G, B"
//
//  How a picture is stored
//   1. Mix      R,G,B are mixed into one brightness plane (Y) and two colour
//               planes (U,V), 10-bit.
//   2. Predict  Each block (4..32 px) is predicted from pixels already decoded
//               (35 directions/shapes). Only the prediction error is kept.
//   3. Alpha    Colour blocks are rebuilt as  colour = base + alpha * brightness
//               (V may also use  + alpha * U). One small alpha per block replaces
//               most of the colour data.
//   4. Transform + rate-distortion quantisation (this is the lossy step).
//   5. Learned  Every remaining bit is predicted by a small online-learning
//      coder    neural mixer that starts from weights trained on photos.
//   6. Repair   The encoder fits small filters that undo part of the loss and
//               stores them in the file.
//
//  The decoder uses integer maths only, so files move between machines.
//  Build:  g++ -O3 -std=c++17 rgbmix.cpp -o rgbmix
// ============================================================================
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#define STBIW_WINDOWS_UTF8     // names in any language, Nepali included
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>
#include <array>
#include <string>
#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <memory>
#include <thread>
#include <atomic>
#include <exception>
#include <filesystem>
using namespace std;
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int64_t i64; typedef uint64_t u64;
static inline int clampi(int v,int a,int b){return v<a?a:v>b?b:v;}
// run f(begin,end) over 0..n on all CPU cores. The result never depends on the core count.
static int g_threads=max(1u,thread::hardware_concurrency());
static thread_local bool g_inside=false;
static thread_local int t_threads=0;                // a smaller share for this thread and the work it hands out
static atomic<bool> g_cancel(false);              // set from outside to stop long work soon (iPhone: the engine is part of the app)
static inline void checkStop(){ if(g_cancel.load(memory_order_relaxed)) throw runtime_error("stopped"); }
template<class F> static void parFor(int n,int grain,F f){
    int jobs=(n+grain-1)/grain, k=g_inside?1:min(t_threads>0?t_threads:g_threads,jobs); if(k<=1){ for(int i=0;i<n;i+=grain){ checkStop(); f(i,min(n,i+grain)); } return; }
    atomic<int> next(0); vector<exception_ptr> err(k); vector<thread> t;
    auto run=[&](int id){ g_inside=true; try{ for(int j;(j=next++)<jobs;){ checkStop(); f(j*grain,min(n,(j+1)*grain)); } }catch(...){ err[id]=current_exception(); next=jobs; } };
    for(int i=1;i<k;i++) t.emplace_back(run,i);
    run(0); g_inside=false; for(auto&x:t)x.join(); for(auto&e:err) if(e) rethrow_exception(e);
}
static double envd(const char*n,double d){
#ifdef TUNE
    const char*s=getenv(n); return s?atof(s):d;
#else
    (void)n; return d;
#endif
}

// ---------------------------------------------------------------- probability
static short g_stretch[4096]; static u16 g_squash[4096]; static float g_cost[4097];
static void initTables(){
    static bool done=false; if(done)return; done=true;
    for(int i=0;i<4096;i++){ double p=1/(1+exp(-(i-2048)/256.0)); g_squash[i]=(u16)clampi((int)floor(p*65536+0.5),24,65536-24); }
    for(int i=0;i<4096;i++){ double p=(i+0.5)/4096; g_stretch[i]=(short)clampi((int)floor(log(p/(1-p))*256+0.5),-2047,2047); }
    for(int i=0;i<=4096;i++) g_cost[i]=(float)-log2((max(i,0)+0.5)/4097.0);
}
static inline float bitCost(u32 p1,int y){ return g_cost[(y?p1:65536-p1)>>4]; }


struct Slot{ u16 p,q; u8 n; };        // slow and fast estimate, how often seen
// Trained start state: one byte per context. 0 = never seen, else 1 + 63 steps of likelihood * 4 + how sure (0..3)
static const int kSure[4]={2,6,14,24};
static inline void unpackSlot(u8 b,u16&p,u8&n){ int z=b-1; n=(u8)kSure[z&3]; p=(u16)clampi(g_squash[clampi(2048+((z>>2)-31)*56,0,4095)],32,65503); }
struct Prior{ int table; int idx; u16 p; u8 n; };
#ifdef TUNE
static const bool g_pack=envd("PACK",1)!=0;
static u8 packSlot(u16 p,u8 n){ int l=clampi((g_stretch[p>>4]+56*31+28+56*64)/56-64,0,62), c=n<4?0:n<10?1:n<19?2:3; return (u8)(1+l*4+c); }
static vector<Prior> kPriorV; static vector<short> kMixV;
static void loadPrior(){ FILE*f=fopen(getenv("PRIOR")?getenv("PRIOR"):"/tmp/prior.bin","rb"); if(!f)return; int n[2]; if(fread(n,4,2,f)!=2)return; kPriorV.resize(n[0]);kMixV.resize(n[1]); size_t k=fread(kPriorV.data(),sizeof(Prior),n[0],f); k+=fread(kMixV.data(),2,n[1],f); fclose(f); }
#define kPrior kPriorV.data()
#define kPriorN ((int)kPriorV.size())
#define kMix kMixV
#define kMixN ((int)kMixV.size())
#else
#include "prior.h"          // kStart, kMix
#endif

// Mixes several context predictions with online-trained weights, then corrects the result once more
struct Model{
    static const int NI=12, TB=16, NW=2*NI+1, NS=3, SEL=1024;
    vector<Slot> t[NI]; vector<int> w; int rate[256],rateq[256],conf[256]; vector<u16> apm;
    u32 ix[NI]; int nin=NI; alignas(32) int st[NW]; int sel[NS]; int pm[NS]; int ps[NS]; u32 pf; int ai[2],af; 
    bool primed; 
    Model(bool usePrior=true){ primed=usePrior;
        for(auto&v:t) v.assign(1u<<TB,Slot{32768,32768,0});
        w.assign(NS*SEL*NW+64*8,int(0.16*65536)); for(int i=0;i<64;i++)for(int k=0;k<8;k++)w[NS*SEL*NW+i*8+k]=65536/NS;
        for(int i=0;i<256;i++){ rate[i]=int(65536/(i+1.6)); rateq[i]=max(rate[i],int(65536*FQ)); conf[i]=256*(i+1)/(i+3)+(i>30?20:0); }
        apm.resize(2048*33); for(int i=0;i<2048;i++)for(int j=0;j<33;j++)apm[i*33+j]=g_squash[clampi(j*128,0,4095)];
        if(usePrior){
#ifdef TUNE
            for(int i=0;i<kPriorN;i++){ u16 p=kPrior[i].p; u8 n=kPrior[i].n; if(g_pack)unpackSlot(packSlot(p,n),p,n); t[kPrior[i].table][kPrior[i].idx]=Slot{p,p,n}; }
            if(kMixN==(int)w.size()) for(int i=0;i<kMixN;i++) w[i]=kMix[i]*16;
#else
            for(int k=0;k<NI;k++)for(int i=0;i<(1<<TB);i++) if(u8 b=kStart[((size_t)k<<TB)+i]){ u16 p;u8 n; unpackSlot(b,p,n); t[k][i]=Slot{p,p,n}; }
            for(size_t i=0;i<w.size();i++) w[i]=kMix[i]*16;
#endif
        }
    }
    inline void set(int i,u32 a,u32 b,u32 c,u32 d){
        u32 h=(a*0x9E3779B1u)^(b*0x85EBCA77u+0x1234567u)^((c+1)*0xC2B2AE3Du); h^=h>>15; h=(h+d)*0x27D4EB2Fu; h^=h>>13; h*=0x165667B1u;
        ix[i]=h>>(32-TB);
    }
    int s2w;
    struct Kept{ alignas(32) int st[NW]; u32 ix[NI]; int sel[NS],pm[NS],ps[NS],s2w; u32 pf; };
    void keep(Kept&k)const{ memcpy(k.st,st,sizeof st);memcpy(k.ix,ix,sizeof ix);memcpy(k.sel,sel,sizeof sel);memcpy(k.pm,pm,sizeof pm);memcpy(k.ps,ps,sizeof ps);k.s2w=s2w;k.pf=pf; }
    void use(const Kept&k){ memcpy(st,k.st,sizeof st);memcpy(ix,k.ix,sizeof ix);memcpy(sel,k.sel,sizeof sel);memcpy(pm,k.pm,sizeof pm);memcpy(ps,k.ps,sizeof ps);s2w=k.s2w;pf=k.pf; }
    static bool apart(const Kept&a,const Kept&b){ for(int i=0;i<NI;i++)if(a.ix[i]==b.ix[i])return false; return true; }
    u32 predict(int s0,int s1,int s2,int fin){
        sel[0]=s0*NW; sel[1]=(SEL+s1)*NW; sel[2]=(2*SEL+s2)*NW; s2w=NS*SEL*NW+fin*8;
        for(int i=0;i<nin;i++){ const Slot&s=t[i][ix[i]]; st[2*i]=g_stretch[s.p>>4]*conf[s.n]>>8; st[2*i+1]=g_stretch[s.q>>4]*conf[s.n]>>8; }
        for(int i=2*nin;i<NW-1;i++)st[i]=0;
        st[NW-1]=128; i64 z=0;
        for(int k=0;k<NS;k++){ const int*ww=&w[sel[k]]; int a=0; for(int i=0;i<NW;i++) a+=(ww[i]>>4)*st[i]; ps[k]=clampi(a>>12,-2047,2047); pm[k]=g_squash[ps[k]+2048]; z+=(i64)w[s2w+k]*ps[k]; }
        int x=clampi((int)(z>>16),-2047,2047); pf=g_squash[x+2048]; af=pf; return pf;
    }
    void update(int bit){
        int tgt=bit?65535:0;
        for(int k=0;k<NS;k++){ int e=(((bit<<16)-pm[k])>>2); int*ww=&w[sel[k]]; for(int i=0;i<NW;i++) ww[i]=clampi(ww[i]+((st[i]*e+(1<<(LR-1)))>>LR),-500000,500000); }
        int e=((bit<<16)-(int)pf)>>2; for(int k=0;k<NS;k++) w[s2w+k]+=(ps[k]*e+(1<<(LF-1)))>>LF;
        for(int i=0;i<nin;i++){ Slot&s=t[i][ix[i]]; s.p=(u16)clampi(s.p+(int)(((i64)(tgt-s.p)*rate[s.n])>>16),32,65503); s.q=(u16)clampi(s.q+(int)(((i64)(tgt-s.q)*rateq[s.n])>>16),32,65503); if(s.n<LIM) s.n++; }
    }
    static int LIM,LR,LF; static double FQ;
};
int Model::LIM=(int)envd("LIM",250), Model::LR=(int)envd("LR",15), Model::LF=(int)envd("LF",17); double Model::FQ=envd("FQ",0.05);

// ---------------------------------------------------------------- range coder
#ifdef STAT
static double g_st[200],g_sn[200];
#define CAT(x) C.cat=(x)
#else
#define CAT(x)
#endif
struct Coder{
    bool enc; u32 x1=0,x2=0xffffffff,x=0; vector<u8> out; const u8*in=nullptr; size_t n=0,pos=0; double bits=0;
    explicit Coder(bool e):enc(e){}
    void initDec(const u8*d,size_t len){ in=d;n=len;pos=0; for(int i=0;i<4;i++) x=(x<<8)|next(); }
    u8 next(){ return pos<n?in[pos++]:(pos++,0); }
#ifdef STAT
    int cat=0;
#endif
    int code(int bit,u32 p1){                       // p1 = P(bit==1) in 1/65536
        bits+=g_cost[(bit?p1:65536-p1)>>4];
#ifdef STAT
        g_st[cat]+=-log2((bit?p1:65536-p1)/65536.0); g_sn[cat]++;
#endif
        u32 mid=x1+(u32)(((u64)(x2-x1)*p1)>>16);
        if(!enc) bit=x<=mid;
        if(bit) x2=mid; else x1=mid+1;
        while(((x1^x2)&0xff000000)==0){ if(enc) out.push_back(x2>>24); else x=(x<<8)|next(); x1<<=8; x2=(x2<<8)|255; }
        return bit;
    }
    void flush(){ out.push_back(x1>>24); out.push_back(x1>>16&255); out.push_back(x1>>8&255); out.push_back(x1&255); }
};

// ---------------------------------------------------------------- transforms
static int g_ti[2][4][32][32]; alignas(32) static float g_tf[2][4][32][32], g_tt[2][4][32][32];   // [0]=cosine [1]=sine shapes
static void initDCT(){
    for(int l=0;l<4;l++){ int N=4<<l; for(int k=0;k<N;k++)for(int n=0;n<N;n++){
        double v=sqrt((k?2.0:1.0)/N)*cos(M_PI*(2*n+1)*k/(2.0*N)); g_tf[0][l][k][n]=(float)v; g_ti[0][l][k][n]=(int)floor(v*8192+0.5);
        v=2/sqrt(2.0*N+1)*sin(M_PI*(2*k+1)*(n+1)/(2.0*N+1)); g_tf[1][l][k][n]=(float)v; g_ti[1][l][k][n]=(int)floor(v*8192+0.5); for(int t=0;t<2;t++)g_tt[t][l][n][k]=g_tf[t][l][k][n];} }
}
// Each heavy loop exists twice: plain, and compiled for AVX2. Both give the same numbers.
#define INL static inline __attribute__((always_inline))
#if defined(__x86_64__)||defined(__i386__)
#define AVX __attribute__((target("avx2")))
static bool g_avx=false;
static void pickCpu(){ __builtin_cpu_init(); g_avx=__builtin_cpu_supports("avx2")&&!getenv("RGBMIX_NOAVX"); }
#else            // phones: the ordinary build already uses the ARM vector unit
#define AVX
static const bool g_avx=false;
static void pickCpu(){}
#endif
template<int W,int H> INL void fdctN(const int*res,float*c,const float(*TH)[32],const float(*TV)[32]){
#ifdef __clang__
#pragma clang fp contract(fast)
#endif

    float tmp[W*H];
    for(int y=0;y<H;y++){ float acc[W]={0}; for(int n=0;n<W;n++){ float f=(float)res[y*W+n]; for(int k=0;k<W;k++) acc[k]+=f*TH[n][k]; } memcpy(tmp+y*W,acc,sizeof acc); }
    for(int v=0;v<H;v++){ float acc[W]={0}; for(int y=0;y<H;y++){ float f=TV[y][v]; for(int k=0;k<W;k++) acc[k]+=f*tmp[y*W+k]; } memcpy(c+v*W,acc,sizeof acc); }
}
#define SIZES(F) switch(lw*4+lh){ case 0:F(4,4);break; case 1:F(4,8);break; case 4:F(8,4);break; case 5:F(8,8);break; case 6:F(8,16);break; case 9:F(16,8);break; case 10:F(16,16);break; case 11:F(16,32);break; case 14:F(32,16);break; default:F(32,32); }
INL void fdctB(const int*res,int lw,int lh,float*c,int tx){ auto*TH=g_tt[tx&1][lw]; auto*TV=g_tt[tx>>1][lh];
#define FX(a,b) fdctN<a,b>(res,c,TH,TV)
    SIZES(FX) }
AVX static void fdctA(const int*res,int lw,int lh,float*c,int tx){ fdctB(res,lw,lh,c,tx); }
static void fdctS(const int*res,int lw,int lh,float*c,int tx){ fdctB(res,lw,lh,c,tx); }
static inline void fdct(const int*res,int lw,int lh,float*c,int tx=0){ if(g_avx)fdctA(res,lw,lh,c,tx); else fdctS(res,lw,lh,c,tx); }
// integer inverse; coefficients are q*step with step in 1/16 units; only u+v<=last can be non-zero
template<int W,int H,class I> INL void idctN(const int*q,int last,int*res,const int(*TH)[32],const int(*TV)[32]){
    int mu=min(W-1,last),mv=min(H-1,last); I tr[W][H];                       // tr[u][y]
    for(int u=0;u<=mu;u++){ I a[H]={0}; for(int v=0;v<=mv&&u+v<=last;v++){ I d=(I)q[v*W+u]; if(!d)continue; for(int y=0;y<H;y++) a[y]+=d*(I)TV[v][y]; } for(int y=0;y<H;y++) tr[u][y]=(a[y]+512)>>10; }
    for(int y=0;y<H;y++){ I a[W]={0}; for(int u=0;u<=mu;u++){ I d=tr[u][y]; for(int x=0;x<W;x++) a[x]+=d*(I)TH[u][x]; } for(int x=0;x<W;x++) res[y*W+x]=(int)((a[x]+(1<<19))>>20); }
}
template<class I> INL void idctB(const int*q,int last,int lw,int lh,int*res,int tx){ auto*TH=g_ti[tx&1][lw]; auto*TV=g_ti[tx>>1][lh];
#define IX(a,b) idctN<a,b,I>(q,last,res,TH,TV)
    SIZES(IX) }
AVX static void idctA(const int*q,int last,int lw,int lh,int*res,int tx){ idctB<int>(q,last,lw,lh,res,tx); }
static void idctS(const int*q,int last,int lw,int lh,int*res,int tx){ idctB<int>(q,last,lw,lh,res,tx); }
static void idctW(const int*q,int last,int lw,int lh,int*res,int tx){ idctB<i64>(q,last,lw,lh,res,tx); }
static void idct(const int*q,int last,int lw,int lh,int*res,int tx=0){
    int n=(4<<lw)*(4<<lh); i64 s=0; for(int i=0;i<n;i++) s+=abs(q[i]);
    static const int kFit[7]={64000,90000,128000,180000,256000,360000,500000};   // by size: sums stay inside 32 bits below this
    if(s>=kFit[lw+lh]) idctW(q,last,lw,lh,res,tx);              // too big for 32-bit sums
    else if(g_avx) idctA(q,last,lw,lh,res,tx); else idctS(q,last,lw,lh,res,tx);
}

// four (V4, I4) or eight (V8) numbers at once, the same on Intel and ARM
typedef int I4 __attribute__((vector_size(16)));
typedef float V4 __attribute__((vector_size(16))); typedef float V8 __attribute__((vector_size(32)));
template<class V> INL V ld(const float*p){ V v; memcpy(&v,p,sizeof v); return v; }
template<class V> INL void st(float*p,V v){ memcpy(p,&v,sizeof v); }
#ifndef RGM_VIEW              // the viewer only opens files, so it leaves the detector out
#include "detect.h"
#endif

// ---------------------------------------------------------------- prediction
static const int kAng[35]={0,0,32,26,21,17,13,9,5,2,0,-2,-5,-9,-13,-17,-21,-26,-32,-26,-21,-17,-13,-9,-5,-2,0,2,5,9,13,17,21,26,32};
static const int kInv[35]={0,0,0,0,0,0,0,0,0,0,0,-4096,-1638,-910,-630,-482,-390,-315,-256,-315,-390,-482,-630,-910,-1638,-4096,0,0,0,0,0,0,0,0,0};
struct Refs{ int a[129]; int f[129]; };   // a[64]=corner, a[64+1..]=top, a[64-1..]=left
static void predictBlock(const Refs&R,int lw,int lh,int mode,int*p){
    const int W=4<<lw,H=4<<lh,sz=lw+lh; const int*u=R.a+64;               // u: neighbours as they are, u[0]=corner
    bool filt = mode!=1&&mode!=10&&mode!=26&&(sz>=4||(sz>=2&&(mode==0||mode==2||mode==18||mode==34)));
    const int*c=(filt?R.f:R.a)+64;
    if(mode==0){ int tr=c[W+1],bl=c[-H-1]; for(int y=0;y<H;y++)for(int x=0;x<W;x++) p[y*W+x]=((((H-1-y)*c[1+x]+(y+1)*bl)<<(lw+2))+(((W-1-x)*c[-1-y]+(x+1)*tr)<<(lh+2))+W*H)>>(lw+lh+5); return; }
    if(mode==1){ int s=0,n=0; if(W>=H){ for(int i=1;i<=W;i++)s+=u[i]; n+=W; } if(H>=W){ for(int i=1;i<=H;i++)s+=u[-i]; n+=H; } s=(s+n/2)/n; for(int i=0;i<W*H;i++)p[i]=s; return; }
    const bool ver=mode>=18; const int ang=kAng[mode],sg=ver?1:-1,A=ver?W:H,B=ver?H:W; int buf[140],tmp[1024]; int*r=buf+36;   // A along the reference, B away from it
    for(int i=0;i<=A+B;i++) r[i]=c[sg*i]; r[A+B+1]=r[A+B];
    if(ang<0){ int k=(B*ang)>>5; for(int i=-1;i>=k;i--) r[i]=c[-sg*min((i*kInv[mode]+128)>>8,A+B)]; }
    int*o=ver?p:tmp;
    for(int y=0;y<B;y++){ int d=(y+1)*ang, fr=d&31,fi=32-fr; const int*q=r+(d>>5)+1; int*z=o+y*A; for(int x=0;x<A;x++) z[x]=(fi*q[x]+fr*q[x+1]+16)>>5; }
    if(ang==0){ const int sc=(sz+2)>>2; for(int x=0;x<A;x++){ int wl=32>>min(31,(x<<1)>>sc); if(!wl)break; for(int y=0;y<B;y++){ int&z=o[y*A+x]; z=clampi(((u[-sg*(1+y)]-u[0]+z)*wl+(64-wl)*z+32)>>6,0,1023); } } }   // straight up or across: lean towards the other side near its edge
    if(!ver) for(int y=0;y<B;y++)for(int x=0;x<A;x++) p[x*W+y]=tmp[y*A+x];
}
INL void had4(I4&a,I4&b,I4&c,I4&d){ I4 p=a+b,q=a-b,r=c+d,s=c-d; a=p+r;b=q+s;c=p-r;d=q-s; }
INL I4 absI(I4 v){ I4 m=v>>31; return (v^m)-m; }
static int satd(const int*d,int W,int H){       // 4x4 Hadamard cost
    I4 s={0,0,0,0}; for(int y=0;y<H;y+=4)for(int x=0;x<W;x+=4){ I4 a,b,c,e; const int*z=d+y*W+x; memcpy(&a,z,16);memcpy(&b,z+W,16);memcpy(&c,z+2*W,16);memcpy(&e,z+3*W,16); had4(a,b,c,e);
        I4 t0=__builtin_shufflevector(a,b,0,4,1,5),t1=__builtin_shufflevector(a,b,2,6,3,7),t2=__builtin_shufflevector(c,e,0,4,1,5),t3=__builtin_shufflevector(c,e,2,6,3,7);
        a=__builtin_shufflevector(t0,t2,0,1,4,5);b=__builtin_shufflevector(t0,t2,2,3,6,7);c=__builtin_shufflevector(t1,t3,0,1,4,5);e=__builtin_shufflevector(t1,t3,2,3,6,7); had4(a,b,c,e); s+=absI(a)+absI(b)+absI(c)+absI(e); }
    return (s[0]+s[1]+s[2]+s[3])/4; }

// ---------------------------------------------------------------- the codec
// How precisely each kind of detail is kept (all in 1/16). Stored in the file as one small block.
struct Look{ u8 cu=24,cv=24, y0=16,y1=16, c0=16,c1=16, grain=0, spare=0; };   // colour steps; brightness & colour weight at lowest/highest frequency
#ifdef TUNE
static int kStripPx=(int)envd("STRIP",1000000);
#else
static const int kStripPx=1000000;
#endif
struct Image{ int w=0,h=0; vector<u8> rgb; };
typedef short px;           // pictures are 10-bit, so 16-bit storage is enough (half the memory of version 4.3)
static inline void rowIn(int*o,const px*p,int n){ for(int i=0;i<n;i++)o[i]=p[i]; }
static inline void rowOut(px*o,const int*p,int n){ for(int i=0;i<n;i++)o[i]=(px)p[i]; }
struct Plane{ int w=0,h=0; vector<px> d; void init(int W,int H,int v=0){w=W;h=H;d.assign((size_t)W*H,(px)v);} px&at(int x,int y){return d[(size_t)y*w+x];} int at(int x,int y)const{return d[(size_t)y*w+x];} };
struct Leaf{ u8 lw=0, lh=0, mode=0, tx=0; int x=0,y=0; };
static const int kAlpha[17]={0,1,-1,2,-2,3,-3,4,-4,6,-6,8,-8,11,-11,15,-15};   // sixteenths

static inline int qz(int s){ return s<5?s:s<7?5:s<10?6:s<15?7:s<25?8:9; }

struct Codec{
    vector<double> ctuBits;
    bool E; int W,H,PW,PH; Look K; int qw[2][4][4][1024]; int step[3],base; double lam[3]; vector<int> dq; int curDq=0; vector<double> focus; vector<float> obj;
    Plane src[3],rec[3],lev[3]; vector<Leaf> grid; int GW; Model* M; Coder C;
    vector<int> scan[4][4];
    bool noAlpha=envd("NOALPHA",0)!=0, noAlf=envd("NOALF",0)!=0, noDb=envd("NODB",0)!=0, noTx=envd("NOTX",0)!=0, kFast=envd("FAST",1)!=0;
    double kLam=envd("LAM",0.08), kB0=envd("B0",2.5), kB1=envd("B1",1.6), kBz=envd("BZ",0.12), kSplit=envd("SPL",10), kLq=envd("LQ",1.0), kDz=envd("DZ",0.44);
    Codec(bool e,int w,int h,int st,Model*m,Look lk=Look()):E(e),W(w),H(h),K(lk),M(m),C(e){
        for(int p=0;p<2;p++)for(int i=0;i<16;i++){ int lw=i>>2,lh=i&3,W=4<<lw,H=4<<lh,a=p?K.c0:K.y0,b=p?K.c1:K.y1; if(abs(lw-lh)>1)continue; for(int v=0;v<H;v++)for(int u=0;u<W;u++) qw[p][lw][lh][v*W+u]=max(1,a*16+(b-a)*16*min(u*H+v*W,W*H)/(W*H)); }   // 1/256
        PW=(w+31)&~31; PH=(h+31)&~31; GW=PW/4; grid.assign((size_t)GW*(PH/4),Leaf());
        for(int i=0;i<3;i++){ rec[i].init(PW,PH,512); }
        base=st; setStep(0);
        for(int i=0;i<16;i++){ int lw=i>>2,lh=i&3,W=4<<lw,H=4<<lh; for(int d=W+H-2;d>=0;d--)for(int v=0;v<H;v++){ int u=d-v; if(u>=0&&u<W) scan[lw][lh].push_back(v*W+u);}
            for(int d=0,z=0;d<64;d++){ for(int v=0;v<H;v++)z+=d-v>=0&&d-v<W; cells[lw][lh][d]=z; } }
    }
    static constexpr int DQ=16, DLO=-13, DHI=13;     // how far an area may differ from the photo's base precision
    void setStep(int d){           // d in 1/6 octaves around the base step
        static const int f[6]={256,287,323,362,406,456}; int o=(d+60)/6-10, k=(d+60)%6; i64 s=(i64)base*f[k]; s=o>=0?s<<o:s>>-o; step[0]=max(1,(int)((s+128)>>8)); step[1]=max(1,step[0]*K.cu/16); step[2]=max(1,step[0]*K.cv/16); curDq=d;
        for(int i=0;i<3;i++){ double z=step[i]/16.0; lam[i]=kLam*z*z; } }
#ifdef TUNE
    int kTc=(int)envd("TC",4), kBeta=(int)envd("BETA",64);
#else
    static const int kTc=4, kBeta=64;
#endif
    // the eye sees errors in smooth areas first: give them finer steps, busy texture coarser ones
    void planPrecision(){
        double S=envd("AQ",0.4); int cw=PW/32,ch=PH/32; vector<double> a(cw*ch,0); double avg=0;
        for(int cy=0;cy<ch;cy++)for(int cx=0;cx<cw;cx++){ double t=0,vb[16]; static const double kVc=envd("VC",20); for(int b=0;b<16;b++){ double m=0,m2=0; for(int j=0;j<8;j++)for(int i=0;i<8;i++){ double v=src[0].at(cx*32+(b&3)*8+i,cy*32+(b>>2)*8+j)/4.0; m+=v;m2+=v*v; } vb[b]=log2(max(0.0,m2/64-m*m/4096)+kVc); } sort(vb,vb+16); int nb=(int)envd("VP",16); for(int b=0;b<nb;b++)t+=vb[b]; t/=nb; a[cy*cw+cx]=t; avg+=t; }
        avg/=cw*ch; focus.assign(cw*ch,0); static const double kPk=envd("PK",0),kDs=envd("DS",0),kCd=envd("CD",0);
        // Objects: a block matters when it has clear outlines (few strong edges, not even texture)
        // and when it stands out from what surrounds it, in detail or in colour.
        vector<double> mu(cw*ch),mv(cw*ch),pk(cw*ch);
        parFor(ch,1,[&](int cy,int){ for(int cx=0;cx<cw;cx++){ double m1=0,m2=0,u=0,v=0; for(int j=0;j<32;j++)for(int i=0;i<32;i++){ int X=cx*32+i,Y=cy*32+j; u+=src[1].at(X,Y);v+=src[2].at(X,Y); if(X+1>=PW||Y+1>=PH)continue; double gx=(src[0].at(X+1,Y)-src[0].at(X,Y))/4.0,gy=(src[0].at(X,Y+1)-src[0].at(X,Y))/4.0,g=gx*gx+gy*gy; m2+=g; m1+=sqrt(g); }
            m1/=1024;m2/=1024; int k=cy*cw+cx; mu[k]=u/4096;mv[k]=v/4096; pk[k]=min(1.0,max(0.0,(m2/(m1*m1+1)-1.8)/2.5))*min(1.0,max(0.0,log2(m2/8+1e-9)/4)); } });
        double fa=0; for(int cy=0;cy<ch;cy++)for(int cx=0;cx<cw;cx++){ int k=cy*cw+cx,n=0; double ra=0,ru=0,rv=0; const int R=3; for(int y=max(0,cy-R);y<=min(ch-1,cy+R);y++)for(int x=max(0,cx-R);x<=min(cw-1,cx+R);x++) if(max(abs(x-cx),abs(y-cy))>1){ int q=y*cw+x; ra+=a[q];ru+=mu[q];rv+=mv[q];n++; } if(!n)n=1,ra=a[k],ru=mu[k],rv=mv[k];
            double d=min(1.0,max(0.0,(a[k]-ra/n)/4)), c=min(1.0,hypot(mu[k]-ru/n,mv[k]-rv/n)/16); double busy=min(1.0,max(0.0,(a[k]-4.5)/3)); focus[k]=kPk*pk[k]+kDs*d+kCd*c*busy; fa+=focus[k]; }
        fa/=cw*ch; double cover=0; for(float o:obj)cover+=o; cover/=cw*ch; const double soft=1-min(0.6,1.5*cover);   // objects fill the frame: spread the extra care
        dq.resize(cw*ch); const double kFo=objCare;
        for(int i=0;i<cw*ch;i++) { double z=3*S*(a[i]-avg)-(focus[i]-fa); if(!obj.empty()){ double o=obj[i]; z=(1-o)*z-o*kFo*soft; } dq[i]=clampi((int)lround(z),DLO,DHI); }
#ifdef TUNE
        if(const char*bx=getenv("BOX")){ int x0,y0,x1,y1,n; while(sscanf(bx,"%d,%d,%d,%d;%n",&x0,&y0,&x1,&y1,&n)==4){ bx+=n; for(int y=y0/32;y<=(y1-1)/32;y++)for(int x=x0/32;x<=(x1-1)/32;x++) dq[y*cw+x]=-(int)envd("BQ",5); } }
#endif
    }
    // --- bit helpers
    int codeKept(int y){ y=C.code(y,M->pf); M->update(y); return y; }
    int bit(int y,int s0,int s1,int s2,int fin){ u32 p=M->predict(s0,s1,s2,fin); y=C.code(y,p); M->update(y); return y; }
    int symbol(int tag,int nb,int v,u32 a,u32 b,u32 c){          // small adaptive number, MSB first
        if(dry){ C.bits+=0.75*nb; return v; }
        CAT(tag);
        int node=1; M->nin=8; for(int i=nb-1;i>=0;i--){ u32 k=tag*256+node;
            M->set(0,k,1000,0,1);M->set(1,k,1001,a,2);M->set(2,k,1002,b,3);M->set(3,k,1003,c,4);M->set(4,k,1004,a*64+b,5);M->set(5,k,1005,b*64+c,6);M->set(6,k,1006,a*4096+b*64+c,7);M->set(7,k,1007,a*64+c,8);
            int y=bit(v>>i&1,900+tag,900+tag,(tag&15)*64+min(node,63),tag); node=node*2+y; } return node-(1<<nb); }
    const Leaf& leafAt(int x,int y)const{ return grid[(size_t)(y>>2)*GW+(x>>2)]; }
    static u32 morton(int x,int y){ u32 r=0; for(int i=0;i<3;i++) r|=((x>>i&1)<<(2*i))|((y>>i&1)<<(2*i+1)); return r; }
    bool avail(int px,int py,int cx,int cy)const{
        if(px<0||py<0||px>=PW||py>=PH) return false;
        int a=py>>5,b=cy>>5; if(a!=b) return a<b; a=px>>5;b=cx>>5; if(a!=b) return a<b;
        return morton((px&31)>>2,(py&31)>>2)<morton((cx&31)>>2,(cy&31)>>2); }
    void refs(const Plane&P,int x,int y,int W,int H,Refs&R)const{ const int S=W+H;
        int*a=R.a+64; bool ok[129]; bool*o=ok+64; bool any=false;
        o[0]=avail(x-1,y-1,x,y); if(o[0]) a[0]=P.at(x-1,y-1); any|=o[0];
        for(int i=0;i<S;i+=4){ bool t=i<W?y>0:avail(x+i,y-1,x,y),l=i<H?x>0:avail(x-1,y+i,x,y); any|=t|l; for(int j=0;j<4;j++){ o[1+i+j]=t; o[-1-i-j]=l; if(t)a[1+i+j]=P.at(x+i+j,y-1); if(l)a[-1-i-j]=P.at(x-1,y+i+j);} }
        if(!any){ for(int i=-S;i<=S;i++) a[i]=512; }
        else { int i=-S; while(!o[i])i++; for(int j=-S;j<i;j++)a[j]=a[i]; for(;i<=S;i++) if(!o[i])a[i]=a[i-1]; }
        int*f=R.f+64; f[-S]=a[-S]; f[S]=a[S]; for(int i=-S+1;i<S;i++) f[i]=(a[i-1]+2*a[i]+a[i+1]+2)>>2;
    }
    // --- encoder search: rough bits for a block with plain dead-zone quantiser
    struct Steps{ float inv[1024],st[1024]; }; unique_ptr<Steps> stepTab[32][4][4]; int cells[4][4][64];
    const Steps& steps(int lw,int lh){ auto&t=stepTab[curDq+DQ][lw][lh]; if(!t){ t.reset(new Steps); const int*w=qw[0][lw][lh]; const double s0=step[0]/4096.0; for(int i=0;i<16<<(lw+lh);i++){ t->st[i]=(float)(s0*w[i]); t->inv[i]=(float)(1/(s0*w[i])); } } return *t; }
    double trial(const int*o,const int*p,int lw,int lh,int*q,int&last,int tx=0){
        const int W=4<<lw,H=4<<lh,n=W*H; int res[1024]; float c[1024]; for(int i=0;i<n;i++)res[i]=o[i]-p[i];
        fdct(res,lw,lh,c,tx); const Steps&S=steps(lw,lh); V4 D=V4{}; const V4 dz=V4{}+(float)kDz; I4 any=I4{}; last=-1; double bits=1;
        for(int i=0;i<n;i+=4){ V4 v=ld<V4>(c+i); I4 neg=v<V4{}; V4 a=(V4)((I4)v&0x7fffffff); I4 k=__builtin_convertvector(a*ld<V4>(S.inv+i)+dz,I4); any|=k; V4 e=a-__builtin_convertvector(k,V4)*ld<V4>(S.st+i); D+=e*e; k=(k^neg)-neg; memcpy(q+i,&k,16); }
        if(any[0]|any[1]|any[2]|any[3]){ int nz=0; for(int v=0;v<H;v++)for(int u=0;u<W;u+=4){ const int*z=q+v*W+u; if(!(z[0]|z[1]|z[2]|z[3]))continue; for(int e=0;e<4;e++)if(z[e]){ nz++; last=max(last,u+e+v); bits+=kB0+kB1*g_l2[min(abs(z[e]),1023)]; } }
            bits+=kBz*(cells[lw][lh][last]-nz)+2.5; }
        return (double)D[0]+D[1]+D[2]+D[3]+lam[0]*bits;
    }
    static float g_l2[1024];
    void weigh(int*q,int p,int lw,int lh,int st,int last)const{ int W=4<<lw,H=4<<lh; const int*w=qw[p][lw][lh]; for(int v=0;v<H&&v<=last;v++)for(int u=0;u<W&&u+v<=last;u++){ int&z=q[v*W+u]; if(z){ i64 t=((i64)abs(z)*st*w[v*W+u]+128)>>8; t=min<i64>(t,1<<28); z=z<0?-(int)t:(int)t; } } }
    // best way to code one block as it is: its cost, and the decoded pixels in br
    double tryLeaf(int x,int y,int lw,int lh,Leaf&lf,int*br,int hint=-1){
        const int W=4<<lw,H=4<<lh,n=W*H,l=min(lw,lh); int o[1024]; for(int j=0;j<H;j++) rowIn(o+j*W,&src[0].at(x,y+j),W);
        Refs R; refs(rec[0],x,y,W,H,R);
        int lm=x?leafAt(x-1,y).mode:1, tm=y?leafAt(x,y-1).mode:1, gm=edgeGuess(x,y,W,H);
        pair<double,int> cand[35]; int p[1024],d[1024]; double sl=sqrt(lam[0])*0.9;
        // try every 4th direction, then close in around the best two
        for(auto&k:cand)k={1e30,0}; bool seen[35]={0}; auto mb=[&](int m){ return m==lm||m==tm?1.8:m<2?2.8:m==gm?3.6:5.2; };
        auto tryMode=[&](int m){ if(m<0||m>34||seen[m])return; seen[m]=true; predictBlock(R,lw,lh,m,p); for(int i=0;i<n;i++)d[i]=o[i]-p[i]; cand[m]={satd(d,W,H)+sl*mb(m),m}; };
        if(hint>=0||quick){ tryMode(0);tryMode(1);tryMode(lm);tryMode(tm);tryMode(gm); if(hint>1)for(int k=-kHR;k<=kHR;k++)tryMode(hint+k); else for(int m=2;m<35;m+=8)tryMode(m); int a=-1; for(int m=2;m<35;m++)if(seen[m]&&(a<0||cand[m].first<cand[a].first))a=m; tryMode(a-1);tryMode(a+1); }
        else if(kFast){ tryMode(0);tryMode(1);tryMode(lm);tryMode(tm);tryMode(gm); for(int m=2;m<35;m+=4)tryMode(m); for(int stp=2;stp;stp--){ int a=-1,b=-1; for(int m=2;m<35;m++) if(seen[m]){ if(a<0||cand[m].first<cand[a].first){b=a;a=m;} else if(b<0||cand[m].first<cand[b].first)b=m; } tryMode(a-stp);tryMode(a+stp);tryMode(b-stp);tryMode(b+stp); } }
        else for(int m=0;m<35;m++)tryMode(m);
        int K=quick?kQK:hint>=0?kNK:l<=1?4-kK3:3-kK3; partial_sort(cand,cand+K,cand+35);
        double best=1e30; int bm=0,tq[1024],bq[1024],tl,bl=-1; auto better=[&](double J,int m){ if(J<best){ best=J; bm=m; bl=tl; if(tl>=0)memcpy(bq,tq,n*sizeof(int)); return true; } return false; };
        for(int k=0;k<K;k++){ if(cand[k].first>=1e30)break; int m=cand[k].second; if(k&&cand[k].first>cand[0].first*1.25)break; predictBlock(R,lw,lh,m,p); better(trial(o,p,lw,lh,tq,tl)+lam[0]*mb(m),m); }
        static const bool kTxP=envd("TXP",1)!=0; int bt=0; if(!noTx&&!quick&&(bl>=0||!kTxP)){ predictBlock(R,lw,lh,bm,p); for(int tx=3;tx>0;tx--){ if(better(trial(o,p,lw,lh,tq,tl,tx)+lam[0]*((tx==3?1.0:1.8)+mb(bm)),bm))bt=tx; } }
        else predictBlock(R,lw,lh,bm,p);
        if(bl>=0){ int z[1024]; weigh(bq,0,lw,lh,step[0],bl); idct(bq,bl,lw,lh,z,bt); for(int i=0;i<n;i++)br[i]=clampi(p[i]+z[i],0,1023); } else memcpy(br,p,n*sizeof(int));
        lf.tx=bt; lf.lw=lw; lf.lh=lh; lf.mode=bm; lf.x=x; lf.y=y; return best;
    }
    void commit(const Leaf&lf,const int*br,int stride){ for(int j=0;j<4<<lf.lh;j++) rowOut(&rec[0].at(lf.x,lf.y+j),br+j*stride,4<<lf.lw); mark(lf); }
    // returns cost, leaves best reconstruction in rec[0], writes tree into 'tree'
    double kRect=envd("RECT",8); bool quick=false, dry=false;      // dry: a rehearsal that only estimates the size
     double objCare=7; int kHR=(int)envd("HR",1),kK3=(int)envd("K3",1),kNear=(int)envd("NEAR",1),kNK=(int)envd("NK",1),kQK=(int)envd("QK",1); double kPr=envd("PR",100);
    double search(int x,int y,int l,vector<Leaf>&tree){
        const int N=4<<l,h=N/2; vector<int> br(N*N); vector<Leaf> t1(1); double best=tryLeaf(x,y,l,l,t1[0],br.data());
        if(l>0){
            
            if(kRect<50&&!quick&&best>lam[0]*kPr) for(int dir=0;dir<2;dir++){          // two halves: one above the other, or side by side
                vector<Leaf> t2(2); vector<int> b2(N*N); int part[512]; double J=lam[0]*kRect; int lw=dir?l-1:l,lh=dir?l:l-1,W=4<<lw,H=4<<lh;
                for(int k=0;k<2&&J<best;k++){ int ox=dir?k*h:0,oy=dir?0:k*h; J+=tryLeaf(x+ox,y+oy,lw,lh,t2[k],part,kNear?t1[0].mode:-1); commit(t2[k],part,W); for(int j=0;j<H;j++)memcpy(&b2[(oy+j)*N+ox],part+j*W,W*sizeof(int)); if(!k&&J>best*0.9)J=1e30; }
                if(J<best){ best=J; t1.swap(t2); br.swap(b2); } }
            static const double kQL=envd("QL",60); if(quick&&l==1&&best<lam[0]*kQL) goto done;
            { double js=lam[0]*kSplit; vector<Leaf> t2;
            for(int k=0;k<4&&js<best;k++) js+=search(x+(k&1)*h,y+(k>>1)*h,l-1,t2);
            if(js<best){ tree.insert(tree.end(),t2.begin(),t2.end()); return js; } }
        }
        done:
        for(auto&f:t1) commit(f,&br[(f.y-y)*N+f.x-x],N);
        tree.insert(tree.end(),t1.begin(),t1.end()); return best;
    }
    // direction of the edges just above and to the left of a block: a good guess for the block itself
    int edgeGuess(int x,int y,int W,int H)const{
        const Plane&P=rec[0]; int h[35]={0}; auto at=[&](int X,int Y){ int gx=P.at(X+1,Y-1)+2*P.at(X+1,Y)+P.at(X+1,Y+1)-P.at(X-1,Y-1)-2*P.at(X-1,Y)-P.at(X-1,Y+1), gy=P.at(X-1,Y+1)+2*P.at(X,Y+1)+P.at(X+1,Y+1)-P.at(X-1,Y-1)-2*P.at(X,Y-1)-P.at(X+1,Y-1);
            int a=abs(gx),b=abs(gy); if(a+b<24)return; int m; bool same=(gx<0)==(gy<0);     // the edge runs at right angles to the gradient
            if(a>=b){ int t=(b*32+a/2)/a; int k=0; static const int A[9]={0,2,5,9,13,17,21,26,32}; while(k<8&&abs(A[k+1]-t)<=abs(A[k]-t))k++; m=same?26-0+ k*0 : 26; m=same?26+k:26-k; if(same){ m=26+k; } h[m]+=a+b; }
            else { int t=(a*32+b/2)/b; int k=0; static const int A[9]={0,2,5,9,13,17,21,26,32}; while(k<8&&abs(A[k+1]-t)<=abs(A[k]-t))k++; m=same?10-k:10+k; h[m]+=a+b; } };
        int n=0; if(y>=3) for(int X=max(1,x);X<min(PW-1,x+W-1);X++){ at(X,y-2); n++; } if(x>=3) for(int Y=max(1,y);Y<min(PH-1,y+H-1);Y++){ at(x-2,Y); n++; }
        h[2]+=h[34]; h[34]=0; if(!n)return 1; int b=2; for(int m=3;m<34;m++){ if(h[m]>h[b])b=m; } int z=h[b]+(b>2?h[b-1]:0)+(b<33?h[b+1]:0); return z<n*20?0:b; }
    void mark(const Leaf&lf){ for(int j=0;j<1<<lf.lh;j++)for(int i=0;i<1<<lf.lw;i++) grid[(size_t)((lf.y>>2)+j)*GW+(lf.x>>2)+i]=lf; }
    // --- coefficient coding. enc: c = wanted coefficients (float), chooses levels by true cost
    // Signs: a wrong sign usually leaves a visible jump to the neighbours already decoded, so guess from that.
    static int lg2q(i64 v){ int k=0; while(v>3){ v>>=1;k+=2; } return v<=0?0:v==1?1:k+(v==3)+2; }     // about two steps per doubling
    void signs(int pl,const Leaf&lf,const int*p,int*q,const vector<int>&nzp){
        int W=4<<lf.lw,H=4<<lf.lh,l=lf.lw+lf.lh,x=lf.x,y=lf.y; const int*w=qw[pl?1:0][lf.lw][lf.lh]; const Plane&P=rec[pl]; int tx=pl?0:lf.tx; auto*TH=g_ti[tx&1][lf.lw]; auto*TV=g_ti[tx>>1][lf.lh];
        i64 A[32]={0},B[32]={0}; int e=0,sides=(x>0)*H+(y>0)*W;
        auto ext=[](int a,int b){ return a+((a-b)>>1); };
        if(y){ int t[32]; for(int i=0;i<W;i++){ t[i]=ext(P.at(x+i,y-1),P.at(x+i,y-2))-p[i]; e+=abs(t[i]); } for(int u=0;u<W;u++){ i64 z=0; for(int i=0;i<W;i++)z+=t[i]*TH[u][i]; A[u]=z; } }
        if(x){ int t[32]; for(int i=0;i<H;i++){ t[i]=ext(P.at(x-1,y+i),P.at(x-2,y+i))-p[i*W]; e+=abs(t[i]); } for(int v=0;v<H;v++){ i64 z=0; for(int i=0;i<H;i++)z+=t[i]*TV[v][i]; B[v]=z; } }
        if(sides) e=e*4/sides; int eq=min(lg2q(e),15);
        struct It{ i64 k; int id; int a; }; It it[1024]; int n=0; for(int id:nzp){ int u=id%W,v=id/W; i64 a=((i64)abs(q[id])*step[pl]*w[id]+128)>>8; it[n++]={a*(abs(TV[v][0])*(y>0)+abs(TH[u][0])*(x>0)),id,(int)min<i64>(a,1<<24)}; }
        stable_sort(it,it+n,[](const It&a,const It&b){return a.k>b.k;});
        M->nin=6; CAT(103+pl*4);
        for(int i=0;i<n;i++){ int id=it[i].id,u=id%W,v=id/W; i64 sc=((y?TV[v][0]*A[u]:0)+(x?TH[u][0]*B[v]:0))>>13;          // px * 8192
            int g=sc<0; int c=min(lg2q((abs(sc)*it[i].a)>>15),31), am=min(lg2q(it[i].a>>4),15);
            M->set(0,2000+pl,c,l,1);M->set(1,2001,c,eq*4+l,2);M->set(2,2002,c,am*4+min(pl,1),3);M->set(3,2003,c*8+min(i,7),(x>0)*2+(y>0),4);M->set(4,2004,c,min(u,3)*4+min(v,3)+(l<<4),5);M->set(5,2005,c,eq*16+am,6);
            int neg=q[id]<0; int b=bit(neg^g,890,890+min(c/4,7),900+min(c,31),60); neg=b^g; int a=neg?-it[i].a:it[i].a; q[id]=neg?-abs(q[id]):abs(q[id]);
            A[u]-=((i64)a*TV[v][0])>>4; B[v]-=((i64)a*TH[u][0])>>4; }
    }
    vector<int> nzp;
    int coefs(int pl,Leaf&lf,const float*c,int*q,const int*prd){
        const int W=4<<lf.lw,H=4<<lf.lh,l=lf.lw+lf.lh,lm=max(lf.lw,lf.lh),x=lf.x,y=lf.y,D=W+H-2,asp=lf.lw-lf.lh+1; memset(q,0,W*H*sizeof(int));
        if(dry){ const int*w=qw[pl?1:0][lf.lw][lf.lh]; const double s0=step[pl]/4096.0; int last=-1,nz=0; double b=0; for(int v=0;v<H;v++)for(int u=0;u<W;u++){ const int i=v*W+u; const double a=fabs(c[i])/(s0*w[i]); if(a<0.6)continue; int k=(int)(a+0.42); q[i]=c[i]<0?-k:k; nz++; last=max(last,u+v); b+=kB0+kB1*g_l2[min(k,1023)]; }
            C.bits+=last<0?0.3:b+kBz*(cells[lf.lw][lf.lh][last]-nz)+4; return last; }
        const Leaf*L=x?&leafAt(x-1,y+H/2-1):nullptr,*T=y?&leafAt(x+W/2-1,y-1):nullptr;
        const int*w=qw[pl?1:0][lf.lw][lf.lh]; double s0=step[pl]/4096.0; int last=-1;
        if(E) for(int v=0;v<H;v++)for(int u=0;u<W;u++) if(fabsf(c[v*W+u])/(s0*w[v*W+u])>(u+v>last?0.66:0.6)) last=max(last,u+v);
        if(E&&last>=0){ // drop a tail that costs more than it is worth
            for(;last>=0;){ double g=0; int cnt=0; for(int v=max(0,last-W+1);v<=min(H-1,last);v++){ double a=fabs(c[v*W+last-v]),s=s0*w[v*W+last-v]; int k=(int)(a/s+0.4); if(k){ cnt++; double e=a-k*s; g+=a*a-e*e; } } double cost=lam[pl]*(cnt*(5.5)+0.3*min(last+1,D+1-last)); if(g>cost)break; last--; } }
        int le=L?min(3,blockLast(pl,*L)):0, te=T?min(3,blockLast(pl,*T)):0;
        int yl=pl?min(3,blockLast(0,lf)):0, ul=pl==2?min(3,blockLast(1,lf)):0;
        int tag=1+pl; int cl= last<0?0:last+1;
        int nz=symbol(tag,1,cl>0,l*4+min(le+te,3)+(pl?16*0:0),yl*4+ul,le*4+te);
        if(!nz){ if(!pl)lf.tx=0; return -1; }
        if(!pl) lf.tx=symbol(41,2,lf.tx,lf.mode,l*3+asp,lf.mode*0+min(last<0?0:0,0));
        last=symbol(4+pl*4+lm,3+lm,cl-1,(le*4+te)*3+asp,yl*4+ul,asp);  if(last>D) throw runtime_error("damaged file");
        int mc=lf.mode<2?0:lf.mode<10?1:lf.mode<18?2:lf.mode<27?3:4, pc=pl?1:0;
        int PWl=PW,cnt=0,dqc=clampi(curDq+8,0,15); nzp.clear();
        M->nin=Model::NI;
        #define QA(uu,vv) ((uu)<W&&(vv)<H?abs(q[(vv)*W+(uu)]):0)
        for(int id:scan[lf.lw][lf.lh]){ int u=id%W,v=id/W; if(u+v>last)continue;
            int r=QA(u+1,v),b=QA(u,v+1),rb=QA(u+1,v+1),r2=QA(u+2,v),b2=QA(u,v+2);
            int a1=r+b, a2=min(r+b+rb+r2+b2,60), wsum=2*(r+b)+rb+r2+b2;
            int hi=QA(u+3,v)+QA(u,v+3)+QA(u+2,v+1)+QA(u+1,v+2); int nbl=0,nbt=0; if(L){ nbl=min<int>(20,lev[pl].at(L->x+(u<<L->lw>>lf.lw),L->y+(v<<L->lh>>lf.lh))); } if(T){ nbt=min<int>(20,lev[pl].at(T->x+(u<<T->lw>>lf.lw),T->y+(v<<T->lh>>lf.lh))); }
            int nb=nbl+nbt; int yc=pl?min<int>(9,lev[0].at(x+u,y+v)):0, uc=pl==2?min<int>(9,lev[1].at(x+u,y+v)):0;
            int yn=0; if(pl){ const px*yp=&lev[0].at(x,y); yn=(u+1<W?yp[v*PWl+u+1]:0)+(v+1<H?yp[(v+1)*PWl+u]:0)+(u?yp[v*PWl+u-1]:0)+(v?yp[(v-1)*PWl+u]:0); yn=qz(min(yn,40)); }
            int dg=u+v, pu=u*8/W, pv=v*8/H, left=min(last-dg,7);
            u32 k1=l*3+pl, k2=min(dg,15), ka=k1*3+asp;
            auto setc=[&](int k){ u32 kk=k<9?k:9;
                M->set(0,kk,k1*16+k2,min(a2,30),11);
                M->set(1,kk,ka,(u32)(min(u,15)*16+min(v,15))*8+left,12);
                M->set(2,kk,pl*64+qz(nb)*4+(l>3),qz(wsum)*16+min(k2,9u),13);
                M->set(3,kk,ka*8+mc,pu*64+pv*8+min(a1,7),14);
                M->set(4,kk,pl*1024+yc*100+uc*10+yn,min(a2,12)*4+min(dg/2,3),15);
                M->set(5,kk,k1*32+min(r,5)*6+min(b,5),min(rb,3)*16+min(r2,3)*4+min(b2,3),16);
                M->set(6,kk,pl*2+(dg==0),min(wsum,40)*32+qz(nb)*3+min(left,2),17);
                M->set(7,kk,ka*4+lf.tx,pu*8+pv+min(a1,5)*64,18);
                M->set(8,kk,ka,id*4+min(a2,3),19);
                M->set(9,kk,k1*16+min(cnt,15),qz(wsum)*8+left,20);
                M->set(10,kk,pl*8+l,qz(a2)*16+qz(hi)+min(dqc,15)*256,21);
                M->set(11,kk,k1*64+min(nbt,7)*8+min(nbl,7),min(a1,7)*16+k2,22); };
            auto s1=[&](int k){ return min(k,7)*21+k1; }; auto s2=[&](int k){ return min(k,3)*200+qz(a2)*20+ (int)min(k2/2,4u)*2 + pc; }; auto s3=[&](int k){ return min(k,2)*320+min(cnt,7)*40+left*5+min(qz(nb)/2,4); };
            int lvl=0,neg=0,kn=0; Model::Kept kp[3];
            if(E){ double a=fabs(c[id]),s=s0*w[id]; neg=c[id]<0; int hi=(int)(a/s+0.5);
                if(hi){ int lo=max(0,hi-(hi<=2?2:1)); double bestJ=1e30,acc=0; int H2=min(hi,14);
                    if(hi>14){ lvl=hi; } else { 
                    for(int k=0;k<=H2;k++){ float c0,c1; if(k<14){ setc(k); u32 p=M->predict(s1(k),s2(k),s3(k),46+min(k,2)*6+pl*2+(dg<3)); if(k<3){ M->keep(kp[k]); kn=k+1; } c1=bitCost(p,1); c0=bitCost(p,0);} else {c0=2;c1=2;}
                        if(k>=lo){ double e=a-k*s; double J=e*e+kLq*lam[pl]*(acc+c0+(k?1:0)); if(J<bestJ){bestJ=J;lvl=k;} } acc+=c1; } } } }
            int k=0; for(;k<14;k++){ CAT(100+pl*4+min(k,2)); if(k<kn&&(k<1||Model::apart(kp[k],kp[k-1]))&&(k<2||Model::apart(kp[2],kp[0]))){ M->use(kp[k]); if(!codeKept(lvl>k))break; continue; } setc(k); if(!bit(lvl>k,s1(k),s2(k),s3(k),46+min(k,2)*6+pl*2+(dg<3)))break; }
            if(k==14){ int ex=E?lvl-14:0; int nbk=0; if(E) while((ex+1)>>(nbk+1)) nbk++; nbk=symbol(16+pl,4,nbk,0,0,0); int val=1; for(int i=nbk-1;i>=0;i--) val=val*2+C.code((ex+1)>>i&1,32768); lvl=14+val-1; M->nin=Model::NI; } else lvl=k;
            if(lvl){ q[id]=neg?-lvl:lvl; cnt++; nzp.push_back(id); }
        }
        if(cnt) signs(pl,lf,prd,q,nzp);
        return last;
    }
    int blockLast(int pl,const Leaf&b)const{ // cheap activity measure of a coded block
        int s=0; for(int j=0;j<4;j++)for(int i=0;i<4;i++) s+=min(2,lev[pl].at(b.x+i,b.y+j)); return s==0?0:s<4?1:s<12?2:3; }
    void finish(int pl,const Leaf&lf,const int*p,const int*q,int last){
        const int W=4<<lf.lw,H=4<<lf.lh; int r[1024]; if(last>=0){ int z[1024]; memcpy(z,q,W*H*sizeof(int)); weigh(z,pl?1:0,lf.lw,lf.lh,step[pl],last); idct(z,last,lf.lw,lf.lh,r,pl?0:lf.tx); } else memset(r,0,W*H*sizeof(int));
        for(int j=0;j<H;j++)for(int i=0;i<W;i++){ rec[pl].at(lf.x+i,lf.y+j)=clampi(p[j*W+i]+r[j*W+i],0,1023); lev[pl].at(lf.x+i,lf.y+j)=(px)min(32767,abs(q[j*W+i])); }
    }
    static void addAlpha(const int*ref,int n,int al,int*p){ i64 s=0; for(int i=0;i<n;i++)s+=ref[i]; int m=(int)((s+n/2)/n); for(int i=0;i<n;i++){ int d=al*(ref[i]-m); p[i]=clampi(p[i]+((d+8)>>4),0,1023);} }
    static int fitAlpha(const int*tgt,const int*p,const int*ref,int n){ double sr=0,st=0,srr=0,srt=0; for(int i=0;i<n;i++){ double t=tgt[i]-p[i],r=ref[i]; sr+=r;st+=t;srr+=r*r;srt+=r*t; } double v=srr-sr*sr/n; if(v<n*2)return 0; double a=16*(srt-sr*st/n)/v; int b=0; for(int k=1;k<17;k++) if(fabs(kAlpha[k]-a)<fabs(kAlpha[b]-a))b=k; return b; }
    // code one block: brightness, then the colour mixes
    void leaf(Leaf&lf){
        const int W=4<<lf.lw,H=4<<lf.lh,n=W*H,l=lf.lw+lf.lh; int x=lf.x,y=lf.y,p[1024],q[1024],res[1024]; float c[1024]; Refs R;
        int lm=x?leafAt(x-1,y).mode:1, tm=y?leafAt(x,y-1).mode:1;
        // mode: same as left? same as top? else explicit
        int gm=edgeGuess(x,y,W,H); int f=symbol(20,1,lf.mode==lm,(lm==tm)+2*(lm==gm)+4*(abs(lm-gm)<3&&lm>1),lm<2?lm:2,l*4+(gm<2)+2*(gm==tm)); if(f) lf.mode=lm; else {
            int g=lm!=tm?symbol(21,1,lf.mode==tm,(lm<2?lm:2)+3*(tm==gm)+6*(abs(tm-gm)<3&&tm>1),tm<2?tm:2,l*4+(gm<2)):0; if(g) lf.mode=tm; else lf.mode=symbol(22,6,lf.mode,gm,lm,tm+l*0); if(lf.mode>34) throw runtime_error("damaged file"); }
        mark(lf);
        refs(rec[0],x,y,W,H,R); predictBlock(R,lf.lw,lf.lh,lf.mode,p);
        if(E){ for(int j=0;j<H;j++)for(int i=0;i<W;i++)res[j*W+i]=src[0].at(x+i,y+j)-p[j*W+i]; fdct(res,lf.lw,lf.lh,c,lf.tx); }
        int last=coefs(0,lf,c,q,p); finish(0,lf,p,q,last);
        int Yr[1024],Ur[1024],o[1024]; for(int j=0;j<H;j++) rowIn(Yr+j*W,&rec[0].at(x,y+j),W);
        int um=0;
        for(int pl=1;pl<3;pl++){
            refs(rec[pl],x,y,W,H,R); int pi[1024],pd[1024]; predictBlock(R,lf.lw,lf.lh,lf.mode,pi); predictBlock(R,lf.lw,lf.lh,1,pd);
            // recipe 0: directional; 1..16 dc + alpha*Y; 17..32 (V only) dc + alpha*U
            int rc=0;
            auto build=[&](int rr,int*out){ if(rr==0){ memcpy(out,pi,sizeof(int)*n); return; } if(rr==33){ memcpy(out,pd,sizeof(int)*n); return; } memcpy(out,pd,sizeof(int)*n); addAlpha(rr<=16?Yr:Ur,n,kAlpha[rr<=16?rr:rr-16],out); };
            if(E){ for(int j=0;j<H;j++) rowIn(o+j*W,&src[pl].at(x,y+j),W);
                int cand[4]={0},nc=1; if(lf.mode!=1)cand[nc++]=33; if(!noAlpha){ int a=fitAlpha(o,pd,Yr,n); if(a)cand[nc++]=a; if(pl==2){ a=fitAlpha(o,pd,Ur,n); if(a)cand[nc++]=16+a; } }
                double b=1e30; double sl=sqrt(lam[pl]); for(int k=0;k<nc;k++){ int t[1024]; build(cand[k],t); for(int i=0;i<n;i++)res[i]=o[i]-t[i]; double J=satd(res,W,H)+sl*(cand[k]==0?1:cand[k]==33?3:4.5); if(J<b){b=J;rc=cand[k];} } }
            int kind=rc==0?0:rc==33?1:rc<=16?2:3; int cx=x?chroma[pl][(size_t)(y>>2)*GW+(x>>2)-1]:0, cy=y?chroma[pl][(size_t)((y>>2)-1)*GW+(x>>2)]:0;
            auto kd=[](int r){return r==0?0:r==33?1:r<=16?2:3;};
            kind=symbol(23+pl,2,kind,kd(cx)*4+kd(cy),(pl==2?kd(um)*4:0)+min(3,l/2),pl);
            if(kind<2) rc=kind?33:0; else { int a=rc>16?rc-17:rc-1; int px=kd(cx)==kind?(cx-1)%16+1:0,py=kd(cy)==kind?(cy-1)%16+1:0; a=symbol(26+pl+(kind==3),4,a,px,py,kind==2&&pl==2&&kd(um)==2?um:0); rc=a+1+(kind==3?16:0); }
            if(pl==1)um=rc; for(int j=0;j<H/4;j++)for(int i=0;i<W/4;i++)chroma[pl][(size_t)((y>>2)+j)*GW+(x>>2)+i]=rc;
            build(rc,p);
            if(E){ for(int i=0;i<n;i++)res[i]=o[i]-p[i]; fdct(res,lf.lw,lf.lh,c); }
            last=coefs(pl,lf,c,q,p); finish(pl,lf,p,q,last);
            if(pl==1) for(int j=0;j<H;j++) rowIn(Ur+j*W,&rec[1].at(x,y+j),W);
        }
    }
    vector<u8> chroma[3];
    void node(int x,int y,int l,const vector<Leaf>*tree,size_t&pos){
        const int N=4<<l; int kind=0;                 // 0 whole, 1 quarters, 2 upper and lower half, 3 left and right half
        if(l>0){ if(E){ auto&f=(*tree)[pos]; kind=f.lw==l&&f.lh==l?0:f.lw==l&&f.lh==l-1?2:f.lw==l-1&&f.lh==l?3:1; }
            const Leaf*a=x?&leafAt(x-1,y):nullptr,*b=y?&leafAt(x,y-1):nullptr; int aw=a?a->lw:l,ah=a?a->lh:l,bw=b?b->lw:l,bh=b?b->lh:l;
            int any=symbol(30,1,kind>0,l*9+(aw<l)+(ah<l)+3*((bw<l)+(bh<l)),(aw+ah)*8+bw+bh,l);
            if(any) kind=1+symbol(33,2,kind-1,l*9+(ah<l)+2*(aw<l),(bw<l)*2+(bh<l),l); if(kind>3) throw runtime_error("damaged file"); }
        const int h=N/2; if(kind==1){ for(int k=0;k<4;k++) node(x+(k&1)*h,y+(k>>1)*h,l-1,tree,pos); return; }
        for(int k=0;k<(kind?2:1);k++){ Leaf lf; if(E) lf=(*tree)[pos++]; lf.lw=kind==3?l-1:l; lf.lh=kind==2?l-1:l; lf.x=x+(kind==3?k*h:0); lf.y=y+(kind==2?k*h:0); leaf(lf); }
    }
    void blocks(){
        for(auto&l:lev)l.init(PW,PH,0);
        chroma[1].assign(grid.size(),0); chroma[2].assign(grid.size(),0);
        int cw=PW/32; vector<int> dd(cw+1,DQ);
        for(int y=0;y<PH;y+=32)for(int x=0;x<PW;x+=32){ if(!x)checkStop(); vector<Leaf> tr; size_t pos=0; int i=x/32; int lf=x?dd[i-1]:dd[i]; int d=symbol(40,5,E?dq[(size_t)y/32*cw+i]+DQ:0,(lf+dd[i])/2,lf,dd[i]); dd[i]=d; setStep(d-DQ); double b0=C.bits; if(E) search(x,y,3,tr); node(x,y,3,&tr,pos); if(E)ctuBits.push_back(C.bits-b0); if(!E&&C.pos>C.n+64) throw runtime_error("file is cut short"); }
    }
    // --- smooth block seams
    void deblock(){
        setStep(0); if(noDb)return;
        for(int pl=0;pl<3;pl++){ int S=step[pl]; int tcBase=S*kTc/2048, beta=S*kBeta/256; if(!tcBase)continue; Plane&P=rec[pl];
            for(int dir=0;dir<2;dir++) parFor(dir?PW/4:PH/4,16,[&](int b0,int b1){ int y0=dir?0:b0*4,y1=dir?PH:b1*4,x0=dir?b0*4:0,x1=dir?b1*4:PW; for(int y=y0;y<y1;y+=4)for(int x=x0;x<x1;x+=4){
                const Leaf&b=leafAt(x,y); if(dir==0?(x==0||b.x!=x):(y==0||b.y!=y))continue; const Leaf&a=dir==0?leafAt(x-1,y):leafAt(x,y-1);
                int dx=dir==0?1:0,dy=1-dx; int big=dir==0?min(a.lw,b.lw):min(a.lh,b.lh);
                for(int i=0;i<4;i++){ int X=x+(dir?i:0),Y=y+(dir?0:i); auto g=[&](int k)->px&{return P.at(X+k*dx,Y+k*dy);};
                    int p0=g(-1),p1=g(-2),q0=g(0),q1=g(1),p2=g(-3),q2=g(2); int ac=abs(p2-2*p1+p0)+abs(q2-2*q1+q0); if(ac>beta)continue; int tc=tcBase*(big>=2?2:1);
                    if(abs(p0-q0)>tc*10)continue;
                    if(big>=1&&ac*4<beta){ int t2=2*tc; int n0=(p2+2*p1+2*p0+2*q0+q1+4)>>3,n1=(p2+p1+p0+q0+2)>>2,m0=(p1+2*p0+2*q0+2*q1+q2+4)>>3,m1=(p0+q0+q1+q2+2)>>2;
                        g(-1)=clampi(n0,p0-t2,p0+t2);g(-2)=clampi(n1,p1-t2,p1+t2);g(0)=clampi(m0,q0-t2,q0+t2);g(1)=clampi(m1,q1-t2,q1+t2); }
                    else { int d=clampi((9*(q0-p0)-3*(q1-p1)+8)>>4,-tc,tc); g(-1)=clampi(p0+d,0,1023); g(0)=clampi(q0-d,0,1023); } } } }); }
    }
    // --- clean halos: finds the edge direction in each 8x8 and smooths along it, never across it
    static int softClip(int d,int S,int sh){ int a=abs(d),v=max(0,S-(a>>sh)); v=min(a,v); return d<0?-v:v; }
    static int edgeDir(const Plane&P,int x,int y){
        int p[8][15]={{0}}; for(int i=0;i<8;i++)for(int j=0;j<8;j++){ int v=(P.at(x+j,y+i)>>2)-128; p[0][i+j]+=v;p[1][i+j/2]+=v;p[2][i]+=v;p[3][3+i-j/2]+=v;p[4][7+i-j]+=v;p[5][3-i/2+j]+=v;p[6][j]+=v;p[7][i/2+j]+=v; }
        static const int n1[11]={2,4,6,8,8,8,8,8,6,4,2}; int best=0; i64 bc=-1;
        for(int d=0;d<8;d++){ i64 c=0; if(d==2||d==6){ for(int k=0;k<8;k++)c+=(i64)p[d][k]*p[d][k]*105; } else if(d==0||d==4){ for(int k=0;k<15;k++)c+=(i64)p[d][k]*p[d][k]*(840/(8-abs(k-7))); } else for(int k=0;k<11;k++)c+=(i64)p[d][k]*p[d][k]*(840/n1[k]); if(c>bc){bc=c;best=d;} }
        return best; }
    void deringBlock(const Plane&D,int x0,int y0,int dir,int S,int*out)const{
        static const int o[8][2][2]={{{1,-1},{2,-2}},{{1,0},{2,-1}},{{1,0},{2,0}},{{1,0},{2,1}},{{1,1},{2,2}},{{0,1},{1,2}},{{0,1},{0,2}},{{0,1},{-1,2}}}; // x,y
        int lg=0; while((S>>lg)>1)lg++; int sh=max(0,7-lg), S2=S/2; const int*A=o[dir][0],*B=o[dir][1]; int dd[4][2]; for(int k=0;k<2;k++){ dd[k][0]=o[(dir+2)&7][k][0];dd[k][1]=o[(dir+2)&7][k][1];dd[2+k][0]=o[(dir+6)&7][k][0];dd[2+k][1]=o[(dir+6)&7][k][1]; }
        for(int y=0;y<8;y++)for(int x=0;x<8;x++){ int X=x0+x,Y=y0+y,c=D.at(X,Y),s=0,lo=c,hi=c; auto tap=[&](int dx,int dy,int w,int St){ for(int g=-1;g<=1;g+=2){ int a=X+g*dx,b=Y+g*dy; if(a<0||b<0||a>=PW||b>=PH)continue; int v=D.at(a,b); s+=w*softClip(v-c,St,sh); lo=min(lo,v);hi=max(hi,v); } };
            tap(A[0],A[1],4,S);tap(B[0],B[1],2,S); for(int k=0;k<4;k++)tap(dd[k][0],dd[k][1],k&1?1:2,S2); out[y*8+x]=clampi(c+((8+s-(s<0))>>4),lo,hi); } }
    void dering(){
        if(!(K.spare&1))return; Plane D[3]={rec[0],rec[1],rec[2]}; int cw=PW/32,ch=PH/32; vector<int> pick(cw*ch,0);
        auto str=[&](int pl,int k){ return max(1,step[0]*(k==1?1:k==2?2:4)/(pl?96:64)); }; setStep(0);
        if(E) parFor(ch,1,[&](int cy,int){ for(int cx=0;cx<cw;cx++){ i64 e[4]={0}; int t[64]; for(int by=0;by<4;by++)for(int bx=0;bx<4;bx++){ int x=cx*32+bx*8,y=cy*32+by*8,d=edgeDir(D[0],x,y); for(int pl=0;pl<3;pl++)for(int k=0;k<4;k++){ if(k)deringBlock(D[pl],x,y,d,str(pl,k),t); for(int j=0;j<8;j++)for(int i=0;i<8;i++){ int z=src[pl].at(x+i,y+j)-(k?t[j*8+i]:D[pl].at(x+i,y+j)); e[k]+=z*z; } } }
            int b=0; double bj=(double)e[0]; for(int k=1;k<4;k++){ double J=e[k]+lam[0]*2; if(J<bj){bj=J;b=k;} } pick[cy*cw+cx]=b; } });
        for(int i=0;i<cw*ch;i++) pick[i]=symbol(43,2,pick[i],i%cw?pick[i-1]:0,i>=cw?pick[i-cw]:0,0);
        parFor(ch,1,[&](int cy,int){ int t[64]; for(int cx=0;cx<cw;cx++){ int k=pick[cy*cw+cx]; if(!k)continue; for(int by=0;by<4;by++)for(int bx=0;bx<4;bx++){ int x=cx*32+bx*8,y=cy*32+by*8,d=edgeDir(D[0],x,y); for(int pl=0;pl<3;pl++){ deringBlock(D[pl],x,y,d,str(pl,k),t); for(int j=0;j<8;j++)for(int i=0;i<8;i++)rec[pl].at(x+i,y+j)=t[j*8+i]; } } } });
    }
    // --- learned repair filters: encoder solves least squares per texture class
    static const int NC=12, NT=12;
    void repair(){
        static const int ox[NT]={1,2,3,0,0,0,1,1,1,1,2,2}, oy[NT]={0,0,0,1,2,3,1,-1,2,-2,1,-1};
        for(int pl=0;pl<3;pl++){
            Plane D=rec[pl]; int nc=pl?1:NC; vector<u8> cls;
            if(!pl){ cls.assign(grid.size(),0); int S=max(1,step[0]);
                parFor(PH/4,8,[&](int b0,int b1){ for(int by=b0;by<b1;by++)for(int bx=0;bx<PW/4;bx++){ int gh=0,gv=0; for(int j=-1;j<5;j++)for(int i=-1;i<5;i++){ int X=clampi(bx*4+i,1,PW-2),Y=clampi(by*4+j,1,PH-2); int c=2*D.at(X,Y); gh+=abs(c-D.at(X-1,Y)-D.at(X+1,Y)); gv+=abs(c-D.at(X,Y-1)-D.at(X,Y+1)); }
                    int a=(gh+gv)*4/S; int lv=a<8?0:a<24?1:a<64?2:3; int dr=gh>2*gv?1:gv>2*gh?2:0; cls[(size_t)by*GW+bx]=lv*3+dr; } }); }
            auto feat=[&](int x,int y,int*f){ int c=D.at(x,y); if(x>2&&y>2&&x<PW-3&&y<PH-3){ const px*z=&D.at(x,y); const int w=PW; c*=2;
                f[0]=z[1]+z[-1]-c;f[1]=z[2]+z[-2]-c;f[2]=z[3]+z[-3]-c;f[3]=z[w]+z[-w]-c;f[4]=z[2*w]+z[-2*w]-c;f[5]=z[3*w]+z[-3*w]-c;f[6]=z[w+1]+z[-w-1]-c;f[7]=z[1-w]+z[w-1]-c;f[8]=z[2*w+1]+z[-2*w-1]-c;f[9]=z[1-2*w]+z[2*w-1]-c;f[10]=z[w+2]+z[-w-2]-c;f[11]=z[2-w]+z[w-2]-c; return; } for(int t=0;t<NT;t++){ f[t]=D.at(clampi(x+ox[t],0,PW-1),clampi(y+oy[t],0,PH-1))+D.at(clampi(x-ox[t],0,PW-1),clampi(y-oy[t],0,PH-1))-2*c; } };
            vector<vector<int>> co(nc,vector<int>(NT,0)); vector<int> on(nc,0);
            if(E&&!noAlf){ vector<vector<double>> A(nc,vector<double>(NT*NT,0)),B(nc,vector<double>(NT,0));
                const int skip=(i64)W*H<1000000?1:(i64)W*H<4000000?3:7;   // big photos: a sample of pixels is enough
                const int G0=128, parts=(H+G0-1)/G0; vector<vector<vector<double>>> pA(parts,A),pB(parts,B);
                parFor(H,G0,[&](int y0,int y1){ auto&A=pA[y0/G0]; auto&B=pB[y0/G0]; for(int y=y0;y<y1;y++)for(int x=(y*5)%skip;x<W;x+=skip){ int k=pl?0:cls[(size_t)(y>>2)*GW+(x>>2)]; int f[NT]; feat(x,y,f); double e=src[pl].at(x,y)-D.at(x,y); double*a=A[k].data(); for(int i=0;i<NT;i++){ B[k][i]+=f[i]*e; for(int j=0;j<=i;j++)a[i*NT+j]+=(double)f[i]*f[j]; } } });
                for(int p=0;p<parts;p++)for(int k=0;k<nc;k++){ for(int i=0;i<NT*NT;i++)A[k][i]+=pA[p][k][i]; for(int i=0;i<NT;i++)B[k][i]+=pB[p][k][i]; }
                for(int k=0;k<nc;k++){ for(auto&z:A[k])z*=skip; for(auto&z:B[k])z*=skip; }
                for(int k=0;k<nc;k++){ auto&a=A[k]; for(int i=0;i<NT;i++){ for(int j=0;j<i;j++)a[j*NT+i]=a[i*NT+j]; }
                    auto G=a; auto r=B[k]; for(int i=0;i<NT;i++)G[i*NT+i]=G[i*NT+i]*1.0005+1; vector<double> s(NT);
                    for(int i=0;i<NT;i++){ for(int j=i+1;j<NT;j++){ double m=G[j*NT+i]/G[i*NT+i]; for(int t=i;t<NT;t++)G[j*NT+t]-=m*G[i*NT+t]; r[j]-=m*r[i]; } }
                    for(int i=NT-1;i>=0;i--){ double v=r[i]; for(int j=i+1;j<NT;j++)v-=G[i*NT+j]*s[j]; s[i]=v/G[i*NT+i]; }
                    double bits=2; for(int i=0;i<NT;i++){ co[k][i]=clampi((int)lround(s[i]*128),-63,63); bits+=co[k][i]?2+2*log2(1+abs(co[k][i])):1.5; }
                    double gain=0; for(int i=0;i<NT;i++){ gain+=2*co[k][i]/128.0*B[k][i]; for(int j=0;j<NT;j++)gain-=co[k][i]*co[k][j]/16384.0*a[i*NT+j]; }
                    on[k]=gain>lam[pl]*bits; } }
            bool any=false;
            for(int k=0;k<nc;k++){ on[k]=symbol(31,1,on[k],pl?1:0,k,0); any|=on[k]; if(on[k]) for(int i=0;i<NT;i++) co[k][i]=symbol(32,7,co[k][i]+64,i,pl?1:0,k)-64; }
            if(!any)continue;
            parFor(H,32,[&](int y0,int y1){ for(int y=y0;y<y1;y++)for(int x=0;x<W;x++){ int k=pl?0:cls[(size_t)(y>>2)*GW+(x>>2)]; if(!on[k])continue; int f[NT]; feat(x,y,f); int s=64; for(int t=0;t<NT;t++)s+=co[k][t]*f[t]; rec[pl].at(x,y)=clampi(D.at(x,y)+(s>>7),0,1023); } });
        }
    }
};
// ---- texture regrowth: low quality wipes out grass, stone, hair. The encoder stores how much fine
// texture each 16x16 area lost; the decoder puts back the same amount of neutral texture.
struct Grain{ short t[256*256]; Grain(){           // band-limited noise tile, integer maths only
    vector<int> a(65536),b(65536),c(65536); u32 x=0x2F6E2B1; for(auto&v:a){ int s=0; for(int i=0;i<4;i++){ x^=x<<13;x^=x>>17;x^=x<<5; s+=(x>>8)&1023; } v=(s-2046)*16; }
    auto blur=[](const vector<int>&s,vector<int>&d,int R){ vector<int> t(65536); int n=2*R+1; for(int y=0;y<256;y++)for(int x=0;x<256;x++){ int v=0; for(int k=-R;k<=R;k++)v+=s[y*256+((x+k)&255)]; t[y*256+x]=v/n; } for(int y=0;y<256;y++)for(int x=0;x<256;x++){ int v=0; for(int k=-R;k<=R;k++)v+=t[((y+k)&255)*256+x]; d[y*256+x]=v/n; } };
    blur(a,b,1); blur(b,c,2); i64 e=0; for(int i=0;i<65536;i++){ b[i]=(a[i]+3*b[i])/4-c[i]; e+=(i64)b[i]*b[i]; } e/=65536; int sd=1; while((i64)(sd+1)*(sd+1)<=e)sd++;
    for(int i=0;i<65536;i++) t[i]=(short)clampi((int)((i64)b[i]*256/sd),-700,700); } };       // standard deviation 256
static const int kGr[8]={0,24,40,60,88,128,184,264};    // strength steps, 1/16 of a 10-bit level
void regrow(Codec&c){
    if(!c.K.grain) return; static const Grain G; const int B=16,bw=c.PW/B,bh=c.PH/B; vector<int> lv((size_t)bw*bh,0); Plane&P=c.rec[0];
    if(c.E) parFor(bh,4,[&](int b0,int b1){ for(int by=b0;by<b1;by++)for(int bx=0;bx<bw;bx++){ double d=0,vr=0,mn=1e9; for(int k=0;k<4;k++){ double a=0,a2=0,b=0,b2=0,ab=0; for(int j=0;j<8;j++)for(int i=0;i<8;i++){ int X=bx*B+(k&1)*8+i,Y=by*B+(k>>1)*8+j; double p=c.src[0].at(X,Y),q=P.at(X,Y); a+=p;a2+=p*p;b+=q;b2+=q*q;ab+=p*q; } double va=a2/64-a*a/4096,vb=b2/64-b*b/4096; double z=va-vb; d+=z;vr+=vb;mn=min(mn,z);} 
        // lines and stripes are structure, not texture: grain there looks like dirt
        double xx=0.01,yy=0.01,xy=0; for(int j=1;j<B-1;j++)for(int i=1;i<B-1;i++){ int X=bx*B+i,Y=by*B+j; auto&S=c.src[0]; double gx=S.at(X+1,Y)-S.at(X-1,Y),gy=S.at(X,Y+1)-S.at(X,Y-1); xx+=gx*gx;yy+=gy*gy;xy+=gx*gy; }
        double coh=sqrt((xx-yy)*(xx-yy)+4*xy*xy)/(xx+yy), keep=clampi((int)((0.85-coh)*400),0,100)/100.0;
        if(!c.obj.empty()) keep*=1-min(1.f,c.obj[(size_t)(by/2)*(c.PW/32)+bx/2]*2);
        double sg=keep*sqrt(max(0.0,min(d/4,3*max(0.0,mn)+4)))*16*c.K.grain/16; int b=0; for(int k=1;k<8;k++) if(kGr[k]<=sg*1.2)b=k; lv[(size_t)by*bw+bx]=b; } });
    for(int by=0;by<bh;by++)for(int bx=0;bx<bw;bx++){ int&v=lv[(size_t)by*bw+bx]; int l=bx?(&v)[-1]:0,t=by?(&v)[-bw]:0,d=by&&bx+1<bw?(&v)[1-bw]:t; v=c.symbol(42,3,v,l,t,d); }
    parFor(c.H,32,[&](int y0,int y1){ for(int y=y0;y<y1;y++){ int fy=y-B/2,cy=fy<0?0:fy/B,wy=fy<0?0:fy%B,cy1=min(cy+1,bh-1);
        for(int x=0;x<c.W;x++){ int fx=x-B/2,cx=fx<0?0:fx/B,wx=fx<0?0:fx%B,cx1=min(cx+1,bw-1);
            int s=(kGr[lv[(size_t)cy*bw+cx]]*(B-wx)+kGr[lv[(size_t)cy*bw+cx1]]*wx)*(B-wy)+(kGr[lv[(size_t)cy1*bw+cx]]*(B-wx)+kGr[lv[(size_t)cy1*bw+cx1]]*wx)*wy; if(!s)continue;   // *256
            int n=G.t[((y+(x>>8)*77)&255)*256+((x+(y>>8)*91)&255)]; px&v=P.at(x,y); v=clampi(v+(int)(((i64)s*n+(1<<19))>>20),0,1023); } } });
}
float Codec::g_l2[1024];

// ---------------------------------------------------------------- file level
static void toMix(const Image&im,Codec&c){
    for(auto&p:c.src)p.init(c.PW,c.PH);
    parFor(c.PH,32,[&](int y0,int y1){ for(int y=y0;y<y1;y++)for(int x=0;x<c.PW;x++){ const u8*s=&im.rgb[3*((size_t)min(y,im.h-1)*im.w+min(x,im.w-1))]; double r=s[0],g=s[1],b=s[2];
        double Y=.299*r+.587*g+.114*b; c.src[0].at(x,y)=clampi((int)lround(Y*4),0,1023); c.src[1].at(x,y)=clampi((int)lround((b-Y)*0.564*4+512),0,1023); c.src[2].at(x,y)=clampi((int)lround((r-Y)*0.713*4+512),0,1023); } });
}
static Image fromMix(Codec&c){
    Image im; im.w=c.W; im.h=c.H; im.rgb.resize(3*(size_t)c.W*c.H);
    parFor(c.H,32,[&](int y0,int y1){ u8*o=&im.rgb[3*(size_t)y0*c.W]; for(int y=y0;y<y1;y++)for(int x=0;x<c.W;x++){ int Y=c.rec[0].at(x,y)*16384,U=c.rec[1].at(x,y)-512,V=c.rec[2].at(x,y)-512; // 14-bit fixed point
        *o++=clampi((Y+22979*V+32768)>>16,0,255); *o++=clampi((Y-5644*U-11702*V+32768)>>16,0,255); *o++=clampi((Y+29050*U+32768)>>16,0,255); } });
    return im;
}
static int stepFor(double q){ static const double A=envd("SA",0),B=envd("SB",0),C=envd("SC",0); q-=q<40?A:q<60?A+(B-A)*(q-40)/20:max(0.0,B+(C-B)*(q-60)/20-max(0.0,q-80)*C/20); return clampi((int)lround(16*4*0.55*pow(2.0,(100-q)/11.0)),8,40000); }   // quality 1..100
// Big pictures are cut into horizontal strips that are coded at the same time on different cores.
// The cut depends only on the picture size, so the file does not depend on the number of cores.
//   RGM1 = one strip, RGM2 = several strips (each with its own length), RGM3 = adds the Look block
static int stripCount(int w,int h){ int PW=(w+31)&~31, rows=((h+31)&~31)/32; return clampi((int)((i64)PW*rows*32/kStripPx),1,min(64,max(1,rows/3))); }
static void joinStrip(Codec&c,Codec&k,int y0){       // copy a finished strip into the full picture
    for(int p=0;p<3;p++) copy(k.rec[p].d.begin(),k.rec[p].d.end(),c.rec[p].d.begin()+(size_t)y0*c.PW);
    for(size_t i=0;i<k.grid.size();i++){ Leaf l=k.grid[i]; l.y+=y0; c.grid[(size_t)(y0/4)*c.GW+i]=l; } }
static u32 checksum(const Image&r){ u32 a=1,b=0; size_t i=0,n=r.rgb.size(); while(i<n){ size_t e=min(n,i+5000); for(;i<e;i++){a+=r.rgb[i];b+=a;} a%=65521;b%=65521; } return b<<16|a; }
static Look lookFor(double q){                       // tuned on a human-vision score, not on pixel error
    auto ramp=[&](double q0,double v0,double q1,double v1){ return v0+(v1-v0)*min(1.0,max(0.0,(q-q0)/(q1-q0))); };
    Look k; k.cu=(u8)envd("CU",16); k.cv=(u8)envd("CV",20); k.y0=(u8)envd("Y0",10); k.y1=(u8)envd("Y1",lround(ramp(75,30,95,16)));
    k.grain=(u8)envd("GR",lround(ramp(40,3,60,0))); k.spare=(u8)envd("CDEF",0); return k; }
#ifndef RGM_VIEW
#include "score.h"
#endif
struct Rehearsal{ double q=-1; vector<double> hurt,bits; };      // what the first look found; still good for nearby qualities of the same photo
static vector<u8> encodeImage(const Image&im,double q,Model&m,Image*out=nullptr,const vector<float>*known=nullptr,int fast=0,Rehearsal*seen=nullptr){ (void)seen;   // fast: 0 two looks (smallest file), 1 one look, 2 a rough estimate
     (void)known;(void)fast;
    Look lk=lookFor(q); int st=stepFor(q), n=stripCount(im.w,im.h); unique_ptr<Codec> c(new Codec(true,im.w,im.h,st,&m,lk)); toMix(im,*c); 
#ifndef RGM_VIEW
    if(known) c->obj=*known; else if(envd("FO",7)!=0) c->obj=findObjects(im.rgb.data(),im.w,im.h,c->PW/32,c->PH/32);
#endif
     c->objCare=envd("FO",7); c->planPrecision();
    vector<vector<u8>> part(n); vector<vector<double>> cost(n); const int rows=c->PH/32, cw=c->PW/32;
    auto run=[&](bool quick,bool dry){ c->quick=quick; c->dry=dry; const int st2=st;
        if(n==1){ c->blocks(); cost[0]=c->ctuBits; }
        else parFor(n,1,[&](int s,int){ int r0=(int)((i64)rows*s/n), r1=(int)((i64)rows*(s+1)/n); unique_ptr<Model> km(dry?nullptr:new Model()); unique_ptr<Codec> k(new Codec(true,im.w,(r1-r0)*32,st2,km.get(),lk)); k->quick=quick; k->dry=dry;
            for(int p=0;p<3;p++){ k->src[p].init(c->PW,k->PH); copy(c->src[p].d.begin()+(size_t)r0*32*c->PW,c->src[p].d.begin()+(size_t)r1*32*c->PW,k->src[p].d.begin()); }
            k->dq.assign(c->dq.begin()+r0*cw,c->dq.begin()+r1*cw); k->blocks(); if(!dry)k->C.flush(); part[s]=move(k->C.out); cost[s]=move(k->ctuBits); joinStrip(*c,*k,r0*32); });
        c->deblock(); c->dering(); c->repair(); regrow(*c); };
#ifndef RGM_VIEW
    // Two looks: a quick trial run shows which areas suffer most for the eye and which waste bytes; the real run
    // shifts precision accordingly. Areas with people, signs or objects never lose precision.
    static const double kEta=envd("ETA",1); static const bool kDry=envd("DRY",1)!=0;
    if(!fast&&kEta>0){ vector<double> hurt,bits; static const double kNearQ=envd("NEARQ",10);
        if(seen&&seen->q>0&&fabs(seen->q-q)<=kNearQ){ hurt=seen->hurt; bits=seen->bits; }
        else { run(true,kDry); Image r=fromMix(*c); lookMap(im,r,cw,rows,hurt); for(auto&z:cost)bits.insert(bits.end(),z.begin(),z.end()); c->ctuBits.clear(); if(seen){ seen->q=q; seen->hurt=hurt; seen->bits=bits; } }
        const vector<int> d0=c->dq; double a=0,wt=0; vector<double> v(d0.size());
        for(size_t i=0;i<d0.size();i++){ v[i]=log2((hurt[i]+1e-9)/(bits[i]+20)); a+=v[i]*(bits[i]+20); wt+=bits[i]+20; } a/=wt; auto keep=c->obj;
        c.reset(); if(!kDry)m=Model(m.primed); c.reset(new Codec(true,im.w,im.h,st,&m,lk)); toMix(im,*c); c->obj=move(keep); c->dq=d0;
        // then lift everything except objects until the total damage is back where it was: same look, fewer bytes
        static const double kAl=envd("AL",1.5)/6, kUp=envd("UP",6), kHk=envd("HK",1.0); vector<double> mv(d0.size()),ob(d0.size(),0.0); double H=0; for(size_t i=0;i<d0.size();i++){ mv[i]=-kEta*min(2.0,max(-2.0,v[i]-a)); if(!c->obj.empty())ob[i]=min(1.f,c->obj[i]*3); H+=hurt[i]; }
        auto at=[&](size_t i,double u){ double z=mv[i]+u; return z>0?(1-ob[i])*z:z; };
        double lo=0,hi=kUp; for(int t=0;t<20;t++){ double u=(lo+hi)/2,h=0; for(size_t i=0;i<d0.size();i++)h+=hurt[i]*exp2(at(i,u)*kAl); (h>H*kHk?hi:lo)=u; }
        for(size_t i=0;i<d0.size();i++) c->dq[i]=clampi((int)lround(d0[i]+at(i,lo)),Codec::DLO,Codec::DHI); }
#endif
    run(fast==2,false); c->C.flush();
    vector<u8> f={'R','G','M','5'}; auto v=[&](u32 x){ while(x>127){f.push_back(x|128);x>>=7;} f.push_back(x); }; v(im.w);v(im.h);v(st);
    for(u8 b:{lk.cu,lk.cv,lk.y0,lk.y1,lk.c0,lk.c1,lk.grain,lk.spare})f.push_back(b);
    v(n); if(n>1){ for(auto&p:part)v((u32)p.size()); for(auto&p:part)f.insert(f.end(),p.begin(),p.end()); }
    f.insert(f.end(),c->C.out.begin(),c->C.out.end());
    Image r=fromMix(*c); u32 ck=checksum(r); for(int i=0;i<4;i++)f.push_back(ck>>(8*i));  // checksum of the decoded picture
    if(out)*out=move(r); return f;
}
#include "v4.h"
static Image decodeImage(const vector<u8>&f){
    if(f.size()>=14&&!memcmp(f.data(),"RGM",3)&&f[3]>='1'&&f[3]<='4') return v4::decodeImage(f);
    if(f.size()<14||memcmp(f.data(),"RGM",3)||f[3]!='5') throw runtime_error("not an .rgm file"); size_t p=4,end=f.size()-4; auto v=[&]{ u32 x=0;int s=0; while(p<end){u8 b=f[p++]; x|=(u32)(b&127)<<s; s+=7; if(b<128||s>28)break;} return x; };
    u32 w=v(),h=v(),st=v(); if(!w||!h||w>65535||h>65535||(u64)w*h>200000000ull||st<1||st>40000) throw runtime_error("damaged header");
    Look lk; { if(p+8>=end) throw runtime_error("damaged header"); u8*k[8]={&lk.cu,&lk.cv,&lk.y0,&lk.y1,&lk.c0,&lk.c1,&lk.grain,&lk.spare}; for(auto x:k)*x=f[p++]; if(!lk.cu||!lk.cv||!lk.y0||!lk.y1||!lk.c0||!lk.c1) throw runtime_error("damaged header"); }
    u32 n=v(); unique_ptr<Model> m(new Model()); unique_ptr<Codec> c(new Codec(false,w,h,st,m.get(),lk));
    if(n==1){ c->C.initDec(&f[p],end-p); c->blocks(); }
    else { int rows=c->PH/32; if(n<2||n>64||(int)n>rows) throw runtime_error("damaged header");
        vector<size_t> at(n+1),len(n); size_t t=0; for(auto&l:len){ l=v(); t+=l; } if(t>end-p) throw runtime_error("file is cut short"); at[0]=p; for(u32 i=0;i<n;i++)at[i+1]=at[i]+len[i];
        parFor(n,1,[&](int s,int){ int r0=(int)((i64)rows*s/n), r1=(int)((i64)rows*(s+1)/n); unique_ptr<Model> km(new Model()); unique_ptr<Codec> k(new Codec(false,w,(r1-r0)*32,st,km.get(),lk)); k->C.initDec(f.data()+at[s],len[s]); k->blocks(); joinStrip(*c,*k,r0*32); });
        c->C.initDec(f.data()+at[n],end-at[n]); }
    c->deblock(); c->dering(); c->repair(); regrow(*c); Image r=fromMix(*c);
    u32 ck=0; for(int i=0;i<4;i++)ck|=(u32)f[end+i]<<(8*i); if(ck!=checksum(r)) throw runtime_error("checksum mismatch - file is damaged");
    return r;
}
#ifdef _WIN32
static wstring wide(const string&s){ int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0); wstring w(n?n-1:0,0); if(n>1)MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,&w[0],n); return w; }
static string narrow(const wstring&w){ int n=WideCharToMultiByte(CP_UTF8,0,w.c_str(),-1,nullptr,0,nullptr,nullptr); string s(n?n-1:0,0); if(n>1)WideCharToMultiByte(CP_UTF8,0,w.c_str(),-1,&s[0],n,nullptr,nullptr); return s; }
static FILE*openFile(const string&n,const char*m){ return _wfopen(wide(n).c_str(),wide(m).c_str()); }
#else
static FILE*openFile(const string&n,const char*m){ return fopen(n.c_str(),m); }
#endif
static vector<u8> readFile(const string&n){ FILE*f=openFile(n,"rb"); if(!f)throw runtime_error("cannot open "+n); vector<u8> d; u8 b[65536]; size_t k; while((k=fread(b,1,sizeof b,f))>0)d.insert(d.end(),b,b+k); fclose(f); return d; }
static void writeFile(const string&n,const vector<u8>&d){ FILE*f=openFile(n,"wb"); if(!f)throw runtime_error("cannot write "+n); bool ok=fwrite(d.data(),1,d.size(),f)==d.size(); ok&=fclose(f)==0; if(!ok)throw runtime_error("write failed: "+n); }
static int exifTurn(const vector<u8>&d){     // phone photos store their rotation as a tag
    if(d.size()<4||d[0]!=0xFF||d[1]!=0xD8)return 1; size_t p=2;
    while(p+4<d.size()&&d[p]==0xFF){ int t=d[p+1]; size_t n=d[p+2]<<8|d[p+3]; if(t==0xDA)break;
        if(t==0xE1&&n>=16&&p+2+n<=d.size()&&!memcmp(&d[p+4],"Exif\0\0",6)){ const u8*b=&d[p+10]; size_t L=n-8; bool le=b[0]=='I'; auto r2=[&](size_t o){return o+2>L?0:le?b[o]|b[o+1]<<8:b[o]<<8|b[o+1];}; auto r4=[&](size_t o){return le?(u32)r2(o)|(u32)r2(o+2)<<16:(u32)r2(o)<<16|(u32)r2(o+2);};
            size_t i=r4(4); int c=r2(i); for(int k=0;k<c;k++) if(r2(i+2+12*k)==0x112){ int v=r2(i+2+12*k+8); return v>=1&&v<=8?v:1; } }
        p+=2+n; } return 1; }
static Image loadImage(const string&n){
    vector<u8> d=readFile(n); int w,h,c; u8*p=stbi_load_from_memory(d.data(),(int)d.size(),&w,&h,&c,3); if(!p)throw runtime_error("cannot read picture "+n); Image a; a.w=w;a.h=h;a.rgb.assign(p,p+3*(size_t)w*h); stbi_image_free(p);
    int t=exifTurn(d); if(t==1)return a; Image b; b.w=t>4?h:w; b.h=t>4?w:h; b.rgb.resize(a.rgb.size());
    for(int y=0;y<b.h;y++)for(int x=0;x<b.w;x++){ int X=x,Y=y; switch(t){case 2:X=w-1-x;break;case 3:X=w-1-x;Y=h-1-y;break;case 4:Y=h-1-y;break;case 5:X=y;Y=x;break;case 6:X=y;Y=h-1-x;break;case 7:X=w-1-y;Y=h-1-x;break;case 8:X=w-1-y;Y=x;break;} memcpy(&b.rgb[3*((size_t)y*b.w+x)],&a.rgb[3*((size_t)Y*w+X)],3); }
    return b; }
extern "C" int jpg_encode(const unsigned char*,int,int,int,unsigned char**,unsigned long*); extern "C" void jpg_release(unsigned char*);   // mozjpeg/jpgout.c
#include <map>
#include "meta.h"
static vector<u8> makeJpg(const Image&im,int q){ u8*p=nullptr; unsigned long n=0; if(!jpg_encode(im.rgb.data(),im.w,im.h,clampi(q,1,100),&p,&n)){ jpg_release(p); throw runtime_error("could not make the JPG"); } vector<u8> d(p,p+n); jpg_release(p); return d; }
static size_t saveJpg(const string&o,const Image&im,int q,const Meta*m=nullptr,bool all=true){ auto d=makeJpg(im,q); if(m)metaIntoJpg(d,*m,all); writeFile(o,d); return d.size(); }
static void savePicture(const string&o,const Image&im,int q=40){
    auto ends=[&](const char*e){ size_t n=strlen(e); if(o.size()<n)return false; for(size_t i=0;i<n;i++) if(tolower((u8)o[o.size()-n+i])!=e[i])return false; return true; };
    int ok=ends(".bmp")?stbi_write_bmp(o.c_str(),im.w,im.h,3,im.rgb.data()):ends(".jpg")||ends(".jpeg")?saveJpg(o,im,q)>0:stbi_write_png(o.c_str(),im.w,im.h,3,im.rgb.data(),im.w*3);
    if(!ok)throw runtime_error("cannot write "+o); }
static double psnr(const Image&a,const Image&b){ double s=0; for(size_t i=0;i<a.rgb.size();i++){double d=a.rgb[i]-b.rgb[i];s+=d*d;} return s==0?99:10*log10(65025.0*a.rgb.size()/s); }
static string swapExt(const string&s,const string&e){ size_t d=s.find_last_of('.'),l=s.find_last_of("/\\"); return (d==string::npos||(l!=string::npos&&d<l)?s:s.substr(0,d))+e; }
static bool ends(const string&s,const char*e){ size_t n=strlen(e); if(s.size()<n)return false; for(size_t i=0;i<n;i++) if(tolower(s[s.size()-n+i])!=e[i])return false; return true; }
static double now(){ return chrono::duration<double>(chrono::steady_clock::now().time_since_epoch()).count(); }

static void initAll(){
#ifdef TUNE
    loadPrior();
#endif
    initTables(); initDCT(); pickCpu(); stbi_write_png_compression_level=5; stbi_write_force_png_filter=4; }

#if !defined(RGM_VIEW)&&!defined(RGM_LIB)
// every photo in a folder. Results go into a new folder inside it; the originals are never touched.
static int doFolder(const string&dir,bool jpg,double q){
    namespace fs=std::filesystem;
#ifdef _WIN32
    auto P=[](const string&s){return fs::path(wide(s));}; auto S=[](const fs::path&p){return narrow(p.wstring());};
#else
    auto P=[](const string&s){return fs::path(s);}; auto S=[](const fs::path&p){return p.string();};
#endif
    fs::path root=P(dir), out=root/P(string(jpg?"Small JPG q":"RGBMix q")+to_string((int)lround(q))); vector<string> names; vector<string> other;
    for(auto&e:fs::directory_iterator(root)){ if(!e.is_regular_file())continue; string n=S(e.path().filename()); if(ends(n,".jpg")||ends(n,".jpeg")||ends(n,".png")||ends(n,".bmp"))names.push_back(n); else if(ends(n,".heic")||ends(n,".heif")||ends(n,".webp"))other.push_back(n); }
    sort(names.begin(),names.end()); if(names.empty()&&other.empty())throw runtime_error("no photos found in "+dir); if(!names.empty())fs::create_directories(out);
    size_t A=0,B=0; int ok=0,kept=0,bad=0; vector<string> used; double t=now();
    for(size_t i=0;i<names.size();i++){ const string&n=names[i]; try{ string src=S(root/P(n)); auto d=readFile(src); Image im=loadImage(src); string base=swapExt(n,""),low=base; for(auto&c:low)c=(char)tolower((u8)c); if(find(used.begin(),used.end(),low)!=used.end()){ base+="_"+n.substr(n.find_last_of('.')+1); low=base; } used.push_back(low);
            string o=S(out/P(base+(jpg?".jpg":".rgm"))); size_t k; string note;
            Meta me=readMeta(d,im.w,im.h); if(jpg) k=saveJpg(o,im,(int)lround(q),&me); else { unique_ptr<Model> m(new Model()); auto f=encodeImage(im,q,*m); packMeta(f,me); writeFile(o,f); k=f.size(); }
            if(k>=d.size()&&jpg&&(ends(n,".jpg")||ends(n,".jpeg"))){ writeFile(o,d); k=d.size(); note="   already small, copied as it is"; kept++; }
            A+=d.size();B+=k;ok++; printf("[%zu/%zu] %s   %.0f KB -> %.0f KB  (%.0f%% smaller)%s\n",i+1,names.size(),n.c_str(),d.size()/1000.0,k/1000.0,100-100.0*k/d.size(),note.c_str());
        }catch(const exception&e){ bad++; printf("[%zu/%zu] %s   SKIPPED: %s\n",i+1,names.size(),n.c_str(),e.what()); } fflush(stdout); }
    for(auto&n:other) printf("%s   SKIPPED: this photo type cannot be read yet, convert it to JPG first\n",n.c_str());
    if(ok) printf("\n%d photos: %.2f MB -> %.2f MB  (%.0f%% smaller)  %.1fs\nSaved in: %s\n",ok,A/1e6,B/1e6,100-100.0*B/A,now()-t,S(out).c_str()); if(bad||!other.empty())printf("%d skipped\n",bad+(int)other.size()); return bad||!other.empty()?1:0; }
int main(int ac,char**av){
#ifdef _WIN32
    vector<string> keep; vector<char*> ptr; { int n=0; LPWSTR*w=CommandLineToArgvW(GetCommandLineW(),&n); if(w){ for(int i=0;i<n;i++)keep.push_back(narrow(w[i])); LocalFree(w); for(auto&k:keep)ptr.push_back(&k[0]); ptr.push_back(nullptr); ac=n; av=ptr.data(); } SetConsoleOutputCP(CP_UTF8); }
#endif
    initAll(); Codec::g_l2[0]=0; for(int i=1;i<1024;i++)Codec::g_l2[i]=log2f((float)i);
    try{
        if(const char*t=getenv("RGBMIX_THREADS")) g_threads=clampi(atoi(t),1,256);
        if(ac<2){ puts("RGBMix photo codec\n  rgbmix photo.jpg 40               compress to photo.rgm (quality 1-100, default 40)\n  rgbmix photo.rgm 40               make a small JPG, photo_q40.jpg (quality 1-100)\n  rgbmix photo.rgm new.jpg 40       the same, with your own file name\n  rgbmix photo.jpg new.jpg 40       smaller JPG straight from a JPG, PNG or BMP\n  rgbmix photo.rgm new.png          exact picture (large file)\n  rgbmix folder 40                  every photo in a folder to .rgm\n  rgbmix folder jpg 40              every photo in a folder to small JPGs\n  (on Windows you can drag a photo or a folder onto rgbmix.exe)"); return 0; }
        string a=av[1];
#ifdef TUNE
        if(a=="train"){ // train prior.h q1,q2.. files
            Model m(false); vector<Image> I; vector<vector<float>> O; for(int i=3;i<ac;i++){ I.push_back(loadImage(av[i])); auto&z=I.back(); O.push_back(findObjects(z.rgb.data(),z.w,z.h,((z.w+31)&~31)/32,((z.h+31)&~31)/32)); } double qs[]={42,28,55,35,72,48}; int rounds=(int)envd("ROUNDS",4); for(int r=0;r<rounds;r++) for(size_t i=0;i<I.size();i++) encodeImage(I[i],qs[(i+r)%6],m,nullptr,&O[i],1);
            vector<Prior> P; vector<short> X; int cap=(int)envd("CAP",24),mn=(int)envd("MINN",3); for(int t=0;t<Model::NI;t++)for(int i=0;i<(1<<Model::TB);i++){ Slot s=m.t[t][i]; if(s.n>=mn)P.push_back({t,i,s.p,(u8)min<int>(s.n/2,cap)}); } for(int v:m.w)X.push_back((short)clampi(v/16,-32767,32767));
            FILE*f=fopen(av[2],"wb"); int n[2]={(int)P.size(),(int)X.size()}; fwrite(n,4,2,f); fwrite(P.data(),sizeof(Prior),P.size(),f); fwrite(X.data(),2,X.size(),f); fclose(f); printf("%d entries\n",n[0]); return 0; }
        if(a=="export"){ vector<u8> S((size_t)Model::NI<<Model::TB,0); for(auto&p:kPriorV)S[((size_t)p.table<<Model::TB)+p.idx]=packSlot(p.p,p.n); FILE*f=fopen(av[2],"w"); fprintf(f,"static const unsigned char kStart[]={"); for(size_t i=0;i<S.size();i++)fprintf(f,"%d,%s",S[i],i%64==63?"\n":""); fprintf(f,"};\nstatic const short kMix[]={"); for(size_t i=0;i<kMixV.size();i++)fprintf(f,"%d,%s",kMixV[i],i%32==31?"\n":""); fprintf(f,"};\n"); fclose(f); return 0; }
        if(a=="find"){ Image im=loadImage(av[2]); double t=now(); auto f=findObjects(im.rgb.data(),im.w,im.h,(im.w+31)/32,(im.h+31)/32,true); fprintf(stderr,"%.2fs\n",now()-t); int cw=(im.w+31)/32; for(size_t i=0;i<f.size();i++)printf("%d%s",(int)(f[i]*9),(i+1)%cw?"":"\n"); return 0; }
        if(a=="bench"){ for(int i=3;i<ac;i++){ Image im=loadImage(av[i]); Model m; Image r; auto f=encodeImage(im,atof(av[2]),m,&r); printf("%s %zu %.4f\n",av[i],f.size(),psnr(im,r)); } return 0; }
#endif
        double t=now();
        auto isJpg=[&](const string&n){ return ends(n,".jpg")||ends(n,".jpeg"); };
        auto number=[](const char*z,double&v){ char*e; v=strtod(z,&e); return e!=z&&(!*e||!strcmp(e,"%")); };
        { std::error_code ec;
#ifdef _WIN32
          bool isDir=std::filesystem::is_directory(std::filesystem::path(wide(a)),ec);
#else
          bool isDir=std::filesystem::is_directory(a,ec);
#endif
          if(isDir){ while(a.size()>1&&(a.back()=='/'||a.back()=='\\'||a.back()=='"')&&a[a.size()-2]!=':')a.pop_back(); int i=2; bool j=ac>2&&(!strcmp(av[2],"jpg")||!strcmp(av[2],"JPG")); if(j)i++; double q=40; if(ac>i&&!number(av[i],q))throw runtime_error("use: rgbmix folder 40   or   rgbmix folder jpg 40"); if(q<1||q>100)throw runtime_error("quality must be 1-100"); return doFolder(a,j,q); } }
        double v=0; bool rgm=ends(a,".rgm"), named=ac>2&&!number(av[2],v);
        if(rgm||named){                                  // turn into a normal picture
            string o; int jq=40;
            if(named){ o=av[2]; if(ac>3&&!number(av[3],v))throw runtime_error("the quality must be a number from 1 to 100"); if(ac>3)jq=(int)lround(v); }
            else if(ac>2){ jq=(int)lround(v); o=swapExt(a,"_q"+to_string(jq)+".jpg"); }   // rgbmix photo.rgm 50
            else o=swapExt(a,".decoded.png");
            if(jq<1||jq>100)throw runtime_error("quality must be 1-100");
            if(!rgm&&!isJpg(o))throw runtime_error("to compress use: rgbmix photo.jpg 40.  To make a smaller JPG use: rgbmix photo.jpg new.jpg 50");
            if(named&&isJpg(o)){ if(FILE*f=openFile(o,"rb")){ fclose(f); throw runtime_error(o+" already exists. Choose another name, so an original photo is never lost"); } }
            size_t in=readFile(a).size(); Image im=rgm?decodeImage(readFile(a)):loadImage(a); if(isJpg(o)){ Meta me=readMeta(readFile(a),im.w,im.h); saveJpg(o,im,jq,&me); } else savePicture(o,im,jq); size_t n=readFile(o).size();
            printf("%s -> %s\n  %dx%d  input %zu  output %zu bytes",a.c_str(),o.c_str(),im.w,im.h,in,n); if(isJpg(o))printf("  JPG quality %d",jq); printf("  %.2fs\n",now()-t); return 0; }
        double q=ac>2?atof(av[2]):40; if(q<1||q>100)throw runtime_error("quality must be 1-100"); string o=ac>3?av[3]:swapExt(a,".rgm");
        size_t in=readFile(a).size(); Image im=loadImage(a),r; unique_ptr<Model> m(new Model()); auto f=encodeImage(im,q,*m,&r); packMeta(f,readMeta(readFile(a),im.w,im.h)); writeFile(o,f);
        printf("%s -> %s\n  %dx%d  raw %zu  input %zu  output %zu bytes (%.1f%% of input, %.3f bits/pixel)\n  PSNR %.2f dB  %.2fs\n",a.c_str(),o.c_str(),im.w,im.h,im.rgb.size(),in,f.size(),100.0*f.size()/in,8.0*f.size()/((double)im.w*im.h),psnr(im,r),now()-t);
    }catch(const exception&e){ fprintf(stderr,"rgbmix: %s\n",e.what()); return 1; }
    return 0;
}
#endif
