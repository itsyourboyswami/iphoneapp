#pragma once
// SSIMULACRA2 (Cloudinary, BSD-3-Clause): how good a picture looks next to its original.
// 100 = identical, 90 = cannot tell, 70 = high, 50 = medium, 30 = low.
static const double kS2W[108]={0.0,0.0007376606707406586,0.0,0.0,0.0007793481682867309,0.0,0.0,0.0004371155730107379,0.0,1.1041726426657346,0.00066284834129271,0.00015231632783718752,0.0,0.0016406437456599754,0.0,1.8422455520539298,11.441172603757666,0.0,0.0007989109436015163,0.000176816438078653,0.0,1.8787594979546387,10.94906990605142,0.0,0.0007289346991508072,0.9677937080626833,0.0,0.00014003424285435884,0.9981766977854967,0.00031949755934435053,0.0004550992113792063,0.0,0.0,0.0013648766163243398,0.0,0.0,0.0,0.0,0.0,7.466890328078848,0.0,17.445833984131262,0.0006235601634041466,0.0,0.0,6.683678146179332,0.00037724407979611296,1.027889937768264,225.20515300849274,0.0,0.0,19.213238186143016,0.0011401524586618361,0.001237755635509985,176.39317598450694,0.0,0.0,24.43300999870476,0.28520802612117757,0.0004485436923833408,0.0,0.0,0.0,34.77906344483772,44.835625328877896,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0,0.0008680556573291698,0.0,0.0,0.0,0.0,0.0,0.0005313191874358747,0.0,0.00016533814161379112,0.0,0.0,0.0,0.0,0.0,0.0004179171803251336,0.0017290828234722833,0.0,0.0020827005846636437,0.0,0.0,8.826982764996862,23.19243343998926,0.0,95.1080498811086,0.9863978034400682,0.9834382792465353,0.0012286405048278493,171.2667255897307,0.9807858872435379,0.0,0.0,0.0,0.0005130064588990679,0.0,0.00010854057858411537};
struct F3{ int w=0,h=0; vector<float> c[3]; };
static void s2Linear(const Image&im,F3&o){ static const array<float,256> lut=[]{ array<float,256> lut; for(int i=0;i<256;i++){ double v=i/255.0; lut[i]=(float)(v<=0.04045?v/12.92:pow((v+0.055)/1.055,2.4)); } return lut; }(); o.w=im.w;o.h=im.h; size_t n=(size_t)im.w*im.h; for(int k=0;k<3;k++){ o.c[k].resize(n); const u8*s=im.rgb.data()+k; for(size_t i=0;i<n;i++)o.c[k][i]=lut[s[3*i]]; } }
INL float cbrtq(float x){ union{float f;int i;}u; u.f=x; u.i=u.i/3+709921077; float y=u.f; y=y*(y*y*y+2*x)/(2*y*y*y+x); y=y*(y*y*y+2*x)/(2*y*y*y+x); return y; }     // two Halley steps, error below one part in a million
static void s2Xyb(const F3&l,F3&o){ o.w=l.w;o.h=l.h; size_t n=(size_t)l.w*l.h; for(auto&c:o.c)c.resize(n); const float b=0.0037930732552754493f, cb=cbrtf(b);
    parFor((int)n,65536,[&](int i0,int i1){ for(int i=i0;i<i1;i++){ float r=l.c[0][i],g=l.c[1][i],u=l.c[2][i]; float a=cbrtq(max(0.f,0.30f*r+0.622f*g+0.078f*u+b))-cb, m=cbrtq(max(0.f,0.23f*r+0.692f*g+0.078f*u+b))-cb, s=cbrtq(max(0.f,0.24342268924547819f*r+0.20476744424496821f*g+0.5518098665095536f*u+b))-cb; float x=0.5f*(a-m),y=0.5f*(a+m); o.c[2][i]=s-y+0.55f; o.c[0][i]=x*14+0.42f; o.c[1][i]=y+0.01f; } }); }
