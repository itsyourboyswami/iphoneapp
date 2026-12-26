// RGBMix engine for the phone app. Runs as its own small process, so a huge or broken photo can
// never crash the app. It reads one command per line (fields split by tabs) and answers one line.
//   open  <file>                    ok w h bytes          (jpg png bmp rgm)
//   raw   <file> w h bytes          ok w h bytes          (plain RGBA from Android: heic, webp...)
//   show  <max side> <out.bmp>      ok w h                the opened photo, for the screen
//   find                            ok                    start looking for objects in the background
//   curve [rest]                    ok q:kb:score,...     fast estimate from a sample of the photo: 40 and 60 measured and
//                                                         the others typical, or with "rest" the others measured too
//   try   <q> <max side> <out.bmp> <out.rgm>   ok bytes score      the real thing
//   jpg   <q> <out.jpg> [all]       ok bytes              from the opened photo; "all" adds date, place and camera details
//   info  <file>                    ok why hdr            reads those details from the original file; why it should stay as it is, or -
//   jpgas <q> <out.jpg>             ok bytes score q      a JPG that looks as good as "try <q>" does
//   plain <in.jpg> <out.jpg>       ok bytes              the same JPG without date, place and camera details
//   verify <file>                   ok w h                decodes a finished file completely, to be sure that it opens
#include <cstdlib>
#if !defined(__GLIBC__) && !defined(__APPLE__)
#include "pool.h"
#endif
#define RGM_LIB
#include "rgbmix.cpp"
#include "score.h"
#include <cstdarg>
#include <iostream>
#include <future>
static const u64 kMaxPx=26000000;                 // about 26 megapixels: more needs too much phone memory
static void writeBmp(const string&o,const Image&im,int side,int&w,int&h){
    double k=min(1.0,(double)side/max(im.w,im.h)); w=max(1,(int)lround(im.w*k)); h=max(1,(int)lround(im.h*k)); size_t st=((size_t)w*3+3)&~(size_t)3; vector<u8> f(54+st*h,0); auto p4=[&](int at,u32 v){ for(int i=0;i<4;i++)f[at+i]=(u8)(v>>(8*i)); };
    f[0]='B';f[1]='M'; p4(2,(u32)f.size()); p4(10,54); p4(14,40); p4(18,w); p4(22,(u32)-h); f[26]=1; f[28]=24;
    int W=w,H=h; parFor(H,32,[&](int y0,int y1){ for(int y=y0;y<y1;y++){ u8*d=&f[54+st*y]; int a=(int)((i64)y*im.h/H),b=max(a+1,(int)((i64)(y+1)*im.h/H)); for(int x=0;x<W;x++,d+=3){ int c=(int)((i64)x*im.w/W),e=max(c+1,(int)((i64)(x+1)*im.w/W)); if(b-a==1&&e-c==1){ const u8*s=&im.rgb[3*((size_t)a*im.w+c)]; d[0]=s[2];d[1]=s[1];d[2]=s[0]; continue; } int s[3]={0},n=(b-a)*(e-c); for(int i=a;i<b;i++){ const u8*q=&im.rgb[3*((size_t)i*im.w+c)]; for(int j=c;j<e;j++,q+=3){ s[0]+=q[0];s[1]+=q[1];s[2]+=q[2]; } } d[0]=(u8)((s[2]+n/2)/n);d[1]=(u8)((s[1]+n/2)/n);d[2]=(u8)((s[0]+n/2)/n); } } });
    writeFile(o,f); }
// a small stand-in for a big photo: 12 squares from all over it, put side by side
static Image sample(const Image&im,const vector<float>&ob,vector<float>&so){
    const int B=256; if((u64)im.w*im.h<1000000||im.w<4*B||im.h<3*B){ so=ob; return im; }
    Image s; s.w=4*B;s.h=3*B; s.rgb.resize(3*(size_t)s.w*s.h); so.assign(32*24,0.f); int cw=(im.w+31)/32;
    for(int j=0;j<3;j++)for(int i=0;i<4;i++){ int x0=(int)((im.w-B)*(i+0.5)/4)/32*32,y0=(int)((im.h-B)*(j+0.5)/3)/32*32; for(int y=0;y<B;y++)memcpy(&s.rgb[3*((size_t)(j*B+y)*s.w+i*B)],&im.rgb[3*((size_t)(y0+y)*im.w+x0)],3*B); for(int y=0;y<B/32;y++)for(int x=0;x<B/32;x++)so[(size_t)(j*8+y)*32+i*8+x]=ob[(size_t)(y0/32+y)*cw+x0/32+x]; }
    return s; }
