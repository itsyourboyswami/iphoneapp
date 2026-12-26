#define RGM_CORE
#include "engine/engine.cpp"
#include "core.h"
#include <sys/stat.h>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unistd.h>
#include <chrono>
namespace app {
static bool isFile(const string& p) { struct stat s; return stat(p.c_str(), &s) == 0 && S_ISREG(s.st_mode); }
static long long sizeOf(const string& p) { struct stat s; return stat(p.c_str(), &s) == 0 ? (long long)s.st_size : -1; }
static void folder(const string& p) { mkdir(p.c_str(), 0755); }
static vector<string> inside(const string& p) { vector<string> v; if (DIR* d = opendir(p.c_str())) { while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) v.push_back(e->d_name); closedir(d); } return v; }
static void empty(const string& p) { for (auto& n : inside(p)) { string f = p + "/" + n; struct stat s; if (lstat(f.c_str(), &s) == 0 && S_ISDIR(s.st_mode)) { empty(f); rmdir(f.c_str()); } else unlink(f.c_str()); } }
static string str(long long v) { return to_string(v); }
static bool plain(const string& s, const char* also = "") { if (s.empty()) return false; for (char c : s) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || strchr(also, c))) return false; return true; }

string quote(const string& s) {
    string o = "\""; char b[8];
    for (size_t i = 0; i < s.size(); i++) { unsigned char c = s[i];
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; } else if (c < 32 || c == '<') { snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else if (c == 0xE2 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x80 && ((unsigned char)s[i + 2] & 0xFE) == 0xA8) { o += (unsigned char)s[i + 2] == 0xA8 ? "\\u2028" : "\\u2029"; i += 2; } else o += (char)c; }
    return o + "\"";
}
string rename(const string& name, const string& ext) {
    string n; bool any = false; for (unsigned char c : name) { if (c != ' ') any = true; n += c < 32 || c == 127 || strchr("\\/:*?\"<>|", c) ? '_' : (char)c; } if (!any) n = "photo";
    size_t d = n.rfind('.'); return (d != string::npos && d > 0 ? n.substr(0, d) : n) + ext;
}
Json::Json(const char* on) { s = "{"; if (on) { s += "\"on\":" + quote(on); } }
void Json::key(const char* k) { if (s.size() > 1) s += ','; s += quote(k) + ":"; }
Json& Json::put(const char* k, const string& v) { key(k); s += quote(v); return *this; }
Json& Json::put(const char* k, long long v) { key(k); s += str(v); return *this; }
Json& Json::put(const char* k, bool v) { key(k); s += v ? "true" : "false"; return *this; }

// ---------------------------------------------------------------- list of squeezed photos
static string tidy(string s) { for (char& c : s) if (c == '\t' || c == '\n' || c == '\r') c = ' '; return s; }
Library::Library(const string& f) : file(f) {
    ifstream in(f); string line; while (getline(in, line)) { vector<string> v; size_t p = 0; for (;;) { size_t q = line.find('\t', p); v.push_back(line.substr(p, q == string::npos ? q : q - p)); if (q == string::npos) break; p = q + 1; }
        if (v.size() < 9) continue; Item i; i.id = v[0]; i.uri = v[1]; i.name = v[2]; i.source = v[3]; i.was = atoll(v[4].c_str()); i.now = atoll(v[5].c_str()); i.score = atoi(v[6].c_str()); i.q = atoi(v[7].c_str()); if (v[8] == "jpg") i.kind = "jpg"; items.push_back(i); }
}
void Library::save() {
    const string t = file + ".new"; bool ok; { ofstream o(t, ios::binary); for (auto& i : items) o << i.id << '\t' << tidy(i.uri) << '\t' << tidy(i.name) << '\t' << tidy(i.source) << '\t' << i.was << '\t' << i.now << '\t' << i.score << '\t' << i.q << '\t' << i.kind << '\n'; o.flush(); ok = (bool)o; }
    if (ok) ::rename(t.c_str(), file.c_str()); else unlink(t.c_str());
}
void Library::add(const Item& i) { lock_guard<mutex> l(m); items.insert(items.begin(), i); save(); }
bool Library::find(const string& id, Item& o) { lock_guard<mutex> l(m); for (auto& i : items) if (i.id == id) { o = i; return true; } return false; }
void Library::remove(const string& id) { lock_guard<mutex> l(m); items.erase(remove_if(items.begin(), items.end(), [&](const Item& i) { return i.id == id; }), items.end()); save(); }
void Library::onlyOne(const vector<string>& ids) { lock_guard<mutex> l(m); for (auto& i : items) if (std::find(ids.begin(), ids.end(), i.id) != ids.end()) i.source.clear(); save(); }
bool Library::hasUri(const string& u) { lock_guard<mutex> l(m); for (auto& i : items) if (i.uri == u) return true; return false; }
vector<Item> Library::all() { lock_guard<mutex> l(m); return items; }