static void s2Half(const F3&a,F3&o){ o.w=(a.w+1)/2;o.h=(a.h+1)/2; for(int k=0;k<3;k++){ o.c[k].resize((size_t)o.w*o.h); for(int y=0;y<o.h;y++)for(int x=0;x<o.w;x++){ int x1=min(2*x+1,a.w-1),y1=min(2*y+1,a.h-1); const float*p=&a.c[k][(size_t)2*y*a.w],*q=&a.c[k][(size_t)y1*a.w]; o.c[k][(size_t)y*o.w+x]=0.25f*(p[2*x]+p[x1]+q[2*x]+q[x1]); } } }
static void s2Blur(const float*s,int w,int h,vector<float>&o,vector<float>&t){
#ifdef __clang__
#pragma clang fp contract(fast)
#endif
 static const array<float,6> g=[]{ array<float,6> g; double e=0; for(int i=0;i<6;i++){ g[i]=(float)exp(-i*i/4.5); e+=i?2*g[i]:g[i]; } for(auto&v:g)v/=(float)e; return g; }(); o.resize((size_t)w*h); t.resize((size_t)w*h);
    for(int y=0;y<h;y++){ const float*p=s+(size_t)y*w; float*q=&t[(size_t)y*w]; for(int x=0;x<w;x++)q[x]=g[0]*p[x]; for(int k=1;k<6;k++){ for(int x=k;x<w;x++)q[x]+=g[k]*p[x-k]; for(int x=0;x<w-k;x++)q[x]+=g[k]*p[x+k]; } }
    auto R=[&](int y){ y=y<0?-1-y:y>=h?2*h-1-y:y; return clampi(y,0,h-1); };
    for(int y=0;y<h;y++){ float*q=&o[(size_t)y*w]; const float*p=&t[(size_t)y*w]; for(int x=0;x<w;x++)q[x]=g[0]*p[x]; for(int k=1;k<6;k++){ const float*a=&t[(size_t)R(y-k)*w],*b=&t[(size_t)R(y+k)*w]; for(int x=0;x<w;x++)q[x]+=g[k]*(a[x]+b[x]); } } }
static double lookScore(const Image&A,const Image&B){
    F3 la,lb; s2Linear(A,la); s2Linear(B,lb); double m[6][3][6]={{{0}}}; int ns=0;
    for(int sc=0;sc<6;sc++){ if(la.w<8||la.h<8)break; F3 a,b; s2Xyb(la,a); s2Xyb(lb,b); int w=la.w,h=la.h; size_t n=(size_t)w*h;
        parFor(3,1,[&](int k,int){ const float*x=a.c[k].data(),*y=b.c[k].data(); vector<float> p(n),t,s11,s22,s12,m1,m2; for(size_t i=0;i<n;i++)p[i]=x[i]*x[i]; s2Blur(p.data(),w,h,s11,t); for(size_t i=0;i<n;i++)p[i]=y[i]*y[i]; s2Blur(p.data(),w,h,s22,t); for(size_t i=0;i<n;i++)p[i]=x[i]*y[i]; s2Blur(p.data(),w,h,s12,t); s2Blur(x,w,h,m1,t); s2Blur(y,w,h,m2,t);
            double e[6]={0}; for(size_t i=0;i<n;i++){ float u=m1[i],v=m2[i]; float d=1-(1-(u-v)*(u-v))*(2*(s12[i]-u*v)+0.0009f)/((s11[i]-u*u)+(s22[i]-v*v)+0.0009f); if(d<0)d=0; double q=(double)d*d; e[0]+=d;e[1]+=q*q; float z=(1+fabsf(y[i]-v))/(1+fabsf(x[i]-u))-1; if(z>0){ q=(double)z*z; e[2]+=z;e[3]+=q*q; } else { q=(double)z*z; e[4]-=z;e[5]+=q*q; } }
            for(int j=0;j<6;j++) m[sc][k][j]=j&1?sqrt(sqrt(e[j]/n)):e[j]/n; });
        ns++; if(sc<5){ F3 h1,h2; s2Half(la,h1); s2Half(lb,h2); la=move(h1); lb=move(h2); } }
    double s=0; int i=0; for(int c=0;c<3;c++)for(int sc=0;sc<ns;sc++)for(int n=0;n<2;n++){ s+=kS2W[i++]*fabs(m[sc][c][n]); s+=kS2W[i++]*fabs(m[sc][c][2+n]); s+=kS2W[i++]*fabs(m[sc][c][4+n]); }
    s*=0.9562382616834844; s=2.326765642916932*s-0.020884521182843837*s*s+6.248496625763138e-05*s*s*s; return s>0?100-10*pow(s,0.6276336467831387):100; }

