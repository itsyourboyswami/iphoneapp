// Lets Python play the phone, so the shared logic can be tested on a computer.
#include "../RGBMix/core.h"
#include <cstring>
#include <sstream>
using namespace std; using namespace app;
typedef const char* (*Call)(const char* what, const char* a, const char* b, const char* c, const char* d);
struct Py : Host { Call f; string ask(const char* w, const string& a = "", const string& b = "", const string& c = "", const string& d = "") { string r = f(w, a.c_str(), b.c_str(), c.c_str(), d.c_str()); if (r.compare(0, 4, "err ") == 0) throw Fail(r.substr(4)); return r; }
    void read(const string& p, const string& to) override { ask("read", p, to); } void readUri(const string& u, const string& to) override { ask("readUri", u, to); } string name(const string& p) override { return ask("name", p); } string source(const string& p) override { return ask("source", p); } string why(const string& p) override { return ask("why", p); }
    void decode(const string& p, const string& f, const string& raw, int& w, int& h) override { stringstream(ask("decode", p, f, raw)) >> w >> h; } string save(const string& n, const string& f, const string& p, bool g) override { return ask("save", n, f, p, g ? "1" : ""); } bool canReplace(const string& p) override { return ask("canReplace", p) == "1"; }
    void thumbnail(const string& b, const string& j) override { ask("thumbnail", b, j); } void emit(const string& j) override { ask("emit", j); } void share(const vector<string>& x, const vector<string>& u, bool j) override { string s; for (auto& y : j ? x : u) s += y + "\n"; ask("share", s, j ? "1" : ""); } };
static vector<string> cut(const char* s) { vector<string> v; stringstream i(s); string l; while (getline(i, l, ',')) v.push_back(l); return v; }
static string keep;
extern "C" { void* core_new(Call f, const char* c, const char* d, int lanes) { Py* p = new Py; p->f = f; return new Core(*p, c, d, lanes); }
const char* core_call(void* v, const char* w, const char* a, const char* b, const char* c) { Core& k = *(Core*)v; string n = w; keep = "";
    if (n == "open") k.open(a); else if (n == "attempt") k.attempt(a, atoi(b)); else if (n == "squeeze") k.squeeze(cut(a), atoi(b), c); else if (n == "cancel") k.cancel(); else if (n == "list") k.list(); else if (n == "view") k.view(a); else if (n == "foreign") k.viewUri(a, "from chat.rgm"); else if (n == "share") k.share(cut(a), !strcmp(b, "true")); else if (n == "toGallery") k.toGallery(a);
    else if (n == "adopt") { vector<pair<string, string>> l; for (auto& f : cut(a)) l.push_back({f, f.substr(f.rfind('/') + 1)}); k.adopt(l); } else if (n == "jpg") k.jpg = !strcmp(a, "true"); else if (n == "sources") { for (auto& i : k.replaceable(cut(a))) keep += i.id + "\t" + i.source + "\n"; } else if (n == "gone") k.library.onlyOne(cut(a)); else if (n == "preview") keep = k.previewFile(a); else if (n == "thumb") keep = k.thumbFile(a); else if (n == "delete") delete &k; return keep.c_str(); } }