// ---------------------------------------------------------------- jobs
static const int kSide = 2600;            // largest preview side sent to the screen
Core::Core(Host& h, const string& cacheDir, const string& filesDir, int lanes) : library(filesDir + "/library.txt"), host(h), cache(cacheDir + "/work"), thumbs(filesDir + "/thumbs") {
    folder(cacheDir); folder(filesDir); folder(cache); empty(cache); folder(thumbs); engine.reset(new Eng()); for (int i = 0; i < lanes; i++) helpers.emplace_back(new Eng()); runner = thread([this] { loop(); });
}
Core::~Core() { turn++; g_cancel = true; { lock_guard<mutex> l(qm); closing = true; jobs.clear(); } qc.notify_all(); runner.join(); g_cancel = false; }
void Core::loop() { for (;;) { function<void()> f; { unique_lock<mutex> l(qm); qc.wait(l, [&] { return closing || !jobs.empty(); }); if (closing) return; f = move(jobs.front()); jobs.pop_front(); } f(); } }
void Core::post(function<void()> f) { { lock_guard<mutex> l(qm); jobs.push_back(move(f)); } qc.notify_one(); }
/** A newer job may have asked to stop while the older one was still ending. */
void Core::clean(int me) { lock_guard<mutex> l(lineLock); if (!stale(me)) g_cancel = false; }
void Core::fail(const exception& e, int me) {
    if (stale(me)) return; string m = e.what(), w = "failed";
    if (dynamic_cast<const bad_alloc*>(&e) || m == "toobig") w = "toobig"; else if (m == "missing" || m == "full" || m == "noengine") w = m;
    else if (m == "unreadable" || m.find("cannot read picture") != string::npos || m.find("damaged") != string::npos || m.find("cut short") != string::npos || m.find("rgm") != string::npos) w = "unreadable";
    else if (m.find("No space") != string::npos) w = "full";
    host.emit(Json("error").put("why", w).end());
}
/** Runs a job after stopping the one before it. */
void Core::start(function<void(int)> job) {
    int me; { lock_guard<mutex> l(lineLock); me = ++turn; g_cancel = true; }
    host.stopping();
    post([=] { clean(me); if (stale(me)) return; try { job(me); } catch (const exception& e) { fail(e, me); } });
}
void Core::cancel() { { lock_guard<mutex> l(lineLock); turn++; g_cancel = true; } host.stopping(); }
Core::Fields Core::ask(Eng& e, initializer_list<string> parts) {
    string line; for (auto& p : parts) { if (&p != parts.begin()) line += '\t'; line += p; }
    const string a = e.ask(line); if (a.compare(0, 3, "ok ")) throw Fail(a.size() > 4 ? a.substr(4) : "failed");
    Fields f; istringstream in(a.substr(3)); string w; while (in >> w) f.push_back(w); f.resize(max<size_t>(f.size(), 3)); return f;
}
string Core::previewFile(const string& n) { return n.size() > 4 && n.compare(n.size() - 4, 4, ".bmp") == 0 && plain(n.substr(0, n.size() - 4), "_") ? cache + "/" + n : ""; }
string Core::thumbFile(const string& id) { return plain(id) ? thumbs + "/" + id + ".jpg" : ""; }
string Core::result(const string& id, int q) { return cache + "/r_" + id + "_" + to_string(q) + ".rgm"; }
string Core::jpgFile(const string& id, int q) { return cache + "/j_" + id + "_" + to_string(q) + ".jpg"; }
string Core::newId() { long long t = chrono::duration_cast<chrono::milliseconds>(chrono::system_clock::now().time_since_epoch()).count(); string s; for (; t; t /= 36) s.insert(s.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[t % 36]); return s + "x" + to_string(fileNo++); }
/** A new name each time, or the screen would show an old picture. */
string Core::fresh(const char* kind) {
    for (auto& t : {make_pair(string(kind), 2), make_pair(string("r_"), 40), make_pair(string("j_"), 40)}) { vector<pair<long long, string>> v; for (auto& n : inside(cache)) if (n.compare(0, t.first.size(), t.first) == 0 && (t.first.size() > 1 || n.find(".bmp") != string::npos) && (t.first.size() > 1 || (n.size() > 1 && isdigit((unsigned char)n[1])))) { struct stat s; if (stat((cache + "/" + n).c_str(), &s) == 0) v.push_back({(long long)s.st_mtime, n}); }
        sort(v.rbegin(), v.rend(), [](const pair<long long, string>& a, const pair<long long, string>& b) { return a.first != b.first ? a.first < b.first : a.second.size() != b.second.size() ? a.second.size() < b.second.size() : a.second < b.second; }); for (size_t i = t.second; i < v.size(); i++) unlink((cache + "/" + v[i].second).c_str()); }
    return kind + to_string(fileNo++) + ".bmp";
}