static double boxScore(const Image&a,const Image&b){   // big photos: score four 640x640 windows
    const int B=640; if((u64)a.w*a.h<1700000||a.w<2*B||a.h<2*B) return lookScore(a,b); double part[4]; parFor(4,1,[&](int k,int){ int x0=(int)((a.w-B)*((k&1)?0.8:0.2)),y0=(int)((a.h-B)*((k>>1)?0.8:0.2)); Image p,q; for(auto*z:{&p,&q}){ z->w=z->h=B; z->rgb.resize(3*(size_t)B*B); const Image&s=z==&p?a:b; for(int y=0;y<B;y++)memcpy(&z->rgb[3*(size_t)y*B],&s.rgb[3*((size_t)(y0+y)*s.w+x0)],3*B); } part[k]=lookScore(p,q); }); return (part[0]+part[1]+part[2]+part[3])/4; }
static double num(const string&s){ return atof(s.c_str()); }
// One open photo and everything known about it. Android runs this as a process, the iPhone app holds several of them.
struct Eng{ string answer;
Image g_im; size_t g_bytes=0; Meta g_meta; vector<float> g_obj; bool g_hasObj=false;
void say(const char*f,...){ va_list a; va_start(a,f); va_list b; va_copy(b,a); int n=vsnprintf(nullptr,0,f,a); va_end(a); vector<char> t(n+1); vsnprintf(t.data(),t.size(),f,b); va_end(b); answer.assign(t.data(),n); }
Image g_like; double g_likeQ=-1; bool g_likeNew=true;           // part of the last squeezed picture, to match a JPG to it
future<vector<float>> g_find; Rehearsal g_seen;      // objects are looked for in the background as soon as a photo is open
void startFinding(){ g_find=async(launch::async,[this]{ return findObjects(g_im.rgb.data(),g_im.w,g_im.h,(g_im.w+31)/32,(g_im.h+31)/32); }); }
const vector<float>& objects(){ if(!g_hasObj){ if(!g_find.valid())startFinding(); g_obj=g_find.get(); g_hasObj=true; } return g_obj; }
void setImage(Image&&i,size_t bytes){ if(g_find.valid())g_find.wait(); g_find=future<vector<float>>(); g_seen=Rehearsal(); g_meta=Meta(); g_like=Image(); g_likeQ=-1; g_im=move(i); g_bytes=bytes; g_hasObj=false; g_obj.clear(); }
double kq=-1,goal=0; int kk=0;                    // the last JPG search
    Eng(){ initAll(); }
    /** One command, one answer. */
    string ask(const string&line){ answer.clear(); { vector<string> a; size_t p=0; for(;;){ size_t q=line.find('\t',p); a.push_back(line.substr(p,q==string::npos?q:q-p)); if(q==string::npos)break; p=q+1; } a.resize(8);
        try{ const string&c=a[0];
            if(c=="open"){ setImage(Image(),0); auto d=readFile(a[1]); Image im; if(d.size()>4&&!memcmp(d.data(),"RGM",3)) im=decodeImage(d); else { int w,h,n; if(!stbi_info_from_memory(d.data(),(int)d.size(),&w,&h,&n))throw runtime_error("unreadable"); if((u64)w*h>kMaxPx)throw runtime_error("toobig"); im=loadImage(a[1]); } if(im.w<1)throw runtime_error("unreadable"); int w=im.w,h=im.h; setImage(move(im),d.size()); say("ok %d %d %zu",w,h,g_bytes); }
            else if(c=="raw"){ setImage(Image(),0); int w=(int)num(a[2]),h=(int)num(a[3]); if(w<1||h<1||w>65535||h>65535||(u64)w*h>kMaxPx)throw runtime_error("toobig"); auto d=readFile(a[1]); if(d.size()!=(size_t)w*h*4)throw runtime_error("unreadable"); Image im; im.w=w;im.h=h;im.rgb.resize((size_t)w*h*3); for(size_t i=0;i<(size_t)w*h;i++)for(int k=0;k<3;k++)im.rgb[3*i+k]=d[4*i+k]; setImage(move(im),(size_t)num(a[4])); say("ok %d %d %zu",w,h,g_bytes); }
            
            else if(g_im.w<1) throw runtime_error("nothing is open");
            else if(c=="show"){ int w,h; writeBmp(a[2],g_im,clampi((int)num(a[1]),64,8000),w,h); say("ok %d %d",w,h); }
            else if(c=="find"){ if(!g_hasObj&&!g_find.valid())startFinding(); say("ok 1"); }
            else if(c=="curve"){ static const int Q[5]={40,60,50,75,100}; static const double kS[5]={1.02,1.015,1.03,1.02,0.97},kC[5]={1.2,0.3,0.8,0.15,0}; static double sz[5],sc[5];   // a rough run, corrected by its usual difference
                const bool rest=a[1]=="rest"; vector<float> so; Image s=sample(g_im,objects(),so); const double k=(double)g_im.w*g_im.h/((double)s.w*s.h); const int save=g_threads;
                if(rest){ // only the ratio to quality 60 is needed, so a few 128-pixel squares do
                    const int B=128,nx=min(4,s.w/B),ny=min(3,s.h/B); if(nx>=2&&ny>=2){ Image z; z.w=nx*B;z.h=ny*B; z.rgb.resize((size_t)3*z.w*z.h); vector<float> zo((size_t)nx*ny*16,0.f); const int cw=(s.w+31)/32;
                        for(int y=0;y<ny;y++)for(int x=0;x<nx;x++){ const int X=(int)((s.w-B)*(x+0.5)/nx)/32*32,Y=(int)((s.h-B)*(y+0.5)/ny)/32*32; for(int l=0;l<B;l++)memcpy(&z.rgb[(size_t)3*((y*B+l)*z.w+x*B)],&s.rgb[3*((size_t)(Y+l)*s.w+X)],3*B); for(int b=0;b<4;b++)for(int e=0;e<4;e++)zo[(size_t)(y*4+b)*nx*4+x*4+e]=so[(size_t)(Y/32+b)*cw+X/32+e]; }
                        s=move(z); so=move(zo); } }
                const int from=rest?1:0,to=rest?5:2; double es[5],ec[5]; vector<thread> t; atomic<int> next(from); exception_ptr err; g_threads=1; auto run=[&]{ for(int i;(i=next++)<to;){ Model m; Image r; auto f=encodeImage(s,Q[i],m,&r,&so,2); es[i]=f.size()*kS[i]; ec[i]=min(100.0,lookScore(s,r)+kC[i]); } };
                for(int i=1;i<min(save,to-from);i++)t.emplace_back(run); try{ run(); }catch(...){ err=current_exception(); next=5; } for(auto&x:t)x.join(); g_threads=save; if(err)rethrow_exception(err);
                if(rest) for(int i=2;i<5;i++){ sz[i]=sz[1]*es[i]/es[1]; sc[i]=i==2?sc[0]+(sc[1]-sc[0])*0.63:max(sc[1],100-(100-sc[1])*(100-ec[i])/max(0.5,100-ec[1])); }
                else { for(int i=0;i<2;i++){ sz[i]=es[i]*k; sc[i]=ec[i]; } sz[2]=sqrt(sz[0]*sz[1])*1.03; sc[2]=sc[0]+(sc[1]-sc[0])*0.63; sz[3]=sz[1]*2.05; sc[3]=100-(100-sc[1])*0.48; sz[4]=sz[1]*7; sc[4]=max(sc[3],97.5); }
                static const int show[5]={0,2,1,3,4}; string o; char b[64]; for(int i:show){ snprintf(b,sizeof b,"%s%d:%.0f:%.1f",i?",":"",Q[i],sz[i],sc[i]); o+=b; } say("ok %s",o.c_str()); }
            else if(c=="try"){ double q=num(a[1]); if(q<1||q>100)throw runtime_error("quality"); Model m; Image r; auto f=encodeImage(g_im,q,m,&r,&objects(),0,&g_seen); { vector<float> z; g_like=sample(r,objects(),z); g_likeQ=q; g_likeNew=true; } packMeta(f,g_meta); if(!a[4].empty())writeFile(a[4],f); if(!a[3].empty()){ int w,h; writeBmp(a[3],r,clampi((int)num(a[2]),64,8000),w,h); } say("ok %zu %.1f",f.size(),boxScore(g_im,r)); }
            else if(c=="jpg"){ size_t n=saveJpg(a[2],g_im,clampi((int)num(a[1]),1,100),&g_meta,a[3]=="all"); say("ok %zu",n); }
            else if(c=="plain"){ auto d=plainJpg(readFile(a[1])); writeFile(a[2],d); say("ok %zu",d.size()); }
            else if(c=="info"){ g_meta=readMeta(readFile(a[1]),g_im.w,g_im.h); say("ok %s %u",g_meta.why.empty()?"-":g_meta.why.c_str(),g_meta.was); }
            else if(c=="jpgas"){ const double q=num(a[1]); 
                if(g_likeQ!=q){ Model m; vector<float> z; const Image part=sample(g_im,objects(),z);      // many photos in a row: only the sampled squares are squeezed, because the .rgm itself is not wanted
                    encodeImage(part,q,m,&g_like,&z); g_likeQ=q; g_likeNew=true; }
                if(g_likeNew||kq!=q){ vector<float> z; const Image s=sample(g_im,objects(),z); goal=lookScore(s,g_like); struct Go{ int k; double v; size_t n; }; vector<Go> all; auto at=[&](int k){ auto d=makeJpg(s,k); int w,h,n; u8*p=stbi_load_from_memory(d.data(),(int)d.size(),&w,&h,&n,3); if(!p)throw runtime_error("could not make the JPG"); Image i; i.w=w;i.h=h; i.rgb.assign(p,p+(size_t)3*w*h); free(p); return Go{k,lookScore(s,i),d.size()}; };
                    static const int K[4]={42,60,80,93}; double v[4]; all.resize(8); parFor(4,1,[&](int i,int){ all[i]=at(K[i]); }); for(int i=0;i<4;i++)v[i]=all[i].v; int b=0; while(b<2&&goal>v[b+1])b++;      // four samples, then in between
                    double t=(goal-v[b])/max(0.5,v[b+1]-v[b]); const int mid=clampi((int)lround(K[b]+t*(K[b+1]-K[b])),33,95);
                    parFor(4,1,[&](int i,int){ static const int off[4]={-4,-2,0,2}; all[4+i]=at(clampi(mid+off[i],28,97)); });      // quality jumps between neighbouring settings, so look around and take the smallest that is good enough
                    const Go*w=nullptr; for(auto&g:all)if(g.v>=goal-0.5&&(!w||g.n<w->n))w=&g; if(!w)for(auto&g:all)if(!w||g.v>w->v)w=&g; if(w->v<goal-8&&w->k<97)throw runtime_error("could not make the JPG");      // measured on the finished JPG: far from the promised look means something is wrong
                    kk=w->k; goal=w->v; kq=q; g_likeNew=false; }
                size_t n=saveJpg(a[2],g_im,kk,&g_meta); say("ok %zu %.1f %d",n,goal,kk); }
            else if(c=="verify"){ auto d=readFile(a[1]); int w=0,h=0,n; Image i; if(d.size()>4&&!memcmp(d.data(),"RGM",3)){ i=decodeImage(d); w=i.w;h=i.h; } else { u8*p=stbi_load_from_memory(d.data(),(int)d.size(),&w,&h,&n,3); if(!p)throw runtime_error("damaged"); i.w=w;i.h=h;i.rgb.assign(p,p+(size_t)3*w*h); free(p); } if(w!=g_im.w||h!=g_im.h)throw runtime_error("damaged");
                // the saved photo must also look like the original: the average colour of every 16x16 square is compared
                size_t bad=0,all=0; for(int y=0;y<h;y+=16)for(int x=0;x<w;x+=16){ int e[3]={0,0,0},c=0; for(int v=y;v<min(h,y+16);v++)for(int u=x;u<min(w,x+16);u++,c++)for(int k=0;k<3;k++)e[k]+=(int)i.rgb[3*((size_t)v*w+u)+k]-(int)g_im.rgb[3*((size_t)v*w+u)+k]; all++; if((abs(e[0])*3+abs(e[1])*6+abs(e[2]))>200*c)bad++; }
                if(getenv("RGBMIX_TEST"))fprintf(stderr,"squares %zu of %zu\n",bad,all); if(bad*200>all)throw runtime_error("damaged"); say("ok %d %d",w,h); }
            else throw runtime_error("unknown command");
        }catch(const bad_alloc&){ setImage(Image(),0); say("err toobig"); }catch(const exception&e){ string w=e.what(); for(auto&z:w)if(z=='\n')z=' '; say("err %s",w.empty()?"unknown":w.c_str()); } }
        return answer; }
};
#ifndef RGM_CORE
int main(){
    if(const char*t=getenv("RGBMIX_THREADS")) g_threads=clampi(atoi(t),1,64);
    unique_ptr<Eng> e(new Eng()); puts("ready"); fflush(stdout); string line;
    while(getline(cin,line)&&line!="quit"){ puts(e->ask(line).c_str()); fflush(stdout); }
    return 0; }
#endif
