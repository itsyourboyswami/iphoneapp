// Date, place, camera details and colour profile: read from the original photo, kept inside .rgm files and put into JPG files.
#pragma once
struct Meta{ vector<u8> exif,xmp,icc,iptc; u32 was=0; string why; bool hdr=false; };     // why: a reason not to replace this photo with a still JPG
struct Rd{ const u8*d; size_t n; bool le; u32 r2(size_t o)const{ return o+2>n?0:le?d[o]|d[o+1]<<8:d[o]<<8|d[o+1]; } u32 r4(size_t o)const{ return le?r2(o)|r2(o+2)<<16:r2(o)<<16|r2(o+2); } };
static bool has(const u8*d,size_t n,const char*s){ size_t m=strlen(s); return n>=m&&search(d,d+n,s,s+m)!=d+n; }
static u32 be4(const u8*p){ return (u32)p[0]<<24|p[1]<<16|p[2]<<8|p[3]; }
// The picture is stored upright and without its small preview, so the details must say so.
static void tidyExif(vector<u8>&e,int w,int h){
    if(e.size()<14||(memcmp(e.data(),"II*\0",4)&&memcmp(e.data(),"MM\0*",4))){ e.clear(); return; }
    Rd r{e.data(),e.size(),e[0]=='I'}; auto put=[&](size_t o,int bytes,u32 v){ for(int i=0;i<bytes&&o+i<e.size();i++)e[o+i]=(u8)(v>>8*(r.le?i:bytes-1-i)); };
    auto dir=[&](size_t at,bool top){ size_t sub=0; if(at<8||at+2>e.size())return sub; u32 n=r.r2(at); for(u32 i=0;i<n;i++){ size_t o=at+2+12*(size_t)i; if(o+12>e.size())break; u32 t=r.r2(o),k=r.r2(o+2); auto num=[&](u32 v){ if(k==3)put(o+8,2,v); else if(k==4)put(o+8,4,v); };
            if(top&&t==0x112)num(1); if(top&&t==0x100)num(w); if(top&&t==0x101)num(h); if(!top&&t==0xA002)num(w); if(!top&&t==0xA003)num(h); if(top&&t==0x8769)sub=r.r4(o+8); } return sub; };
    size_t top=r.r4(4); size_t sub=dir(top,true); if(sub)dir(sub,false);
    size_t link=top+2+12*(size_t)r.r2(top); if(link+4<=e.size()){ size_t one=r.r4(link); put(link,4,0); if(one>=8&&one+2<=e.size()){ size_t to=0,tl=0; u32 n=r.r2(one); for(u32 i=0;i<n&&one+14+12*(size_t)i<=e.size();i++){ size_t o=one+2+12*(size_t)i; if(r.r2(o)==0x201)to=r.r4(o+8); if(r.r2(o)==0x202)tl=r.r4(o+8); }
            if(to&&tl&&to<e.size()&&tl<=e.size()-to){ if(to+tl+64>=e.size())e.resize(to); else memset(&e[to],0,tl); } } } }
static void setXmp(Meta&m,const u8*p,size_t n){
    if(has(p,n,"MotionPhoto=\"1\"")||has(p,n,"MicroVideo=\"1\"")||has(p,n,"MotionPhoto>1<")||has(p,n,"MicroVideo>1<"))m.why="motion";
    if(has(p,n,"hdrgm:")||has(p,n,"GainMap"))m.hdr=true;
    if(has(p,n,"hdrgm")||has(p,n,"GainMap")||has(p,n,"MotionPhoto")||has(p,n,"MicroVideo")||has(p,n,"Container:Directory")||has(p,n,"HasExtendedXMP"))return;    // describes extra pictures or video that the copy does not have
    string s((const char*)p,n); for(const char*k:{"tiff:Orientation=\"","<tiff:Orientation>"}){ size_t a=s.find(k); if(a!=string::npos&&a+strlen(k)<s.size())s[a+strlen(k)]='1'; } m.xmp.assign(s.begin(),s.end()); }