// How much each 32x32 area adds to the total damage seen by the eye. Works in tiles, so big photos need little memory.
static void lookMap(const Image&A,const Image&B,int cw,int ch,vector<double>&E){
    const int T=512,Mg=32,tx=(A.w+T-1)/T,ty=(A.h+T-1)/T; int ns=0; { int w=min(A.w,T),h=min(A.h,T); while(ns<6&&w>=8&&h>=8){ns++;w=(w+1)/2;h=(h+1)/2;} }
    vector<array<float,108>> S((size_t)cw*ch); for(auto&z:S)z.fill(0); 
    parFor(tx*ty,1,[&](int t,int){ int x0=t%tx*T,y0=t/tx*T,x1=min(A.w,x0+T),y1=min(A.h,y0+T),l=max(0,x0-Mg),u=max(0,y0-Mg),R=min(A.w,x1+Mg),D=min(A.h,y1+Mg); Image a,b; a.w=b.w=R-l;a.h=b.h=D-u; a.rgb.resize((size_t)3*a.w*a.h); b.rgb.resize(a.rgb.size());
        for(int y=u;y<D;y++){ memcpy(&a.rgb[(size_t)3*(y-u)*a.w],&A.rgb[3*((size_t)y*A.w+l)],3*a.w); memcpy(&b.rgb[(size_t)3*(y-u)*a.w],&B.rgb[3*((size_t)y*A.w+l)],3*a.w); }
        F3 la,lb; s2Linear(a,la); s2Linear(b,lb);
        for(int sc=0;sc<ns&&la.w>=8&&la.h>=8;sc++){ F3 p,q; s2Xyb(la,p); s2Xyb(lb,q); int w=la.w,h=la.h; size_t n=(size_t)w*h; vector<float> k1(n),t1,s11,s22,s12,m1,m2;
            for(int k=0;k<3;k++){ const float*x=p.c[k].data(),*y=q.c[k].data(); for(size_t i=0;i<n;i++)k1[i]=x[i]*x[i]; s2Blur(k1.data(),w,h,s11,t1); for(size_t i=0;i<n;i++)k1[i]=y[i]*y[i]; s2Blur(k1.data(),w,h,s22,t1); for(size_t i=0;i<n;i++)k1[i]=x[i]*y[i]; s2Blur(k1.data(),w,h,s12,t1); s2Blur(x,w,h,m1,t1); s2Blur(y,w,h,m2,t1);
                for(int j=0;j<h;j++){ int Y=(j<<sc)+u; if(Y<y0||Y>=y1)continue; for(int i=0;i<w;i++){ int X=(i<<sc)+l; if(X<x0||X>=x1)continue; size_t g=(size_t)j*w+i; float a1=m1[g],b1=m2[g]; float d=1-(1-(a1-b1)*(a1-b1))*(2*(s12[g]-a1*b1)+0.0009f)/((s11[g]-a1*a1)+(s22[g]-b1*b1)+0.0009f); if(d<0)d=0;
                    float z=(1+fabsf(y[g]-b1))/(1+fabsf(x[g]-a1))-1; float*o=&S[(size_t)(Y>>5)*cw+(X>>5)][(sc*3+k)*6]; o[0]+=d; d*=d; o[1]+=d*d; int e=z>0?2:4; z=fabsf(z); o[e]+=z; z*=z; o[e+1]+=z*z; } } }
            if(sc+1<ns){ F3 h1,h2; s2Half(la,h1); s2Half(lb,h2); la=move(h1); lb=move(h2); } } });
    E.assign(S.size(),0); for(int sc=0;sc<ns;sc++)for(int k=0;k<3;k++)for(int j=0;j<3;j++){ const int o=(sc*3+k)*6+j*2; double n=(double)A.w*A.h/(1<<2*sc),e4=0; for(auto&z:S)e4+=z[o+1]; double nm=sqrt(sqrt(e4/n)); double w1=kS2W[(k*ns+sc)*6+j]/n,w4=kS2W[(k*ns+sc)*6+3+j]/n/(nm*nm*nm+1e-30); if(w1==0&&w4==0)continue; for(size_t i=0;i<S.size();i++)E[i]+=w1*S[i][o]+w4*S[i][o+1]; }
}
