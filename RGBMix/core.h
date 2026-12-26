// Everything the app does with photos, without any iPhone code, so it can be tested on a computer.
// The same logic as Worker.java and Library.java of the Android app.
#pragma once
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <mutex>
#include <atomic>
#include <thread>
#include <memory>
#include <functional>
#include <condition_variable>
#include <stdexcept>
#include <cstdint>
struct Eng;
namespace app {
using std::string; using std::vector;
/** why: missing, unreadable, toobig, full, failed */
struct Fail : std::runtime_error { using std::runtime_error::runtime_error; };

struct Item { string id, uri, name, source, kind = "rgm"; long long was = 0, now = 0; int score = 0, q = 0; };

/** What the phone has to provide. Calls may come from any thread and may take their time. A problem is reported by throwing Fail. */
struct Host {
    virtual ~Host() {}
    virtual void read(const string& photo, const string& to) = 0;              // copies the original photo file
    virtual void readUri(const string& uri, const string& to) = 0;             // copies a saved file
    virtual string name(const string& photo) = 0;
    virtual string source(const string& photo) = 0;                            // address of the original, or empty
    virtual string why(const string& photo) = 0;                               // why this photo has to stay as it is, or "-"
    virtual void decode(const string& photo, const string& file, const string& raw, int& w, int& h) = 0;    // HEIC and others, to plain RGBA
    virtual string save(const string& name, const string& file, const string& photo, bool gallery) = 0;      // returns the new address
    virtual bool canReplace(const string& photo) = 0;
    virtual void thumbnail(const string& bmp, const string& jpg) = 0;
    virtual void stopping() {}                                                   // a newer job is waiting: give up slow downloads
    virtual void emit(const string& json) = 0;
    virtual void share(const vector<string>& files, const vector<string>& uris, bool jpg) = 0;
};

class Library {
public:
    explicit Library(const string& file); void add(const Item&); bool find(const string& id, Item&); void remove(const string& id); void onlyOne(const vector<string>& ids); bool hasUri(const string&); vector<Item> all();
private:
    void save(); string file; vector<Item> items; std::mutex m;
};

class Core {
public:
    Core(Host&, const string& cacheDir, const string& filesDir, int lanes); ~Core();
    std::atomic<bool> jpg{true}; Library library;
    string previewFile(const string& name); string thumbFile(const string& id);          // empty when the name is not allowed
    void open(const string& id); void attempt(const string& id, int q); void squeeze(const vector<string>& ids, int q, const string& mode); void cancel(); void forget();
    void list(); void view(const string& id); void viewUri(const string& uri, const string& name); void share(const vector<string>& ids, bool jpg); void toGallery(const string& id); void adopt(const vector<std::pair<string, string>>& files);
    vector<Item> replaceable(const vector<string>& ids);
private:
    struct Later {}; typedef vector<string> Fields;
    void start(std::function<void(int)>); void post(std::function<void()>); void loop(); bool stale(int me) const { return me != turn.load(); } void clean(int me);
    Fields ask(Eng&, std::initializer_list<string>); void load(const string& id); bool one(int me, int i, int n, const string& id, int q, int lane, const string& mode); void showFile(int me, const string& file, const string& id);
    string fresh(const char* kind); string result(const string& id, int q), jpgFile(const string& id, int q), newId(); bool same(const string& uri, const string& file); void fail(const std::exception&, int me);
    Host& host; string cache, thumbs; std::unique_ptr<Eng> engine; vector<std::unique_ptr<Eng>> helpers; std::atomic<int> turn{0}, wanted{0}, fileNo{0};
    std::mutex qm; std::condition_variable qc; std::deque<std::function<void()>> jobs; bool closing = false; std::thread runner; std::mutex saveLock, triedLock, lineLock;
    std::map<string, std::pair<long long, int>> tried; string openId, openWhy = "-", refined; long long openBytes = 0; string foreignUri, foreignName;
};
string quote(const string&); string rename(const string& name, const string& ext);
/** Writes {"on":"...", key: value, ...}. */
struct Json { string s; explicit Json(const char* on = nullptr); Json& put(const char* k, const string& v); Json& put(const char* k, const char* v) { return put(k, string(v)); } Json& put(const char* k, long long v); Json& put(const char* k, int v) { return put(k, (long long)v); } Json& put(const char* k, bool v); string end() const { return s + "}"; } private: void key(const char*); };
}