static void heifExif(const vector<u8>&d,Meta&m){
    auto walk=[&](size_t a,size_t e,auto f){ while(a+8<=e){ u64 n=be4(&d[a]); size_t h=8; if(n==1&&a+16<=e){ n=(u64)be4(&d[a+8])<<32|be4(&d[a+12]); h=16; } if(!n)n=e-a; if(n<h||n>e-a)break; f(string((const char*)&d[a+4],4),a+h,(size_t)(a+n)); a+=(size_t)n; } };
    size_t ma=0,me=0; walk(0,d.size(),[&](const string&t,size_t a,size_t e){ if(t=="meta"&&!ma){ma=a+4;me=e;} if(t=="mpvd"||t=="moov")m.why="motion"; }); if(!ma)return;
    u32 id=0; size_t la=0,le=0,ida=0; walk(ma,me,[&](const string&t,size_t a,size_t e){ if(t=="iinf"){ size_t p=a+4+(d[a]?4:2); walk(p,e,[&](const string&u,size_t b,size_t f){ if(u!="infe"||b+12>f||d[b]<2)return; u32 i=d[b]==2?d[b+4]<<8|d[b+5]:be4(&d[b+4]); size_t q=b+(d[b]==2?8:10); if(q+4<=f&&!memcmp(&d[q],"Exif",4))id=i; }); } if(t=="iloc"){la=a;le=e;} if(t=="idat")ida=a; });
    if(!id)return; if(!la||la+8>le){ m.why="details"; return; } int v=d[la]; int so=d[la+4]>>4,sl=d[la+4]&15,sb=d[la+5]>>4,si=v?d[la+5]&15:0; size_t p=la+6; auto rd=[&](int n){ u64 x=0; while(n-->0&&p<le)x=x<<8|d[p++]; return x; };
    u32 n=(u32)rd(v<2?2:4); for(u32 i=0;i<n&&p<le;i++){ u32 it=(u32)rd(v<2?2:4); int how=0; if(v)how=(int)rd(2)&15; rd(2); u64 base=rd(sb); u32 k=(u32)rd(2); vector<u8> z; for(u32 x=0;x<k&&p<le;x++){ rd(si); u64 o=base+rd(so),l=rd(sl); if(how==1)o+=ida; if(it==id&&how<2&&o<d.size()&&l<=d.size()-o)z.insert(z.end(),d.begin()+(size_t)o,d.begin()+(size_t)(o+l)); }
        if(it==id&&z.size()>8){ size_t s=(size_t)be4(z.data())+4; if(s+4>z.size()||(memcmp(&z[s],"II*\0",4)&&memcmp(&z[s],"MM\0*",4))){ for(s=0;s<32&&s+4<z.size()&&memcmp(&z[s],"II*\0",4)&&memcmp(&z[s],"MM\0*",4);)s++; } if(s+4<z.size())m.exif.assign(z.begin()+s,z.end()); break; } } }
static void unpackMeta(const vector<u8>&f,Meta&m){          // from an .rgm file: sits between the picture data and its checksum, where older versions do not look
    if(f.size()<40)return; size_t e=f.size()-4; if(memcmp(&f[e-4],"RGMX",4))return; u32 n=f[e-8]|f[e-7]<<8|f[e-6]<<16|(u32)f[e-5]<<24; if(n>e-8)return; int len=0; char*z=stbi_zlib_decode_malloc((const char*)&f[e-8-n],(int)n,&len); if(!z)return;
    for(int p=0;p+5<=len;){ char t=z[p]; const u8*q=(const u8*)z+p+1; u32 l=q[0]|q[1]<<8|q[2]<<16|(u32)q[3]<<24; if(l>(u32)(len-p-5))break; const u8*b=q+4; if(t=='S'&&l==4)m.was=b[0]|b[1]<<8|b[2]<<16|(u32)b[3]<<24; vector<u8>*v=t=='E'?&m.exif:t=='X'?&m.xmp:t=='I'?&m.icc:t=='P'?&m.iptc:nullptr; if(v)v->assign(b,b+l); p+=5+(int)l; } free(z); }
