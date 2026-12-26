// Opens files made by RGBMix versions 1 to 4. Frozen: do not change anything here, or old files stop opening.
#undef kPrior
#undef kPriorN
#undef kMix
#undef kMixN
namespace v4 {
// ---------------------------------------------------------------- probability
static short g_stretch[4096]; static u16 g_squash[4096]; static float g_cost[4097];
static void initTables(){
    static bool done=false; if(done)return; done=true;
    for(int i=0;i<4096;i++){ double p=1/(1+exp(-(i-2048)/256.0)); g_squash[i]=(u16)clampi((int)floor(p*65536+0.5),24,65536-24); }
    for(int i=0;i<4096;i++){ double p=(i+0.5)/4096; g_stretch[i]=(short)clampi((int)floor(log(p/(1-p))*256+0.5),-2047,2047); }
    for(int i=0;i<=4096;i++) g_cost[i]=(float)-log2((max(i,0)+0.5)/4097.0);
}
static inline float bitCost(u32 p1,int y){ return g_cost[(y?p1:65536-p1)>>4]; }


struct Slot{ u16 p; u8 n; };
#ifndef TBITS
#define TBITS 14
#endif
#pragma pack(push,1)
struct Prior{ u8 table; u16 idx,p; u8 n; };
#pragma pack(pop)
#include "prior4.h"          // trained start state (kPrior, kPriorN, kMix, kMixN)

// Mixes several context predictions with online-trained weights
struct Model{
    static const int NI=7, TB=TBITS, NSEL1=256, NSEL2=1024;
    vector<Slot> t[NI]; vector<int> w1,w2;
    u32 ix[NI]; int st[NI+1]; int s1,s2; int p1,p2; u32 pf;
    int rate[256]; int conf[256];
    Model(bool usePrior=true){
        for(auto&v:t) v.assign(1u<<TB,Slot{32768,0});
        w1.assign(NSEL1*(NI+1),int(0.30*65536)); w2.assign(NSEL2*(NI+1),int(0.30*65536));
        for(int i=0;i<256;i++){ rate[i]=int(65536/(i+RO)); conf[i]=256*(i+1)/(i+3)+(i>30?20:0); }
        if(usePrior){
            for(int i=0;i<kPriorN;i++) t[kPrior[i].table][kPrior[i].idx]=Slot{kPrior[i].p,kPrior[i].n};
            if(kMixN==(int)(w1.size()+w2.size())) for(int i=0;i<kMixN;i++) (i<(int)w1.size()?w1[i]:w2[i-w1.size()])=kMix[i]*16;
        }
    }
    inline void set(int i,u32 a,u32 b,u32 c,u32 d){
        u32 h=(a*0x9E3779B1u)^(b*0x85EBCA77u+0x1234567u)^((c+1)*0xC2B2AE3Du); h^=h>>15; h=(h+d)*0x27D4EB2Fu; h^=h>>13; h*=0x165667B1u;
        ix[i]=h>>(32-TB);
    }
    u32 predict(int sel1,int sel2){
        i64 a=0,b=0; s1=sel1*(NI+1); s2=sel2*(NI+1);
        for(int i=0;i<NI;i++){ const Slot&s=t[i][ix[i]]; st[i]=g_stretch[s.p>>4]*conf[s.n]>>8; }
        st[NI]=128;
        for(int i=0;i<=NI;i++){ a+=(i64)w1[s1+i]*st[i]; b+=(i64)w2[s2+i]*st[i]; }
        int x=clampi(int(a>>16),-2047,2047), y=clampi(int(b>>16),-2047,2047);
        p1=g_squash[x+2048]; p2=g_squash[y+2048]; pf=g_squash[((x+y)>>1)+2048]; return pf;
    }
    void update(int bit){
        int e1=((bit<<16)-p1), e2=((bit<<16)-p2);
        for(int i=0;i<=NI;i++){ w1[s1+i]+=(st[i]*(e1>>2)+(1<<(LR-1)))>>LR; w2[s2+i]+=(st[i]*(e2>>2)+(1<<(LR-1)))>>LR; }
        for(int i=0;i<NI;i++){ Slot&s=t[i][ix[i]]; int tgt=bit?65535:0; s.p=(u16)clampi(s.p+(int)(((i64)(tgt-s.p)*rate[s.n])>>16),32,65503); if(s.n<LIM) s.n++; }
    }
    static int LIM,LR; static double RO;
};

int Model::LIM=(int)envd("LIM",160), Model::LR=(int)envd("LR",14); double Model::RO=envd("RO",1.6);

// ---------------------------------------------------------------- range coder
struct Coder{
    bool enc; u32 x1=0,x2=0xffffffff,x=0; vector<u8> out; const u8*in=nullptr; size_t n=0,pos=0; double bits=0;
    explicit Coder(bool e):enc(e){}
    void initDec(const u8*d,size_t len){ in=d;n=len;pos=0; for(int i=0;i<4;i++) x=(x<<8)|next(); }
    u8 next(){ return pos<n?in[pos++]:(pos++,0); }
    int code(int bit,u32 p1){                       // p1 = P(bit==1) in 1/65536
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
template<int N> INL void fdctN(const int*res,float*c,const float(*TH)[32],const float(*TV)[32]){
    float tmp[N*N];
    for(int y=0;y<N;y++){ float acc[N]={0}; for(int n=0;n<N;n++){ float f=(float)res[y*N+n]; for(int k=0;k<N;k++) acc[k]+=f*TH[n][k]; } memcpy(tmp+y*N,acc,sizeof acc); }
    for(int v=0;v<N;v++){ float acc[N]={0}; for(int y=0;y<N;y++){ float f=TV[y][v]; for(int k=0;k<N;k++) acc[k]+=f*tmp[y*N+k]; } memcpy(c+v*N,acc,sizeof acc); }
}
INL void fdctB(const int*res,int l,float*c,int tx){ auto*H=g_tt[tx&1][l]; auto*V=g_tt[tx>>1][l]; if(l==0)fdctN<4>(res,c,H,V); else if(l==1)fdctN<8>(res,c,H,V); else if(l==2)fdctN<16>(res,c,H,V); else fdctN<32>(res,c,H,V); }
AVX static void fdctA(const int*res,int l,float*c,int tx){ fdctB(res,l,c,tx); }
static void fdctS(const int*res,int l,float*c,int tx){ fdctB(res,l,c,tx); }
static inline void fdct(const int*res,int l,float*c,int tx=0){ if(g_avx)fdctA(res,l,c,tx); else fdctS(res,l,c,tx); }
// integer inverse; coefficients are q*step with step in 1/16 units; only u+v<=last can be non-zero
template<int N,class I> INL void idctN(const int*q,int step,int last,int*res,const int(*TH)[32],const int(*TV)[32]){
    int m=min(N-1,last); I tr[N][N];                       // tr[u][y]
    for(int u=0;u<=m;u++){ I a[N]={0}; for(int v=0;v<=m&&u+v<=last;v++){ int c=q[v*N+u]; if(!c)continue; I d=(I)c*step; for(int y=0;y<N;y++) a[y]+=d*(I)TV[v][y]; } for(int y=0;y<N;y++) tr[u][y]=(a[y]+512)>>10; }
    for(int y=0;y<N;y++){ I a[N]={0}; for(int u=0;u<=m;u++){ I d=tr[u][y]; for(int x=0;x<N;x++) a[x]+=d*(I)TH[u][x]; } for(int x=0;x<N;x++) res[y*N+x]=(int)((a[x]+(1<<19))>>20); }
}
template<class I> INL void idctB(const int*q,int step,int last,int l,int*res,int tx){ auto*H=g_ti[tx&1][l]; auto*V=g_ti[tx>>1][l]; if(l==0)idctN<4,I>(q,step,last,res,H,V); else if(l==1)idctN<8,I>(q,step,last,res,H,V); else if(l==2)idctN<16,I>(q,step,last,res,H,V); else idctN<32,I>(q,step,last,res,H,V); }
AVX static void idctA(const int*q,int step,int last,int l,int*res,int tx){ idctB<int>(q,step,last,l,res,tx); }
static void idctS(const int*q,int step,int last,int l,int*res,int tx){ idctB<int>(q,step,last,l,res,tx); }
static void idctW(const int*q,int step,int last,int l,int*res,int tx){ idctB<i64>(q,step,last,l,res,tx); }
static void idct(const int*q,int step,int last,int l,int*res,int tx=0){
    int N=4<<l; i64 s=0; for(int i=0;i<N*N;i++) s+=abs(q[i]); s*=step;
    if(s>=40000) idctW(q,step,last,l,res,tx);              // too big for 32-bit sums
    else if(g_avx) idctA(q,step,last,l,res,tx); else idctS(q,step,last,l,res,tx);
}

// ---------------------------------------------------------------- prediction
static const int kAng[35]={0,0,32,26,21,17,13,9,5,2,0,-2,-5,-9,-13,-17,-21,-26,-32,-26,-21,-17,-13,-9,-5,-2,0,2,5,9,13,17,21,26,32};
static const int kInv[35]={0,0,0,0,0,0,0,0,0,0,0,-4096,-1638,-910,-630,-482,-390,-315,-256,-315,-390,-482,-630,-910,-1638,-4096,0,0,0,0,0,0,0,0,0};
struct Refs{ int a[129]; int f[129]; };   // a[64]=corner, a[64+1..]=top, a[64-1..]=left
static void predictBlock(const Refs&R,int N,int mode,int*p){
    bool filt = mode!=1 && ((N>=16 && mode!=10&&mode!=26) || (N==8&&(mode==0||mode==2||mode==18||mode==34)));
    const int*c=(filt?R.f:R.a)+64; int lg=N==4?2:N==8?3:N==16?4:5;
    if(mode==0){ int tr=c[N+1],bl=c[-N-1]; for(int y=0;y<N;y++)for(int x=0;x<N;x++) p[y*N+x]=((N-1-x)*c[-1-y]+(x+1)*tr+(N-1-y)*c[1+x]+(y+1)*bl+N)>>(lg+1); return; }
    if(mode==1){ int s=N; for(int i=1;i<=N;i++) s+=c[i]+c[-i]; s>>=lg+1; for(int i=0;i<N*N;i++)p[i]=s;
        if(N<32){ p[0]=(c[-1]+2*s+c[1]+2)>>2; for(int i=1;i<N;i++){ p[i]=(c[1+i]+3*s+2)>>2; p[i*N]=(c[-1-i]+3*s+2)>>2; } } return; }
    bool ver=mode>=18; int ang=kAng[mode]; int buf[100]; int*r=buf+33; int sg=ver?1:-1;
    for(int i=0;i<=2*N;i++) r[i]=c[sg*i];
    if(ang<0){ int k=(N*ang)>>5; for(int i=-1;i>=k;i--) r[i]=c[-sg*((i*kInv[mode]+128)>>8)]; }
    for(int y=0;y<N;y++){ int d=(y+1)*ang, ii=d>>5, fr=d&31;
        for(int x=0;x<N;x++){ int v=fr?((32-fr)*r[x+ii+1]+fr*r[x+ii+2]+16)>>5:r[x+ii+1]; if(ver)p[y*N+x]=v; else p[x*N+y]=v; } }
}
static int satd(const int*d,int N){       // 4x4 Hadamard cost
    int s=0; for(int by=0;by<N;by+=4)for(int bx=0;bx<N;bx+=4){ int m[16];
        for(int i=0;i<4;i++){ const int*r=d+(by+i)*N+bx; int a=r[0]+r[1],b=r[0]-r[1],c=r[2]+r[3],e=r[2]-r[3]; m[i*4]=a+c;m[i*4+1]=b+e;m[i*4+2]=a-c;m[i*4+3]=b-e; }
        for(int i=0;i<4;i++){ int a=m[i]+m[4+i],b=m[i]-m[4+i],c=m[8+i]+m[12+i],e=m[8+i]-m[12+i]; s+=abs(a+c)+abs(b+e)+abs(a-c)+abs(b-e); } }
    return s/4; }

// ---------------------------------------------------------------- the codec
// How precisely each kind of detail is kept (all in 1/16). Stored in the file as one small block.
struct Look{ u8 cu=24,cv=24, y0=16,y1=16, c0=16,c1=16, grain=0, spare=0; };   // colour steps; brightness & colour weight at lowest/highest frequency
#ifdef TUNE
static int kStripPx=(int)envd("STRIP",1000000);
#else
static const int kStripPx=1000000;
#endif
typedef short px;           // pictures are 10-bit, so 16-bit storage is enough (half the memory of version 4.3)
static inline void rowIn(int*o,const px*p,int n){ for(int i=0;i<n;i++)o[i]=p[i]; }
static inline void rowOut(px*o,const int*p,int n){ for(int i=0;i<n;i++)o[i]=(px)p[i]; }
struct Plane{ int w=0,h=0; vector<px> d; void init(int W,int H,int v=0){w=W;h=H;d.assign((size_t)W*H,(px)v);} px&at(int x,int y){return d[(size_t)y*w+x];} int at(int x,int y)const{return d[(size_t)y*w+x];} };
struct Leaf{ u8 lg=0, mode=0, tx=0; int x=0,y=0; };
static const int kAlpha[17]={0,1,-1,2,-2,3,-3,4,-4,6,-6,8,-8,11,-11,15,-15};   // sixteenths

static inline int qz(int s){ return s<5?s:s<7?5:s<10?6:s<15?7:s<25?8:9; }

struct Codec{
    bool E; int W,H,PW,PH; Look K; int qw[2][4][1024]; int step[3],base; double lam[3]; vector<int> dq; int curDq=0; vector<double> focus; vector<float> obj;
    Plane src[3],rec[3],lev[3]; vector<Leaf> grid; int GW; Model* M; Coder C;
    vector<int> scan[4];
    bool noAlpha=envd("NOALPHA",0)!=0, noAlf=envd("NOALF",0)!=0, noDb=envd("NODB",0)!=0, noTx=envd("NOTX",0)!=0, kFast=envd("FAST",1)!=0;
    double kLam=envd("LAM",0.08), kB0=envd("B0",2.5), kB1=envd("B1",1.9), kBz=envd("BZ",0.12), kSplit=envd("SPL",8), kLq=envd("LQ",1.0), kDz=envd("DZ",0.44);
    Codec(bool e,int w,int h,int st,Model*m,Look lk=Look()):E(e),W(w),H(h),K(lk),M(m),C(e){
        for(int p=0;p<2;p++)for(int l=0;l<4;l++){ int N=4<<l,a=p?K.c0:K.y0,b=p?K.c1:K.y1; for(int v=0;v<N;v++)for(int u=0;u<N;u++) qw[p][l][v*N+u]=max(1,a*16+(b-a)*16*min(u+v,N)/N); }   // 1/256
        PW=(w+31)&~31; PH=(h+31)&~31; GW=PW/4; grid.assign((size_t)GW*(PH/4),Leaf());
        for(int i=0;i<3;i++){ rec[i].init(PW,PH,512); }
        base=st; setStep(0);
        for(int l=0;l<4;l++){ int N=4<<l; for(int d=2*N-2;d>=0;d--)for(int v=0;v<N;v++){ int u=d-v; if(u>=0&&u<N) scan[l].push_back(v*N+u);} }
    }
    static constexpr int DQ=8;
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
        dq.resize(cw*ch); static const double kFo=envd("FO",7);
        for(int i=0;i<cw*ch;i++) { double z=3*S*(a[i]-avg)-(focus[i]-fa); if(!obj.empty()){ double o=obj[i]; z=(1-o)*z-o*kFo*soft; } dq[i]=clampi((int)lround(z),-DQ+1,DQ-1); }
#ifdef TUNE
        if(const char*bx=getenv("BOX")){ int x0,y0,x1,y1,n; while(sscanf(bx,"%d,%d,%d,%d;%n",&x0,&y0,&x1,&y1,&n)==4){ bx+=n; for(int y=y0/32;y<=(y1-1)/32;y++)for(int x=x0/32;x<=(x1-1)/32;x++) dq[y*cw+x]=-(int)envd("BQ",5); } }
#endif
    }
    // --- bit helpers
    int bit(int y,int s1,int s2){ u32 p=M->predict(s1,s2); y=C.code(y,p); M->update(y); return y; }
    int symbol(int tag,int nb,int v,u32 a,u32 b,u32 c){          // small adaptive number, MSB first
        int node=1; for(int i=nb-1;i>=0;i--){ u32 k=tag*256+node;
            M->set(0,k,1000,0,1);M->set(1,k,1001,a,2);M->set(2,k,1002,b,3);M->set(3,k,1003,c,4);M->set(4,k,1004,a*64+b,5);M->set(5,k,1005,b*64+c,6);M->set(6,k,1006,a*4096+b*64+c,7);
            int y=bit(v>>i&1,200+tag,960+tag); node=node*2+y; } return node-(1<<nb); }
    const Leaf& leafAt(int x,int y)const{ return grid[(size_t)(y>>2)*GW+(x>>2)]; }
    static u32 morton(int x,int y){ u32 r=0; for(int i=0;i<3;i++) r|=((x>>i&1)<<(2*i))|((y>>i&1)<<(2*i+1)); return r; }
    bool avail(int px,int py,int cx,int cy)const{
        if(px<0||py<0||px>=PW||py>=PH) return false;
        int a=py>>5,b=cy>>5; if(a!=b) return a<b; a=px>>5;b=cx>>5; if(a!=b) return a<b;
        return morton((px&31)>>2,(py&31)>>2)<morton((cx&31)>>2,(cy&31)>>2); }
    void refs(const Plane&P,int x,int y,int N,Refs&R)const{
        int*a=R.a+64; bool ok[129]; bool*o=ok+64; bool any=false;
        o[0]=avail(x-1,y-1,x,y); if(o[0]) a[0]=P.at(x-1,y-1); any|=o[0];
        for(int i=0;i<2*N;i+=4){ bool t=avail(x+i,y-1,x,y),l=avail(x-1,y+i,x,y); any|=t|l; for(int j=0;j<4;j++){ o[1+i+j]=t; o[-1-i-j]=l; if(t)a[1+i+j]=P.at(x+i+j,y-1); if(l)a[-1-i-j]=P.at(x-1,y+i+j);} }
        if(!any){ for(int i=-2*N;i<=2*N;i++) a[i]=512; }
        else { int i=-2*N; while(!o[i])i++; for(int j=-2*N;j<i;j++)a[j]=a[i]; for(;i<=2*N;i++) if(!o[i])a[i]=a[i-1]; }
        int*f=R.f+64; f[-2*N]=a[-2*N]; f[2*N]=a[2*N]; for(int i=-2*N+1;i<2*N;i++) f[i]=(a[i-1]+2*a[i]+a[i+1]+2)>>2;
    }
    // --- encoder search: rough bits for a block with plain dead-zone quantiser
    double trial(const int*o,const int*p,int l,int*recOut,int tx=0){
        int N=4<<l,res[1024],q[1024]; float c[1024]; for(int i=0;i<N*N;i++)res[i]=o[i]-p[i];
        fdct(res,l,c,tx); const int*w=qw[0][l]; double s0=step[0]/4096.0,D=0,bits=1; int last=-1;
        for(int v=0;v<N;v++)for(int u=0;u<N;u++){ float a=fabsf(c[v*N+u]); int k=(int)(a/(s0*w[v*N+u])+kDz); q[v*N+u]=c[v*N+u]<0?-k:k; if(k&&u+v>last)last=u+v; }
        for(int v=0;v<N;v++)for(int u=0;u<N;u++){ int k=abs(q[v*N+u]); double e=fabs(c[v*N+u])-k*s0*w[v*N+u]; D+=e*e; if(k) bits+=kB0+kB1*g_l2[min(k,1023)]; else if(u+v<=last) bits+=kBz; }
        if(last>=0) bits+=2.5;
        if(recOut){ if(last>=0){ int r[1024]; weigh(q,0,l,step[0],last); idct(q,1,last,l,r,tx); for(int i=0;i<N*N;i++)recOut[i]=clampi(p[i]+r[i],0,1023);} else memcpy(recOut,p,N*N*sizeof(int)); }
        return D+lam[0]*bits;
    }
    static float g_l2[1024];
    void weigh(int*q,int p,int l,int st,int last)const{ int N=4<<l; const int*w=qw[p][l]; for(int v=0;v<N&&v<=last;v++)for(int u=0;u<N&&u+v<=last;u++){ int&z=q[v*N+u]; if(z){ i64 t=((i64)abs(z)*st*w[v*N+u]+128)>>8; t=min<i64>(t,1<<28); z=z<0?-(int)t:(int)t; } } }
    // returns cost, leaves best reconstruction in rec[0], writes tree into 'tree'
    double search(int x,int y,int l,vector<Leaf>&tree){
        int N=4<<l; int o[1024]; for(int j=0;j<N;j++) rowIn(o+j*N,&src[0].at(x,y+j),N);
        Refs R; refs(rec[0],x,y,N,R);
        int lm=x?leafAt(x-1,y).mode:1, tm=y?leafAt(x,y-1).mode:1;
        pair<double,int> cand[35]; int p[1024],d[1024]; double sl=sqrt(lam[0])*0.9;
        // try every 4th direction, then close in around the best two
        for(auto&k:cand)k={1e30,0}; bool seen[35]={0};
        auto tryMode=[&](int m){ if(m<0||m>34||seen[m])return; seen[m]=true; predictBlock(R,N,m,p); for(int i=0;i<N*N;i++)d[i]=o[i]-p[i]; double mb=(m==lm||m==tm)?1.8:m<2?2.8:5.2; cand[m]={satd(d,N)+sl*mb,m}; };
        if(kFast){ tryMode(0);tryMode(1);tryMode(lm);tryMode(tm); for(int m=2;m<35;m+=4)tryMode(m); for(int stp=2;stp;stp--){ int a=-1,b=-1; for(int m=2;m<35;m++) if(seen[m]){ if(a<0||cand[m].first<cand[a].first){b=a;a=m;} else if(b<0||cand[m].first<cand[b].first)b=m; } tryMode(a-stp);tryMode(a+stp);tryMode(b-stp);tryMode(b+stp); } }
        else for(int m=0;m<35;m++)tryMode(m);
        int K=l<=1?4:3; partial_sort(cand,cand+K,cand+35);
        double best=1e30; int bm=0; vector<int> br(N*N),tr(N*N);
        for(int k=0;k<K;k++){ if(cand[k].first>=1e30)break; int m=cand[k].second; if(k&&cand[k].first>cand[0].first*1.25)break; predictBlock(R,N,m,p); double mb=(m==lm||m==tm)?1.8:m<2?2.8:5.2; double J=trial(o,p,l,tr.data())+lam[0]*mb; if(J<best){best=J;bm=m;br.swap(tr);} }
        int bt=0; if(!noTx){ predictBlock(R,N,bm,p); for(int tx=3;tx>0;tx--){ double J=trial(o,p,l,tr.data(),tx)+lam[0]*(tx==3?1.0:1.8)+modeBits(bm,lm,tm)*lam[0]; if(J<best){best=J;bt=tx;br.swap(tr);} } }
        Leaf lf; lf.tx=bt; lf.lg=l; lf.mode=bm; lf.x=x; lf.y=y;
        if(l>0){
            double js=lam[0]*kSplit; vector<Leaf> t2; int h=N/2;
            for(int k=0;k<4&&js<best;k++) js+=search(x+(k&1)*h,y+(k>>1)*h,l-1,t2);
            if(js<best){ tree.insert(tree.end(),t2.begin(),t2.end()); return js; }
        }
        for(int j=0;j<N;j++) rowOut(&rec[0].at(x,y+j),&br[j*N],N);
        mark(lf); tree.push_back(lf); return best;
    }
    static double modeBits(int m,int lm,int tm){ return (m==lm||m==tm)?1.8:m<2?2.8:5.2; }
    void mark(const Leaf&lf){ int n=1<<lf.lg; for(int j=0;j<n;j++)for(int i=0;i<n;i++) grid[(size_t)((lf.y>>2)+j)*GW+(lf.x>>2)+i]=lf; }
    // --- coefficient coding. enc: c = wanted coefficients (float), chooses levels by true cost
    int coefs(int pl,Leaf&lf,const float*c,int*q){
        int l=lf.lg,N=4<<l,x=lf.x,y=lf.y; memset(q,0,N*N*sizeof(int));
        const Leaf*L=x?&leafAt(x-1,y+N/2-1):nullptr,*T=y?&leafAt(x+N/2-1,y-1):nullptr;
        if(L&&!avail(x-1,y+N/2-1,x,y))L=nullptr;
        const int*w=qw[pl?1:0][l]; double s0=step[pl]/4096.0; int last=-1;
        if(E) for(int v=0;v<N;v++)for(int u=0;u<N;u++) if(fabsf(c[v*N+u])/(s0*w[v*N+u])>(u+v>last?0.66:0.6)) last=max(last,u+v);
        if(E&&last>=0){ // drop a tail that costs more than it is worth
            for(;last>=0;){ double g=0; int cnt=0; for(int v=max(0,last-N+1);v<=min(N-1,last);v++){ double a=fabs(c[v*N+last-v]),s=s0*w[v*N+last-v]; int k=(int)(a/s+0.4); if(k){ cnt++; double e=a-k*s; g+=a*a-e*e; } } double cost=lam[pl]*(cnt*(5.5)+0.3*min(last+1,2*N-1-last)); if(g>cost)break; last--; } }
        int le=L?min(3,blockLast(pl,*L)):0, te=T?min(3,blockLast(pl,*T)):0;
        int yl=pl?min(3,blockLast(0,lf)):0, ul=pl==2?min(3,blockLast(1,lf)):0;
        int tag=1+pl; int cl= last<0?0:last+1;
        int nz=symbol(tag,1,cl>0,l*4+min(le+te,3)+(pl?16*0:0),yl*4+ul,le*4+te);
        if(!nz) return -1;
        if(!pl) lf.tx=symbol(41,2,lf.tx,lf.mode,l,0);
        last=symbol(4+pl*4+l,3+l,cl-1,le*4+te,yl*4+ul,0);
        int mc=lf.mode<2?0:lf.mode<10?1:lf.mode<18?2:lf.mode<27?3:4, pc=pl?1:0;
        int PWl=PW;
        #undef QA
        #define QA(uu,vv) ((uu)<N&&(vv)<N?abs(q[(vv)*N+(uu)]):0)
        for(int id:scan[l]){ int u=id%N,v=id/N; if(u+v>last)continue;
            int r=QA(u+1,v),b=QA(u,v+1),rb=QA(u+1,v+1),r2=QA(u+2,v),b2=QA(u,v+2);
            int a1=r+b, a2=min(r+b+rb+r2+b2,60), wsum=2*(r+b)+rb+r2+b2;
            int nb=0; if(L){ int m=4<<L->lg; nb+=min<int>(20,lev[pl].at(L->x+min(m-1,u*m/N),L->y+v*m/N)); } if(T){ int m=4<<T->lg; nb+=min<int>(20,lev[pl].at(T->x+u*m/N,T->y+v*m/N)); }
            int yc=pl?min<int>(9,lev[0].at(x+u,y+v)):0, uc=pl==2?min<int>(9,lev[1].at(x+u,y+v)):0;
            int yn=0; if(pl){ const px*yp=&lev[0].at(x,y); yn=(u+1<N?yp[v*PWl+u+1]:0)+(v+1<N?yp[(v+1)*PWl+u]:0)+(u?yp[v*PWl+u-1]:0)+(v?yp[(v-1)*PWl+u]:0); yn=qz(min(yn,40)); }
            int dg=u+v, pu=min(u*8/N,7), pv=min(v*8/N,7), left=min(last-dg,7);
            u32 k1=l*3+pl, k2=min(dg,15);
            auto setc=[&](int k){ u32 kk=k<9?k:9;
                M->set(0,kk,k1*16+k2,min(a2,30),11);
                M->set(1,kk,k1,(u32)(min(u,15)*16+min(v,15))*8+left,12);
                M->set(2,kk,pl*64+qz(nb)*4+(l>1),qz(wsum)*16+min(k2,9u),13);
                M->set(3,kk,k1*8+mc,pu*64+pv*8+min(a1,7),14);
                M->set(4,kk,pl*1024+yc*100+uc*10+yn,min(a2,12)*4+min(dg/2,3),15);
                M->set(5,kk,k1*32+min(r,5)*6+min(b,5),min(rb,3)*16+min(r2,3)*4+min(b2,3),16);
                M->set(6,kk,pl*2+(dg==0),min(wsum,40)*32+qz(nb)*3+min(left,2),17); };
            auto s1=[&](int k){ return min(k,7)*12+k1; }; auto s2=[&](int k){ return min(k,3)*200+qz(a2)*20+ (int)min(k2/2,4u)*4/2*2 + pc; };
            int lvl=0,neg=0;
            if(E){ double a=fabs(c[id]),s=s0*w[id]; neg=c[id]<0; int hi=(int)(a/s+0.5);
                if(hi){ int lo=max(0,hi-(hi<=2?2:1)); double bestJ=1e30,acc=0; int H2=min(hi,14);
                    if(hi>14){ lvl=hi; } else { 
                    for(int k=0;k<=H2;k++){ float c0,c1; if(k<14){ setc(k); u32 p=M->predict(s1(k),s2(k)); c1=bitCost(p,1); c0=bitCost(p,0);} else {c0=2;c1=2;}
                        if(k>=lo){ double e=a-k*s; double J=e*e+kLq*lam[pl]*(acc+c0+(k?1:0)); if(J<bestJ){bestJ=J;lvl=k;} } acc+=c1; } } } }
            int k=0; for(;k<14;k++){ setc(k); if(!bit(lvl>k,s1(k),s2(k)))break; }
            if(k==14){ int ex=E?lvl-14:0; int nbk=0; if(E) while((ex+1)>>(nbk+1)) nbk++; nbk=symbol(16+pl,4,nbk,0,0,0); int val=1; for(int i=nbk-1;i>=0;i--) val=val*2+C.code((ex+1)>>i&1,32768); lvl=14+val-1; } else lvl=k;
            if(lvl){ neg=C.code(neg,32768); q[id]=neg?-lvl:lvl; }
        }
        return last;
    }
    int blockLast(int pl,const Leaf&b)const{ // cheap activity measure of a coded block
        int s=0; int N=4<<b.lg; int m=min(N,4); for(int j=0;j<m;j++)for(int i=0;i<m;i++) s+=min(2,lev[pl].at(b.x+i,b.y+j)); return s==0?0:s<4?1:s<12?2:3; }
    void finish(int pl,const Leaf&lf,const int*p,const int*q,int last){
        int N=4<<lf.lg,r[1024]; if(last>=0){ int z[1024]; memcpy(z,q,N*N*sizeof(int)); weigh(z,pl?1:0,lf.lg,step[pl],last); idct(z,1,last,lf.lg,r,pl?0:lf.tx); } else memset(r,0,N*N*sizeof(int));
        for(int j=0;j<N;j++)for(int i=0;i<N;i++){ rec[pl].at(lf.x+i,lf.y+j)=clampi(p[j*N+i]+r[j*N+i],0,1023); lev[pl].at(lf.x+i,lf.y+j)=(px)min(32767,abs(q[j*N+i])); }
    }
    static void addAlpha(const int*ref,int N,int al,int*p){ i64 s=0; for(int i=0;i<N*N;i++)s+=ref[i]; int m=(int)((s+N*N/2)/(N*N)); for(int i=0;i<N*N;i++){ int d=al*(ref[i]-m); p[i]=clampi(p[i]+((d+8)>>4),0,1023);} }
    static int fitAlpha(const int*tgt,const int*p,const int*ref,int N){ double sr=0,st=0,srr=0,srt=0; int n=N*N; for(int i=0;i<n;i++){ double t=tgt[i]-p[i],r=ref[i]; sr+=r;st+=t;srr+=r*r;srt+=r*t; } double v=srr-sr*sr/n; if(v<n*2)return 0; double a=16*(srt-sr*st/n)/v; int b=0; for(int k=1;k<17;k++) if(fabs(kAlpha[k]-a)<fabs(kAlpha[b]-a))b=k; return b; }
    // code one block: brightness, then the colour mixes
    void leaf(Leaf&lf){
        int l=lf.lg,N=4<<l,x=lf.x,y=lf.y,p[1024],q[1024],res[1024]; float c[1024]; Refs R;
        int lm=x?leafAt(x-1,y).mode:1, tm=y?leafAt(x,y-1).mode:1;
        // mode: same as left? same as top? else explicit
        int f=symbol(20,1,lf.mode==lm,lm==tm,lm<2?lm:2,l); if(f) lf.mode=lm; else {
            int g=lm!=tm?symbol(21,1,lf.mode==tm,lm<2?lm:2,tm<2?tm:2,l):0; if(g) lf.mode=tm; else lf.mode=symbol(22,6,lf.mode,lm,tm,l); if(lf.mode>34) throw runtime_error("damaged file"); }
        mark(lf);
        refs(rec[0],x,y,N,R); predictBlock(R,N,lf.mode,p);
        if(E){ for(int j=0;j<N;j++)for(int i=0;i<N;i++)res[j*N+i]=src[0].at(x+i,y+j)-p[j*N+i]; fdct(res,l,c,lf.tx); }
        int last=coefs(0,lf,c,q); finish(0,lf,p,q,last);
        int Yr[1024],Ur[1024],o[1024]; for(int j=0;j<N;j++) rowIn(Yr+j*N,&rec[0].at(x,y+j),N);
        int um=0;
        for(int pl=1;pl<3;pl++){
            refs(rec[pl],x,y,N,R); int pi[1024],pd[1024]; predictBlock(R,N,lf.mode,pi); predictBlock(R,N,1,pd);
            // recipe 0: directional; 1..16 dc + alpha*Y; 17..32 (V only) dc + alpha*U
            int rc=0;
            auto build=[&](int rr,int*out){ if(rr==0){ memcpy(out,pi,sizeof(int)*N*N); return; } if(rr==33){ memcpy(out,pd,sizeof(int)*N*N); return; } memcpy(out,pd,sizeof(int)*N*N); addAlpha(rr<=16?Yr:Ur,N,kAlpha[rr<=16?rr:rr-16],out); };
            if(E){ for(int j=0;j<N;j++) rowIn(o+j*N,&src[pl].at(x,y+j),N);
                int cand[4]={0},n=1; if(lf.mode!=1)cand[n++]=33; if(!noAlpha){ int a=fitAlpha(o,pd,Yr,N); if(a)cand[n++]=a; if(pl==2){ a=fitAlpha(o,pd,Ur,N); if(a)cand[n++]=16+a; } }
                double b=1e30; double sl=sqrt(lam[pl]); for(int k=0;k<n;k++){ int t[1024]; build(cand[k],t); for(int i=0;i<N*N;i++)res[i]=o[i]-t[i]; double J=satd(res,N)+sl*(cand[k]==0?1:cand[k]==33?3:4.5); if(J<b){b=J;rc=cand[k];} } }
            int kind=rc==0?0:rc==33?1:rc<=16?2:3; int cx=x?chroma[pl][(size_t)(y>>2)*GW+(x>>2)-1]:0, cy=y?chroma[pl][(size_t)((y>>2)-1)*GW+(x>>2)]:0;
            auto kd=[](int r){return r==0?0:r==33?1:r<=16?2:3;};
            kind=symbol(23+pl,2,kind,kd(cx)*4+kd(cy),(pl==2?kd(um)*4:0)+min(3,l),pl);
            if(kind<2) rc=kind?33:0; else { int a=rc>16?rc-17:rc-1; int px=kd(cx)==kind?(cx-1)%16+1:0,py=kd(cy)==kind?(cy-1)%16+1:0; a=symbol(26+pl+(kind==3),4,a,px,py,kind==2&&pl==2&&kd(um)==2?um:0); rc=a+1+(kind==3?16:0); }
            if(pl==1)um=rc; int n4=1<<l; for(int j=0;j<n4;j++)for(int i=0;i<n4;i++)chroma[pl][(size_t)((y>>2)+j)*GW+(x>>2)+i]=rc;
            build(rc,p);
            if(E){ for(int i=0;i<N*N;i++)res[i]=o[i]-p[i]; fdct(res,l,c); }
            last=coefs(pl,lf,c,q); finish(pl,lf,p,q,last);
            if(pl==1) for(int j=0;j<N;j++) rowIn(Ur+j*N,&rec[1].at(x,y+j),N);
        }
    }
    vector<u8> chroma[3];
    void node(int x,int y,int l,const vector<Leaf>*tree,size_t&pos){
        int N=4<<l; int split=0;
        if(l>0){ if(E) split=(*tree)[pos].lg<l; int a=x?leafAt(x-1,y).lg:l, b=y?leafAt(x,y-1).lg:l; split=symbol(30,1,split,l*4+(a<l)+(b<l),a*4+b,l); }
        if(split){ for(int k=0;k<4;k++) node(x+(k&1)*N/2,y+(k>>1)*N/2,l-1,tree,pos); return; }
        Leaf lf; if(E) lf=(*tree)[pos++]; lf.lg=l; lf.x=x; lf.y=y; leaf(lf);
    }
    void blocks(){
        for(auto&l:lev)l.init(PW,PH,0);
        chroma[1].assign(grid.size(),0); chroma[2].assign(grid.size(),0);
        int cw=PW/32; vector<int> dd(cw+1,DQ);
        for(int y=0;y<PH;y+=32)for(int x=0;x<PW;x+=32){ vector<Leaf> tr; size_t pos=0; int i=x/32; int lf=x?dd[i-1]:dd[i]; int d=symbol(40,4,E?dq[(size_t)y/32*cw+i]+DQ:0,(lf+dd[i])/2,lf,dd[i]); dd[i]=d; setStep(d-DQ); if(E) search(x,y,3,tr); node(x,y,3,&tr,pos); if(!E&&C.pos>C.n+64) throw runtime_error("file is cut short"); }
    }
    // --- smooth block seams
    void deblock(){
        setStep(0); if(noDb)return;
        for(int pl=0;pl<3;pl++){ int S=step[pl]; int tcBase=S*kTc/2048, beta=S*kBeta/256; if(!tcBase)continue; Plane&P=rec[pl];
            for(int dir=0;dir<2;dir++) parFor(dir?PW/4:PH/4,16,[&](int b0,int b1){ int y0=dir?0:b0*4,y1=dir?PH:b1*4,x0=dir?b0*4:0,x1=dir?b1*4:PW; for(int y=y0;y<y1;y+=4)for(int x=x0;x<x1;x+=4){
                const Leaf&b=leafAt(x,y); if(dir==0?(x==0||b.x!=x):(y==0||b.y!=y))continue; const Leaf&a=dir==0?leafAt(x-1,y):leafAt(x,y-1);
                int dx=dir==0?1:0,dy=1-dx; int big=min(a.lg,b.lg);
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
static int stepFor(double q){ return clampi((int)lround(16*4*0.55*pow(2.0,(100-q)/11.0)),8,40000); }   // quality 1..100
// Big pictures are cut into horizontal strips that are coded at the same time on different cores.
// The cut depends only on the picture size, so every machine writes the same file.
//   RGM1 = one strip, RGM2 = several strips (each with its own length), RGM3 = adds the Look block
static int stripCount(int w,int h){ int PW=(w+31)&~31, rows=((h+31)&~31)/32; return clampi((int)((i64)PW*rows*32/kStripPx),1,min(64,max(1,rows/3))); }
static void joinStrip(Codec&c,Codec&k,int y0){       // copy a finished strip into the full picture
    for(int p=0;p<3;p++) copy(k.rec[p].d.begin(),k.rec[p].d.end(),c.rec[p].d.begin()+(size_t)y0*c.PW);
    for(size_t i=0;i<k.grid.size();i++){ Leaf l=k.grid[i]; l.y+=y0; c.grid[(size_t)(y0/4)*c.GW+i]=l; } }
static u32 checksum4(const Image&r){ u32 a=1,b=0; size_t i=0,n=r.rgb.size(); while(i<n){ size_t e=min(n,i+5000); for(;i<e;i++){a+=r.rgb[i];b+=a;} a%=65521;b%=65521; } return b<<16|a; }
static Image decodeImage(const vector<u8>&f){
    static const bool ready=[]{ initTables(); initDCT(); Codec::g_l2[0]=0; for(int i=1;i<1024;i++)Codec::g_l2[i]=log2f((float)i); return true; }(); (void)ready;
    if(f.size()<14||memcmp(f.data(),"RGM",3)||f[3]<'1'||f[3]>'4') throw runtime_error("not an .rgm file"); size_t p=4,end=f.size()-4; auto v=[&]{ u32 x=0;int s=0; while(p<end){u8 b=f[p++]; x|=(u32)(b&127)<<s; s+=7; if(b<128||s>28)break;} return x; };
    u32 w=v(),h=v(),st=v(); if(!w||!h||w>65535||h>65535||(u64)w*h>200000000ull||st<1||st>40000) throw runtime_error("damaged header");
    Look lk; if(f[3]>='3'){ if(p+8>=end) throw runtime_error("damaged header"); u8*k[8]={&lk.cu,&lk.cv,&lk.y0,&lk.y1,&lk.c0,&lk.c1,&lk.grain,&lk.spare}; for(auto x:k)*x=f[p++]; if(!lk.cu||!lk.cv||!lk.y0||!lk.y1||!lk.c0||!lk.c1) throw runtime_error("damaged header"); }
    u32 n=f[3]=='1'?1:v(); unique_ptr<Model> m(new Model()); unique_ptr<Codec> c(new Codec(false,w,h,st,m.get(),lk));
    if(n==1){ c->C.initDec(&f[p],end-p); c->blocks(); }
    else { int rows=c->PH/32; if(n<2||n>64||(int)n>rows) throw runtime_error("damaged header");
        vector<size_t> at(n+1),len(n); size_t t=0; for(auto&l:len){ l=v(); t+=l; } if(t>end-p) throw runtime_error("file is cut short"); at[0]=p; for(u32 i=0;i<n;i++)at[i+1]=at[i]+len[i];
        parFor(n,1,[&](int s,int){ int r0=(int)((i64)rows*s/n), r1=(int)((i64)rows*(s+1)/n); unique_ptr<Model> km(new Model()); unique_ptr<Codec> k(new Codec(false,w,(r1-r0)*32,st,km.get(),lk)); k->C.initDec(f.data()+at[s],len[s]); k->blocks(); joinStrip(*c,*k,r0*32); });
        c->C.initDec(f.data()+at[n],end-at[n]); }
    c->deblock(); c->dering(); c->repair(); regrow(*c); Image r=fromMix(*c);
    u32 ck=0; for(int i=0;i<4;i++)ck|=(u32)f[end+i]<<(8*i); if(ck!=checksum4(r)) throw runtime_error("checksum mismatch - file is damaged");
    return r;
}

}
