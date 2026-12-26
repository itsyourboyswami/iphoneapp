// The small C library in the phone build gives memory back to the system and asks for it again all the time.
// This keeps freed blocks for the next request instead: per thread for small ones, shared for larger ones.
#include <new>
#include <mutex>
namespace pool {
    static inline size_t sizeOf(int c){ return (size_t)32<<c; }
    struct Head{ size_t cls; size_t pad; }; struct Free{ Free*next; };
    static const size_t kKeep=24<<20;                           // at most about 24 MB waits for reuse
    static const int NC=24;                                    // 32 bytes ... 1 MB in steps of two; more goes to the system
    struct Shared{ std::mutex m; Free*f[NC]={0}; size_t bytes=0; }; static Shared& shared(){ static Shared*s=new(malloc(sizeof(Shared))) Shared; return *s; }
    struct Local{ Free*f[NC]={0}; int n[NC]={0}; ~Local(){ dead=true; Shared&s=shared(); std::lock_guard<std::mutex> g(s.m); for(int c=0;c<NC;c++)while(f[c]){ Free*x=f[c]; f[c]=x->next; x->next=s.f[c]; s.f[c]=x; s.bytes+=sizeOf(c); } } static thread_local bool dead; };
    thread_local bool Local::dead=false; static thread_local Local local;
    static void* get(size_t n){ n+=sizeof(Head); int c=0; if(n>32)c=64-__builtin_clzll((unsigned long long)(n-1))-5; if(c>=16){ Head*h=(Head*)malloc(n); if(!h)throw std::bad_alloc(); h->cls=99; return h+1; }
        if(!Local::dead){ if(Free*x=local.f[c]){ local.f[c]=x->next; local.n[c]--; Head*h=(Head*)x; h->cls=c; return h+1; } }
        { Shared&s=shared(); std::lock_guard<std::mutex> g(s.m); if(Free*x=s.f[c]){ s.f[c]=x->next; s.bytes-=sizeOf(c); Head*h=(Head*)x; h->cls=c; return h+1; } }
        Head*h=(Head*)malloc(sizeOf(c)); if(!h)throw std::bad_alloc(); h->cls=c; return h+1; }
    static void put(void*p){ if(!p)return; Head*h=(Head*)p-1; size_t c=h->cls; if(c==99){ free(h); return; }
        Free*x=(Free*)h; const int keep=c<8?64:c<12?4:1; if(!Local::dead&&local.n[c]<keep){ x->next=local.f[c]; local.f[c]=x; local.n[c]++; return; }
        Shared&s=shared(); std::unique_lock<std::mutex> g(s.m); if(s.bytes<kKeep){ x->next=s.f[c]; s.f[c]=x; s.bytes+=sizeOf(c); } else { g.unlock(); free(h); } }
}
void* operator new(size_t n){ return pool::get(n); } void* operator new[](size_t n){ return pool::get(n); }
void operator delete(void*p)noexcept{ pool::put(p); } void operator delete[](void*p)noexcept{ pool::put(p); } void operator delete(void*p,size_t)noexcept{ pool::put(p); } void operator delete[](void*p,size_t)noexcept{ pool::put(p); }