static void packMeta(vector<u8>&f,const Meta&m){
    vector<u8> b; auto add=[&](char t,const u8*p,size_t n){ if(!n)return; b.push_back((u8)t); for(int i=0;i<4;i++)b.push_back((u8)(n>>8*i)); b.insert(b.end(),p,p+n); };
    u8 s[4]={(u8)m.was,(u8)(m.was>>8),(u8)(m.was>>16),(u8)(m.was>>24)}; if(m.was)add('S',s,4); add('E',m.exif.data(),m.exif.size());add('X',m.xmp.data(),m.xmp.size());add('I',m.icc.data(),m.icc.size());add('P',m.iptc.data(),m.iptc.size()); if(b.empty()||f.size()<14)return;
    int n=0; u8*z=stbi_zlib_compress(b.data(),(int)b.size(),&n,9); if(!z)return; vector<u8> x(8,0); x.insert(x.end(),z,z+n); free(z); for(int i=0;i<4;i++)x.push_back((u8)((u32)n>>8*i)); for(char c:{'R','G','M','X'})x.push_back((u8)c); f.insert(f.end()-4,x.begin(),x.end()); }
static Meta readMeta(const vector<u8>&d,int w,int h){
    Meta m; const size_t N=d.size(); m.was=(u32)min<size_t>(N,0xffffffffu); if(N<16)return m; const u8*b=d.data();
    if(!memcmp(b,"RGM",3)){ m.was=0; unpackMeta(d,m); return m; }
    if(b[0]==0xFF&&b[1]==0xD8){ map<int,vector<u8>> icc; size_t p=2; while(p+4<=N&&b[p]==0xFF){ int t=b[p+1]; if(t==0xFF){p++;continue;} if(t==0xDA||t==0xD9)break; size_t n=b[p+2]<<8|b[p+3]; if(n<2||p+2+n>N)break; const u8*q=b+p+4; size_t l=n-2;
            if(t==0xE1&&l>6&&!memcmp(q,"Exif\0\0",6)&&m.exif.empty())m.exif.assign(q+6,q+l); else if(t==0xE1&&l>29&&!memcmp(q,"http://ns.adobe.com/xap/1.0/\0",29))setXmp(m,q+29,l-29); else if(t==0xE2&&l>14&&!memcmp(q,"ICC_PROFILE\0",12))icc[q[12]].assign(q+14,q+l); else if(t==0xED&&l>14&&!memcmp(q,"Photoshop 3.0\0",14))m.iptc.assign(q,q+l); else if(t==0xFE&&l>=6&&!memcmp(q,"RGBMix",6))m.why="already"; p+=2+n; }
        for(auto&x:icc)m.icc.insert(m.icc.end(),x.second.begin(),x.second.end()); const size_t tail=min<size_t>(N,4<<20); if(has(b,N,"MotionPhoto_Data")||(m.why.empty()&&has(b+N-tail,tail,"ftypmp42")))m.why="motion"; }
    else if(!memcmp(b,"\x89PNG",4)){ for(size_t p=8;p+12<=N;){ size_t n=be4(b+p); if(n>N-p-12)break; const u8*q=b+p+8; if(!memcmp(b+p+4,"eXIf",4))m.exif.assign(q,q+n); else if(!memcmp(b+p+4,"acTL",4))m.why="moving"; else if(!memcmp(b+p+4,"iCCP",4)){ size_t k=0; while(k<n&&q[k])k++; if(k+2<n){ int l=0; char*z=stbi_zlib_decode_malloc((const char*)q+k+2,(int)(n-k-2),&l); if(z){ m.icc.assign(z,z+l); free(z); } } } p+=12+n; }
        int x,y,c; if(m.why.empty()&&stbi_info_from_memory(b,(int)N,&x,&y,&c)&&(c==4||c==2)){ u8*z=stbi_load_from_memory(b,(int)N,&x,&y,&c,4); if(z){ for(size_t i=0,e=(size_t)x*y;i<e;i++)if(z[4*i+3]<250){ m.why="clear"; break; } free(z); } } }
    else if(!memcmp(b,"RIFF",4)&&!memcmp(b+8,"WEBP",4)){ for(size_t p=12;p+8<=N;){ size_t n=b[p+4]|b[p+5]<<8|b[p+6]<<16|(size_t)b[p+7]<<24; if(n>N-p-8)break; const u8*q=b+p+8; if(!memcmp(b+p,"EXIF",4)){ size_t s=n>6&&!memcmp(q,"Exif\0\0",6)?6:0; m.exif.assign(q+s,q+n); } else if(!memcmp(b+p,"XMP ",4))setXmp(m,q,n); else if(!memcmp(b+p,"ANIM",4))m.why="moving"; else if(!memcmp(b+p,"VP8X",4)&&n&&(q[0]&16)&&m.why.empty())m.why="clear"; p+=8+n+(n&1); } }      // Android hands over sRGB pixels, so no colour profile here
    else if(!memcmp(b+4,"ftyp",4)){ heifExif(d,m); if(m.exif.empty()&&m.why.empty()&&has(b,min<size_t>(N,65536),"Exif"))m.why="details"; }       // there are details, but in a form this cannot read: leave that photo alone
    else if(!memcmp(b,"GIF8",4)) m.why="moving";
    else if(!memcmp(b,"II*\0",4)||!memcmp(b,"MM\0*",4)) m.why="raw";
    tidyExif(m.exif,w,h); if(m.exif.size()>65000){ m.exif.clear(); if(m.why.empty())m.why="details"; } if(m.xmp.size()>65000)m.xmp.clear(); if(m.iptc.size()>65000)m.iptc.clear(); return m; }