// ---------------------------------------------------------------- one photo on the quality screen
void Core::load(const string& id) {
    openId.clear(); refined.clear(); const string f = cache + "/source"; host.read(id, f); openBytes = sizeOf(f); if (openBytes < 0) throw Fail("missing");
    try { ask(*engine, {"open", f}); }
    catch (const Fail& e) { if (string(e.what()) == "toobig" || string(e.what()) == "stopped") throw; const string raw = cache + "/raw"; int w = 0, h = 0; try { host.decode(id, f, raw, w, h); ask(*engine, {"raw", raw, str(w), str(h), str(openBytes)}); } catch (...) { unlink(raw.c_str()); throw; } unlink(raw.c_str()); }
    openWhy = ask(*engine, {"info", f})[0]; const string w = host.why(id); if (openWhy == "-") openWhy = w; openId = id;
}
void Core::forget() { { lock_guard<mutex> l(triedLock); tried.clear(); } post([this] { openId.clear(); }); }
void Core::open(const string& id) {
    start([=](int me) { load(id); ask(*engine, {"find"}); const string shown = fresh("o"); Fields a = ask(*engine, {"show", to_string(kSide), cache + "/" + shown}); if (stale(me)) return;
        host.emit(Json("opened").put("id", id).put("bytes", openBytes).put("w", atoi(a[0].c_str())).put("h", atoi(a[1].c_str())).put("img", shown).end());
        a = ask(*engine, {"curve"}); if (!stale(me)) host.emit(Json("curve").put("id", id).put("pts", a[0]).end()); });
}
/** Squeezes the open photo for real, to show the exact size, score and picture. */
void Core::attempt(const string& id, int q) {
    const int me = turn; wanted = q;
    post([=] { if (stale(me) || wanted != q) return; clean(me);
        try {
            if (id != openId) load(id);
            const string shown = fresh("s"); Fields a = ask(*engine, {"try", to_string(q), to_string(kSide), cache + "/" + shown, result(id, q)}); pair<long long, int> r(atoll(a[0].c_str()), (int)lround(atof(a[1].c_str())));
            { lock_guard<mutex> l(triedLock); tried[id + "/" + to_string(q)] = r; } if (!stale(me)) host.emit(Json("exact").put("id", id).put("q", q).put("bytes", r.first).put("score", r.second).put("img", shown).end());
            if (jpg && !stale(me) && wanted == q) { a = ask(*engine, {"jpgas", to_string(q), jpgFile(id, q)}); r = {atoll(a[0].c_str()), (int)lround(atof(a[1].c_str()))}; { lock_guard<mutex> l(triedLock); tried[id + "/" + to_string(q) + "/jpg"] = r; } if (!stale(me)) host.emit(Json("jpg").put("id", id).put("q", q).put("bytes", r.first).end()); }
            if (id != refined && !stale(me) && wanted == q) { a = ask(*engine, {"curve", "rest"}); refined = id; if (!stale(me)) host.emit(Json("curve").put("id", id).put("pts", a[0]).end()); }
        } catch (const exception& e) { fail(e, me); } });
}