// A JPG without date, place and camera details: the picture data itself is copied unchanged.
static vector<u8> plainJpg(const vector<u8>&j){ if(j.size()<4||j[0]!=0xFF||j[1]!=0xD8)throw runtime_error("unreadable"); vector<u8> o(j.begin(),j.begin()+2); size_t p=2; while(p+4<=j.size()&&j[p]==0xFF){ int t=j[p+1]; if(t==0xFF){p++;continue;} if(t==0xDA)break; size_t n=2+(j[p+2]<<8|j[p+3]); if(p+n>j.size())throw runtime_error("unreadable"); if(t!=0xE1&&t!=0xED&&t!=0xFE)o.insert(o.end(),j.begin()+p,j.begin()+p+n); p+=n; } o.insert(o.end(),j.begin()+p,j.end()); return o; }
// Puts the details into a finished JPG. all=false: only what the colours need, for sharing without saying where the photo was taken.
static void metaIntoJpg(vector<u8>&j,const Meta&m,bool all){
    if(j.size()<4)return; vector<u8> x; auto seg=[&](int t,const char*tag,size_t tn,const u8*p,size_t n){ size_t l=2+tn+n; x.push_back(0xFF);x.push_back((u8)t);x.push_back((u8)(l>>8));x.push_back((u8)l); x.insert(x.end(),tag,tag+tn); x.insert(x.end(),p,p+n); };
    if(all&&m.exif.size())seg(0xE1,"Exif\0\0",6,m.exif.data(),m.exif.size()); size_t at=2; if(j[2]==0xFF&&j[3]==0xE0){ size_t n=2+(j[4]<<8|j[5]); x.insert(x.end(),j.begin()+2,j.begin()+2+n); at+=n; }
    if(all&&m.xmp.size())seg(0xE1,"http://ns.adobe.com/xap/1.0/\0",29,m.xmp.data(),m.xmp.size()); if(all&&m.iptc.size())seg(0xED,"",0,m.iptc.data(),m.iptc.size());
    const size_t P=65000,k=(m.icc.size()+P-1)/P; for(size_t i=0;i<k&&k<256;i++){ char t[14]={'I','C','C','_','P','R','O','F','I','L','E',0,(char)(i+1),(char)k}; seg(0xE2,t,14,&m.icc[i*P],min(P,m.icc.size()-i*P)); }
    if(all)seg(0xFE,"RGBMix",6,nullptr,0); vector<u8> o(j.begin(),j.begin()+2); o.insert(o.end(),x.begin(),x.end()); o.insert(o.end(),j.begin()+at,j.end()); j.swap(o); }