// ---------------------------------------------------------------- squeezing
void Core::squeeze(const vector<string>& ids, int q, const string& mode) {
    start([=](int me) {
        const int n = (int)ids.size(); atomic<int> next(0), done(0); vector<int> large; mutex lm; string stop; atomic<bool> halt(false);
        if (n > 2 && helpers.size() > 1) {
            vector<thread> t; const int cores = max(1u, thread::hardware_concurrency()), share = max(1, (cores + (int)helpers.size() - 1) / (int)helpers.size());
            for (int h = 0; h < (int)helpers.size(); h++) t.emplace_back([&, h] { t_threads = share; for (int i; (i = next++) < n && !stale(me) && !halt;) { try { if (one(me, i, n, ids[i], q, h, mode)) done++; } catch (const Later&) { lock_guard<mutex> l(lm); large.push_back(i); } catch (const exception& e) { lock_guard<mutex> l(lm); stop = e.what(); halt = true; } } });
            for (auto& x : t) x.join(); for (auto& e : helpers) e->setImage(Image(), 0); sort(large.begin(), large.end());      // gives the memory back
        } else for (int i = 0; i < n; i++) large.push_back(i);
        for (int i : large) { if (stale(me) || halt) break; if (one(me, i, n, ids[i], q, -1, mode)) done++; }
        if (stale(me)) return; if (halt) throw Fail(stop); host.emit(Json("finished").put("done", (int)done).end());
    });
}
/** Squeezes and saves one photo. lane -1 is the main engine. Returns true when a file was saved. */
bool Core::one(int me, int i, int n, const string& id, int q, int lane, const string& mode) {
    const string out = result(id, q), key = id + "/" + to_string(q); const bool toJpg = mode == "jpg", replace = mode != "both"; pair<long long, int> r(0, 0), j(0, 0); bool ready, readyJpg;
    { lock_guard<mutex> l(triedLock); auto a = tried.find(key), b = tried.find(key + "/jpg"); ready = a != tried.end() && isFile(out); if (ready) r = a->second; readyJpg = b != tried.end() && isFile(jpgFile(id, q)); if (readyJpg) j = b->second; }
    if (lane >= 0 && ready && !toJpg) throw Later();
    host.emit(Json("working").put("i", i).put("n", n).put("id", id).end());
    auto kept = [&](long long was, const string& why) { Json o("saved"); o.put("i", i).put("id", id).put("was", was).put("now", was).put("score", 100).put("kept", true); if (!why.empty()) o.put("why", why); host.emit(o.end()); return false; };
    try {
        Eng& e = lane < 0 ? *engine : *helpers[lane]; const string small = cache + "/small" + to_string(lane + 1) + ".bmp"; long long was; string why;
        if (replace) { const string w = host.why(id); if (w != "-") return kept(0, w); }          // known without reading the photo
        if (lane < 0) { if (openId != id) load(id); was = openBytes; why = openWhy; }
        else {
            const string f = cache + "/source" + to_string(lane); host.read(id, f); was = sizeOf(f); if (was < 0) throw Fail("missing"); Fields a;
            try { a = ask(e, {"open", f}); }
            catch (const Fail& x) { if (string(x.what()) == "stopped") throw; if (!toJpg || string(x.what()) == "toobig") throw Later(); const string raw = cache + "/raw" + to_string(lane); int w = 0, h = 0; try { host.decode(id, f, raw, w, h); a = ask(e, {"raw", raw, str(w), str(h), str(was)}); } catch (...) { unlink(raw.c_str()); throw; } unlink(raw.c_str()); }      // HEIC, what iPhones take
            if (atoll(a[0].c_str()) * atoll(a[1].c_str()) > (toJpg ? 16000000LL : 3200000LL)) throw Later();
            why = ask(e, {"info", f})[0];
        }
        // a still picture must never take the place of an animation, a see-through picture or a raw file
        if (why == "already" || (replace && why != "-")) return kept(was, why);
        if (toJpg || ready) ask(e, {"show", "480", small}); else { Fields a = ask(e, {"try", to_string(q), "480", small, out}); r = {atoll(a[0].c_str()), (int)lround(atof(a[1].c_str()))}; }
        string file = out; if (toJpg) { file = jpgFile(id, q); if (readyJpg) r = j; else { Fields a = ask(e, {"jpgas", to_string(q), file}); r = {atoll(a[0].c_str()), (int)lround(atof(a[1].c_str()))}; } }
        if (stale(me)) return false;
        if (r.first >= (toJpg ? was * 0.93 : was)) { if (toJpg) unlink(file.c_str()); return kept(was, ""); }
        Item it; it.id = newId(); it.kind = toJpg ? "jpg" : "rgm"; it.name = rename(host.name(id), toJpg ? ".jpg" : ".rgm"); it.source = host.source(id); it.was = was; it.now = r.first; it.score = r.second; it.q = q;
        if (replace) ask(e, {"verify", file});                    // opens completely, before the original may go
        host.thumbnail(small, thumbFile(it.id));
        { lock_guard<mutex> l(saveLock); if (stale(me)) return false; it.uri = host.save(it.name, file, id, toJpg); library.add(it); }
        const bool can = replace && host.canReplace(id) && same(it.uri, file);      // the saved copy is read back and compared
        if (toJpg) unlink(file.c_str()); unlink(out.c_str()); { lock_guard<mutex> l(triedLock); tried.erase(key); tried.erase(key + "/jpg"); }
        host.emit(Json("saved").put("i", i).put("id", id).put("lib", it.id).put("was", it.was).put("now", it.now).put("score", it.score).put("kept", false).put("can", can).put("kind", it.kind).end()); return true;
    } catch (const Later&) { throw; }
    catch (const exception& e) {
        if (stale(me)) return false; string m = e.what(), w = "failed"; if (m == "full" || m.find("No space") != string::npos) throw Fail("full");
        if (dynamic_cast<const bad_alloc*>(&e) || m == "toobig") { if (lane >= 0) throw Later(); w = "toobig"; } else if (m == "missing" || m == "unreadable") w = m;
        host.emit(Json("saved").put("i", i).put("id", id).put("failed", w).end()); return false;
    }
}
bool Core::same(const string& uri, const string& file) {
    const string back = cache + "/back_" + newId(); bool ok = false; try { host.readUri(uri, back); ok = readFile(back) == readFile(file); } catch (const exception&) { } unlink(back.c_str()); return ok;
}
vector<Item> Core::replaceable(const vector<string>& ids) { vector<Item> v; for (auto& i : ids) { Item t; if (library.find(i, t) && !t.source.empty()) v.push_back(t); } return v; }

// ---------------------------------------------------------------- squeezed photos
void Core::list() {
    string s = "{\"on\":\"library\",\"items\":["; bool first = true;
    for (auto& i : library.all()) { if (!first) s += ','; first = false; s += Json().put("id", i.id).put("name", i.name).put("was", i.was).put("now", i.now).put("score", i.score).put("q", i.q).put("kind", i.kind).end(); }
    host.emit(s + "]}");
}
void Core::showFile(int me, const string& f, const string& id) {
    ask(*engine, {"open", f}); const string shown = fresh("v"); Fields a = ask(*engine, {"show", to_string(kSide), cache + "/" + shown});
    if (!stale(me)) host.emit(Json("viewed").put("id", id).put("w", atoi(a[0].c_str())).put("h", atoi(a[1].c_str())).put("img", shown).end());
}
void Core::view(const string& id) {
    start([=](int me) { Item it; if (!library.find(id, it)) throw Fail("missing"); const string f = cache + "/source"; openId.clear();
        try { host.readUri(it.uri, f); } catch (const exception&) { if (stale(me)) return; library.remove(id); unlink(thumbFile(id).c_str()); host.emit(Json("missing").put("id", id).end()); list(); return; }
        showFile(me, f, id); });
}
void Core::viewUri(const string& uri, const string& name) {
    start([=](int me) { foreignUri = uri; foreignName = name; const string f = cache + "/source"; openId.clear(); host.readUri(uri, f); host.emit(Json("foreign").put("name", name).put("bytes", sizeOf(f)).end()); showFile(me, f, "foreign"); });
}
void Core::share(const vector<string>& ids, bool toJpg) {
    start([=](int me) {
        vector<string> files, uris; const string dir = cache + "/share", f = cache + "/source"; folder(dir); empty(dir); openId.clear();
        for (size_t i = 0; i < ids.size(); i++) {
            Item it; if (ids[i] == "foreign" && !foreignUri.empty()) { it.uri = foreignUri; it.name = foreignName; it.q = 80; } else if (!library.find(ids[i], it)) continue; if (stale(me)) return;
            if (!toJpg) { uris.push_back(it.uri); continue; } host.emit(Json("preparing").put("i", (int)i).put("n", (int)ids.size()).end());
            string out = dir + "/" + rename(it.name, ".jpg"); for (int k = 2; isFile(out); k++) out = dir + "/" + rename(it.name, "_" + to_string(k) + ".jpg");
            host.readUri(it.uri, f); if (it.kind == "jpg") ask(*engine, {"plain", f, out}); else { ask(*engine, {"open", f}); ask(*engine, {"info", f}); ask(*engine, {"jpg", "80", out}); } files.push_back(out);
        }
        if (stale(me)) return; if (files.empty() && uris.empty()) throw Fail("missing"); host.emit(Json("shared").end()); host.share(files, uris, toJpg); });
}
void Core::toGallery(const string& id) {
    start([=](int me) { Item it; string uri, name; if (library.find(id, it)) { uri = it.uri; name = it.name; } else if (id == "foreign") { uri = foreignUri; name = foreignName; } if (uri.empty()) throw Fail("missing");
        const string f = cache + "/source", out = cache + "/gallery.jpg"; openId.clear(); host.readUri(uri, f); ask(*engine, {"open", f}); ask(*engine, {"info", f}); ask(*engine, {"jpg", "85", out, "all"}); if (stale(me)) return;
        host.save(rename(name, ".jpg"), out, "", true); unlink(out.c_str()); host.emit(Json("ingallery").end()); });
}
void Core::adopt(const vector<pair<string, string>>& files) {
    start([=](int me) { int n = 0; const string f = cache + "/source", small = cache + "/small.bmp"; openId.clear();
        for (auto& u : files) { if (stale(me)) return; if (library.hasUri(u.first)) continue;
            try { host.readUri(u.first, f); ask(*engine, {"open", f}); Fields a = ask(*engine, {"info", f}); ask(*engine, {"show", "480", small}); Item it; it.id = newId(); it.uri = u.first; it.name = u.second; it.was = atoll(a[1].c_str()); it.now = sizeOf(f); it.q = 40; host.thumbnail(small, thumbFile(it.id)); library.add(it); n++; } catch (const Fail&) { } }
        host.emit(Json("adopted").put("n", n).put("of", (int)files.size()).end()); list(); });
}
}
