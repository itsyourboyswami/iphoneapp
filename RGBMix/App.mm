// The iPhone side: photo list, permissions, saving, replacing, sharing. The screens are in ui, the logic in core.cpp.
#import <UIKit/UIKit.h>
#import <WebKit/WebKit.h>
#import <Photos/Photos.h>
#import <PhotosUI/PhotosUI.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "core.h"
#include <unistd.h>

static NSString* const kHome = @"rgbmix";                 // our own address scheme: the screens never touch the internet
static const NSInteger kTerms = 1;                         // raise this when the terms change, and everyone is asked again
static NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }
static std::string cs(NSString* s) { return s ? std::string(s.UTF8String ?: "") : std::string(); }
static NSString* documents(void) { return NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject; }
static NSString* caches(void) { return NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject; }
static NSString* support(void) { NSString* p = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject; [NSFileManager.defaultManager createDirectoryAtPath:p withIntermediateDirectories:YES attributes:nil error:nil]; return p; }
static NSString* freeName(NSString* folder, NSString* name) {      // "a.rgm", then "a (1).rgm"
    NSString* f = [folder stringByAppendingPathComponent:name]; NSString* base = name.stringByDeletingPathExtension; NSString* ext = name.pathExtension;
    for (int k = 1; [NSFileManager.defaultManager fileExistsAtPath:f]; k++) f = [folder stringByAppendingPathComponent:[NSString stringWithFormat:@"%@ (%d).%@", base, k, ext]];
    return f;
}

/** One photo the screens know about: from the library, or a file picked without access to the library. */
@interface Photo : NSObject
@property(nonatomic, strong) PHAsset* asset;
@property(nonatomic, copy) NSString* path;
@property(nonatomic, copy) NSString* name;
@property(nonatomic) long long size;
@end
@implementation Photo
@end

/** Hands a photo resource to a waiting thread. */
@interface Waiting : NSObject
@property(nonatomic, strong) dispatch_semaphore_t done;
@property(atomic, strong) NSError* error;
@property(atomic) BOOL left;
@end
@implementation Waiting
@end

@class Screen;
struct Phone : app::Host {
    __weak Screen* screen; NSMutableDictionary<NSString*, Photo*>* photos; std::atomic<int> stops{0};
    Phone() { photos = [NSMutableDictionary dictionary]; }
    void stopping() override { stops++; }
    Photo* photo(const std::string& id) { @synchronized(photos) { return photos[ns(id)]; } }

    /** The picture as the person sees it: the edited version when there is one. */
    static PHAssetResource* resource(PHAsset* a, bool video) {
        PHAssetResource* plain = nil; PHAssetResource* edited = nil;
        for (PHAssetResource* r in [PHAssetResource assetResourcesForAsset:a]) { if (r.type == (video ? PHAssetResourceTypeFullSizePairedVideo : PHAssetResourceTypeFullSizePhoto)) edited = r; else if (r.type == (video ? PHAssetResourceTypePairedVideo : PHAssetResourceTypePhoto)) plain = r; }
        return edited ?: plain;
    }
    static PHAsset* asset(NSString* local) { return local.length ? [PHAsset fetchAssetsWithLocalIdentifiers:@[ local ] options:nil].firstObject : nil; }

    /** Copies a resource to a file. iOS downloads it from iCloud first when only a small version is on the phone. */
    void fetch(PHAssetResource* r, const std::string& to) {
        if (!r) throw app::Fail("missing"); const int mine = stops; NSFileManager* fm = NSFileManager.defaultManager; NSString* tmp = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        Waiting* w = [Waiting new]; w.done = dispatch_semaphore_create(0); PHAssetResourceRequestOptions* o = [PHAssetResourceRequestOptions new]; o.networkAccessAllowed = YES;
        [PHAssetResourceManager.defaultManager writeDataForAssetResource:r toFile:[NSURL fileURLWithPath:tmp] options:o completionHandler:^(NSError* e) { w.error = e; dispatch_semaphore_signal(w.done); if (w.left) [NSFileManager.defaultManager removeItemAtPath:tmp error:nil]; }];
        while (dispatch_semaphore_wait(w.done, dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC)) != 0) if (stops != mine) { w.left = YES; throw app::Fail("stopped"); }
        if (w.error) { [fm removeItemAtPath:tmp error:nil]; throw app::Fail(full(w.error) ? "full" : "missing"); }
        unlink(to.c_str()); if (![fm moveItemAtPath:tmp toPath:ns(to) error:nil]) { [fm removeItemAtPath:tmp error:nil]; throw app::Fail("failed"); }
    }
    static bool full(NSError* e) { for (int i = 0; e && i < 4; i++, e = e.userInfo[NSUnderlyingErrorKey]) if (([e.domain isEqualToString:NSCocoaErrorDomain] && e.code == NSFileWriteOutOfSpaceError) || ([e.domain isEqualToString:NSPOSIXErrorDomain] && e.code == ENOSPC) || ([e.domain isEqualToString:PHPhotosErrorDomain] && e.code == PHPhotosErrorNotEnoughSpace)) return true; return false; }
    void copy(NSString* from, const std::string& to) { unlink(to.c_str()); NSError* e = nil; if (![NSFileManager.defaultManager copyItemAtPath:from toPath:ns(to) error:&e]) throw app::Fail(full(e) ? "full" : "missing"); }
    /** Where one of our addresses points to: "doc:name" is a file in our folder, a plain path is used as it is. */
    static NSString* path(const std::string& uri) { return uri.compare(0, 4, "doc:") == 0 ? [documents() stringByAppendingPathComponent:ns(uri.substr(4))] : ns(uri); }

    void read(const std::string& id, const std::string& to) override { @autoreleasepool { Photo* p = photo(id); if (!p) throw app::Fail("missing"); if (p.asset) fetch(resource(p.asset, false), to); else copy(p.path, to); } }
    void readUri(const std::string& uri, const std::string& to) override { @autoreleasepool { if (uri.compare(0, 3, "ph:") == 0) { PHAsset* a = asset(ns(uri.substr(3))); if (!a) throw app::Fail("missing"); fetch(resource(a, false), to); } else copy(path(uri), to); } }
    std::string name(const std::string& id) override { @autoreleasepool { Photo* p = photo(id); if (p.asset && !p.name) { NSString* n = nil; for (PHAssetResource* r in [PHAssetResource assetResourcesForAsset:p.asset]) if (r.type == PHAssetResourceTypePhoto) n = r.originalFilename; p.name = n; } return cs(p.name ?: @"photo"); } }
    std::string source(const std::string& id) override { Photo* p = photo(id); return p.asset ? "ph:" + cs(p.asset.localIdentifier) : ""; }
    std::string why(const std::string& id) override { @autoreleasepool {
        PHAsset* a = photo(id).asset; if (!a) return "-";
        if (a.representsBurst) return "burst";                 // deleting it would delete the whole series
        if (a.playbackStyle == PHAssetPlaybackStyleImageAnimated) return "moving";
        for (PHAssetResource* r in [PHAssetResource assetResourcesForAsset:a]) if (r.type == PHAssetResourceTypeAlternatePhoto || r.type == PHAssetResourceTypePhoto) { UTType* t = [UTType typeWithIdentifier:r.uniformTypeIdentifier]; if ([t conformsToType:UTTypeRAWImage]) return "raw"; }
        return "-"; } }
    bool canReplace(const std::string& id) override { PHAsset* a = photo(id).asset; return a && [a canPerformEditOperation:PHAssetEditOperationDelete]; }

    /** HEIC and others, turned the right way round, in ordinary (sRGB) colours. */
    void decode(const std::string&, const std::string& file, const std::string& raw, int& w, int& h) override { @autoreleasepool {
        CGImageSourceRef s = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:ns(file)], NULL); if (!s) throw app::Fail("unreadable");
        NSDictionary* p = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(s, 0, NULL)); const long long pw = [p[(id)kCGImagePropertyPixelWidth] longLongValue], ph = [p[(id)kCGImagePropertyPixelHeight] longLongValue];
        if (pw < 1 || ph < 1 || pw * ph > 26000000) { CFRelease(s); throw app::Fail(pw < 1 || ph < 1 ? "unreadable" : "toobig"); }
        NSDictionary* o = @{ (id)kCGImageSourceCreateThumbnailFromImageAlways : @YES, (id)kCGImageSourceCreateThumbnailWithTransform : @YES, (id)kCGImageSourceThumbnailMaxPixelSize : @(MAX(pw, ph)), (id)kCGImageSourceShouldCacheImmediately : @YES };
        CGImageRef i = CGImageSourceCreateThumbnailAtIndex(s, 0, (__bridge CFDictionaryRef)o); CFRelease(s); if (!i) throw app::Fail("unreadable");
        w = (int)CGImageGetWidth(i); h = (int)CGImageGetHeight(i); NSMutableData* d = [NSMutableData dataWithLength:(NSUInteger)w * h * 4]; CGColorSpaceRef c = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef x = d ? CGBitmapContextCreate(d.mutableBytes, w, h, 8, (size_t)w * 4, c, (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big) : NULL; CGColorSpaceRelease(c);
        if (x) { CGContextSetBlendMode(x, kCGBlendModeCopy); CGContextDrawImage(x, CGRectMake(0, 0, w, h), i); CGContextRelease(x); } CGImageRelease(i); if (!x) throw app::Fail("toobig");
        NSError* e = nil; if ((long long)w * h != pw * ph) throw app::Fail("unreadable"); if (![d writeToFile:ns(raw) options:0 error:&e]) throw app::Fail(full(e) ? "full" : "failed"); } }

    /** Puts a finished photo into the library, with the date, place, albums and heart of the original. A Live Photo keeps its motion. */
    std::string save(const std::string& name, const std::string& file, const std::string& id, bool gallery) override { @autoreleasepool {
        Photo* p = id.empty() ? nil : photo(id); PHAsset* old = p.asset; NSError* e = nil;
        if (!gallery) {
            NSString* f = freeName(documents(), ns(name)); if (![NSFileManager.defaultManager copyItemAtPath:ns(file) toPath:f error:&e]) throw app::Fail(full(e) ? "full" : "failed");
            if (old.creationDate) [NSFileManager.defaultManager setAttributes:@{ NSFileCreationDate : old.creationDate, NSFileModificationDate : old.creationDate } ofItemAtPath:f error:nil]; return "doc:" + cs(f.lastPathComponent);
        }
        NSString* movie = nil; if (old && (old.mediaSubtypes & PHAssetMediaSubtypePhotoLive)) { PHAssetResource* v = resource(old, true); if (v) { movie = [NSTemporaryDirectory() stringByAppendingPathComponent:[NSUUID.UUID.UUIDString stringByAppendingPathExtension:@"mov"]]; fetch(v, cs(movie)); } }
        NSMutableArray<PHAssetCollection*>* albums = [NSMutableArray array]; if (old) for (PHAssetCollection* c in [PHAssetCollection fetchAssetCollectionsContainingAsset:old withType:PHAssetCollectionTypeAlbum options:nil]) if ([c canPerformEditOperation:PHCollectionEditOperationAddContent]) [albums addObject:c];
        __block NSString* made = nil; NSURL* photoUrl = [NSURL fileURLWithPath:ns(file)]; NSString* title = ns(name);
        BOOL ok = [PHPhotoLibrary.sharedPhotoLibrary performChangesAndWait:^{
            PHAssetCreationRequest* r = [PHAssetCreationRequest creationRequestForAsset]; PHAssetResourceCreationOptions* o = [PHAssetResourceCreationOptions new]; o.originalFilename = title; o.uniformTypeIdentifier = UTTypeJPEG.identifier;
            [r addResourceWithType:PHAssetResourceTypePhoto fileURL:photoUrl options:o]; if (movie) [r addResourceWithType:PHAssetResourceTypePairedVideo fileURL:[NSURL fileURLWithPath:movie] options:nil];
            if (old) { r.creationDate = old.creationDate; r.location = old.location; r.favorite = old.favorite; }
            PHObjectPlaceholder* h = r.placeholderForCreatedAsset; made = h.localIdentifier; if (h) for (PHAssetCollection* c in albums) [[PHAssetCollectionChangeRequest changeRequestForAssetCollection:c] addAssets:@[ h ]];
        } error:&e];
        if (movie) [NSFileManager.defaultManager removeItemAtPath:movie error:nil]; if (!ok || !made) throw app::Fail(full(e) ? "full" : "failed"); return "ph:" + cs(made); } }
    void thumbnail(const std::string& bmp, const std::string& jpg) override { @autoreleasepool { UIImage* i = [UIImage imageWithContentsOfFile:ns(bmp)]; NSData* d = i ? UIImageJPEGRepresentation(i, 0.8) : nil; if (d) [d writeToFile:ns(jpg) atomically:YES]; } }
    void emit(const std::string& json) override;
    void share(const std::vector<std::string>& files, const std::vector<std::string>& uris, bool jpg) override;
};

@interface Screen : UIViewController <WKScriptMessageHandler, WKURLSchemeHandler, WKNavigationDelegate, PHPickerViewControllerDelegate, UIDocumentPickerDelegate>
- (void)openFile:(NSURL*)url;
- (void)awake;
- (void)say:(NSString*)json;
- (void)shareItems:(NSArray*)items;
@end

void Phone::emit(const std::string& json) { Screen* s = screen; NSString* j = ns(json); dispatch_async(dispatch_get_main_queue(), ^{ [s say:j]; }); }
void Phone::share(const std::vector<std::string>& files, const std::vector<std::string>& uris, bool jpg) { NSMutableArray* l = [NSMutableArray array]; for (auto& f : jpg ? files : uris) [l addObject:[NSURL fileURLWithPath:path(f)]]; Screen* s = screen; dispatch_async(dispatch_get_main_queue(), ^{ [s shareItems:l]; }); }

@implementation Screen {
    WKWebView* web; std::unique_ptr<Phone> phone; std::unique_ptr<app::Core> core; NSMutableSet* live; NSMutableDictionary<NSString*, NSString*>* known; NSString* shown;
    BOOL ready; NSURL* waiting; int photoNo, listNo; UIBackgroundTaskIdentifier task; dispatch_queue_t lists;
}

- (void)viewDidLoad {
    [super viewDidLoad]; UIColor* dark = [UIColor colorWithRed:12 / 255. green:13 / 255. blue:16 / 255. alpha:1]; self.view.backgroundColor = dark; live = [NSMutableSet set]; known = [NSMutableDictionary dictionary]; task = UIBackgroundTaskInvalid; lists = dispatch_queue_create("rgbmix.lists", DISPATCH_QUEUE_SERIAL);
    phone.reset(new Phone()); phone->screen = self; core.reset(new app::Core(*phone, cs([caches() stringByAppendingPathComponent:@"rgbmix"]), cs([support() stringByAppendingPathComponent:@"rgbmix"]), NSProcessInfo.processInfo.physicalMemory > 3500000000ULL ? 3 : 2));
    WKWebViewConfiguration* c = [WKWebViewConfiguration new]; [c setURLSchemeHandler:self forURLScheme:kHome]; [c.userContentController addScriptMessageHandler:self name:@"native"];
    NSString* bridge = @"window.IOS=true;window.Native=new Proxy({},{get:(_,n)=>(...a)=>window.webkit.messageHandlers.native.postMessage([n,...a.map(String)])});document.addEventListener('DOMContentLoaded',()=>{const s=document.createElement('style');s.textContent='*{-webkit-touch-callout:none;-webkit-user-select:none}html{touch-action:manipulation}';document.head.append(s)});";
    [c.userContentController addUserScript:[[WKUserScript alloc] initWithSource:bridge injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    web = [[WKWebView alloc] initWithFrame:self.view.bounds configuration:c]; web.navigationDelegate = self; web.opaque = NO; web.backgroundColor = dark; web.scrollView.backgroundColor = dark; web.scrollView.bounces = NO; web.scrollView.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    web.translatesAutoresizingMaskIntoConstraints = NO; [self.view addSubview:web];
    [NSLayoutConstraint activateConstraints:@[ [web.topAnchor constraintEqualToAnchor:self.view.topAnchor], [web.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor], [web.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor], [web.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor] ]];
    [web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:@"rgbmix://app/ui/index.html"]]];
}
- (UIStatusBarStyle)preferredStatusBarStyle { return UIStatusBarStyleLightContent; }
- (void)viewSafeAreaInsetsDidChange { [super viewSafeAreaInsetsDidChange]; if (ready) [self sendStart]; }
- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view { ready = NO; [live removeAllObjects]; [view reload]; }
- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)a decisionHandler:(void (^)(WKNavigationActionPolicy))decide { decide([a.request.URL.scheme isEqualToString:kHome] ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel); }
- (void)awake { if (ready) { [self sendStart]; [self loadPhotos]; } }

// ---------------------------------------------------------------- messages to the screens
- (void)say:(NSString*)json {
    if ([json hasPrefix:@"{\"on\":\"finished\""] || [json hasPrefix:@"{\"on\":\"error\""]) [self busy:NO];
    [web evaluateJavaScript:[NSString stringWithFormat:@"App.on(%@)", json] completionHandler:nil];
}
- (void)send:(const app::Json&)j { [self say:ns(j.end())]; }
- (NSUserDefaults*)prefs { return NSUserDefaults.standardUserDefaults; }
- (BOOL)agreed { return [self.prefs integerForKey:@"terms"] >= kTerms; }
- (BOOL)on:(NSString*)key { id v = [self.prefs objectForKey:key]; return v ? [v boolValue] : YES; }
- (NSString*)access { PHAuthorizationStatus s = [PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite]; return s == PHAuthorizationStatusAuthorized ? @"yes" : s == PHAuthorizationStatusLimited ? @"some" : @"ask"; }
- (void)sendStart {
    core->jpg = [self on:@"jpg"]; NSString* a = [self access];
    [self send:app::Json("start").put("agreed", (bool)[self agreed]).put("move", (bool)[self on:@"move"]).put("jpg", (bool)[self on:@"jpg"]).put("manageable", false).put("managed", false).put("top", (int)lround(self.view.safeAreaInsets.top)).put("access", [a isEqualToString:@"ask"] ? "ask" : shown ? a.UTF8String : "wait")];
}
/** Keeps the screen on, and asks iOS for a little more time when the person leaves the app. */
- (void)busy:(BOOL)on {
    UIApplication* app = UIApplication.sharedApplication; app.idleTimerDisabled = on;
    if (on && task == UIBackgroundTaskInvalid) task = [app beginBackgroundTaskWithExpirationHandler:^{ [self endTask]; }]; else if (!on) [self endTask];
}
- (void)endTask { if (task != UIBackgroundTaskInvalid) { UIBackgroundTaskIdentifier t = task; task = UIBackgroundTaskInvalid; [UIApplication.sharedApplication endBackgroundTask:t]; } }

// ---------------------------------------------------------------- what the screens can ask for
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m {
    if (![m.body isKindOfClass:NSArray.class]) return; NSArray* b = m.body; if (!b.count) return; NSString* f = b[0]; NSString* a = b.count > 1 ? b[1] : @""; NSString* a2 = b.count > 2 ? b[2] : @""; NSString* a3 = b.count > 3 ? b[3] : @"";
    std::vector<std::string> ids; for (NSString* i in [a componentsSeparatedByString:@","]) if (i.length) ids.push_back(cs(i)); const int q = MAX(40, MIN(100, a2.intValue));
    if ([f isEqualToString:@"ready"]) { ready = YES; [self sendStart]; [self loadPhotos]; [self handleWaiting]; }
    else if ([f isEqualToString:@"allow"]) [self allow];
    else if ([f isEqualToString:@"pick"]) [self pick];
    else if ([f isEqualToString:@"agree"]) { [self.prefs setInteger:kTerms forKey:@"terms"]; [self.prefs setObject:NSDate.date forKey:@"agreed"]; [self sendStart]; [self handleWaiting]; }
    else if ([f isEqualToString:@"setting"]) { if ([a isEqualToString:@"jpg"] || [a isEqualToString:@"move"]) [self.prefs setBool:[a2 isEqualToString:@"true"] forKey:a]; [self sendStart]; }
    else if ([f isEqualToString:@"open"]) core->open(cs(a));
    else if ([f isEqualToString:@"attempt"]) core->attempt(cs(a), q);
    else if ([f isEqualToString:@"squeeze"]) { if (![self agreed]) return; [self busy:YES]; core->squeeze(ids, q, cs(a3)); }
    else if ([f isEqualToString:@"replace"]) [self replace:ids];
    else if ([f isEqualToString:@"cancel"]) { core->cancel(); [self busy:NO]; }
    else if ([f isEqualToString:@"list"]) core->list();
    else if ([f isEqualToString:@"view"]) core->view(cs(a));
    else if ([f isEqualToString:@"share"]) core->share(ids, [a2 isEqualToString:@"true"]);
    else if ([f isEqualToString:@"toGallery"]) core->toGallery(cs(a));
    else if ([f isEqualToString:@"adopt"]) { UIDocumentPickerViewController* p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeItem ] asCopy:YES]; p.allowsMultipleSelection = YES; p.delegate = self; [self presentViewController:p animated:YES completion:nil]; }
}
- (void)trouble:(const char*)why { [self send:app::Json("error").put("why", why)]; }

- (void)allow {
    PHAuthorizationStatus s = [PHPhotoLibrary authorizationStatusForAccessLevel:PHAccessLevelReadWrite];
    if (s == PHAuthorizationStatusLimited) { [PHPhotoLibrary.sharedPhotoLibrary presentLimitedLibraryPickerFromViewController:self completionHandler:^(NSArray<NSString*>* more) { dispatch_async(dispatch_get_main_queue(), ^{ [self loadPhotos]; }); }]; return; }
    if (s == PHAuthorizationStatusDenied) { [UIApplication.sharedApplication openURL:[NSURL URLWithString:UIApplicationOpenSettingsURLString] options:@{} completionHandler:nil]; return; }      // iOS asks only once
    [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelReadWrite handler:^(PHAuthorizationStatus now) { dispatch_async(dispatch_get_main_queue(), ^{ if ([[self access] isEqualToString:@"ask"]) [self trouble:"denied"]; else { [self sendStart]; [self loadPhotos]; } }); }];
}

// ---------------------------------------------------------------- photos on the phone
/** The list goes out at once. Sizes take iOS longer, so they follow in groups. */
- (void)loadPhotos {
    NSString* access = [self access]; if ([access isEqualToString:@"ask"]) return; const int mine = ++listNo;
    dispatch_async(lists, ^{ @autoreleasepool {
        PHFetchOptions* o = [PHFetchOptions new]; o.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"creationDate" ascending:NO] ]; PHFetchResult<PHAsset*>* all = [PHAsset fetchAssetsWithMediaType:PHAssetMediaTypeImage options:o];
        NSMutableArray<NSString*>* order = [NSMutableArray arrayWithCapacity:all.count]; NSMutableString* s = [NSMutableString stringWithFormat:@"{\"on\":\"photos\",\"access\":\"%@\",\"items\":[", access]; NSMutableDictionary* pics = self->phone->photos;
        for (PHAsset* a in all) {
            NSString* i = self->known[a.localIdentifier]; if (!i) { i = [NSString stringWithFormat:@"m%d", self->photoNo++]; self->known[a.localIdentifier] = i; }
            Photo* p; @synchronized(pics) { p = pics[i]; if (!p) { p = [Photo new]; pics[i] = p; } else if (a.modificationDate && ![a.modificationDate isEqual:p.asset.modificationDate]) p.size = 0; p.asset = a; }
            if (order.count) [s appendString:@","]; [order addObject:i]; [s appendString:ns(app::Json().put("id", cs(i)).put("name", "Photo").put("size", p.size).end())];
        }
        [s appendString:@"]}"]; NSString* ids = [access stringByAppendingString:[order componentsJoinedByString:@","]];
        dispatch_async(dispatch_get_main_queue(), ^{ if (mine == self->listNo && ![ids isEqualToString:self->shown]) { self->shown = ids; [self say:s]; } });
        NSMutableArray* part = [NSMutableArray array]; NSUInteger at = 0;
        for (NSString* i in order) { @autoreleasepool {
            at++; Photo* p; @synchronized(pics) { p = pics[i]; } if (!p.size) { PHAssetResource* r = Phone::resource(p.asset, false); long long b = 0; @try { b = [[r valueForKey:@"fileSize"] longLongValue]; } @catch (NSException* none) { } p.size = b; if (b) [part addObject:[NSString stringWithFormat:@"\"%@\":%lld", i, b]]; }
            if (part.count >= 200 || (at == order.count && part.count)) { NSString* j = [NSString stringWithFormat:@"{\"on\":\"sizes\",\"of\":{%@}}", [part componentsJoinedByString:@","]]; [part removeAllObjects]; dispatch_async(dispatch_get_main_queue(), ^{ [self say:j]; }); }
        } }
    } });
}

/** Deletes the originals of finished photos. iOS shows its own question for this, and no app can switch that off. */
- (void)replace:(const std::vector<std::string>&)ids {
    if (![self agreed] || ![self on:@"move"]) { [self send:app::Json("replaced").put("n", 0)]; return; }
    std::vector<app::Item> l = core->replaceable(ids); NSMutableArray<NSString*>* locals = [NSMutableArray array]; for (auto& i : l) if (i.source.compare(0, 3, "ph:") == 0) [locals addObject:ns(i.source.substr(3))];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        PHFetchResult<PHAsset*>* old = [PHAsset fetchAssetsWithLocalIdentifiers:locals options:nil];
        void (^after)(BOOL, NSError*) = ^(BOOL ok, NSError* e) {
            NSMutableSet* still = [NSMutableSet set]; for (PHAsset* a in [PHAsset fetchAssetsWithLocalIdentifiers:locals options:nil]) [still addObject:a.localIdentifier];
            std::vector<std::string> gone; for (auto& i : l) if (i.source.compare(0, 3, "ph:") == 0 && ![still containsObject:ns(i.source.substr(3))]) gone.push_back(i.id); self->core->library.onlyOne(gone); const int n = (int)gone.size();
            dispatch_async(dispatch_get_main_queue(), ^{ if (n) [self send:app::Json("replaced").put("n", n)]; else [self say:@"{\"on\":\"notreplaced\"}"]; [self loadPhotos]; });
        };
        if (!old.count) { after(YES, nil); return; }
        [PHPhotoLibrary.sharedPhotoLibrary performChanges:^{ [PHAssetChangeRequest deleteAssets:old]; } completionHandler:after];
    });
}

// ---------------------------------------------------------------- picking and opening files
- (void)pick { PHPickerConfiguration* c = [[PHPickerConfiguration alloc] init]; c.selectionLimit = 0; c.filter = PHPickerFilter.imagesFilter; PHPickerViewController* p = [[PHPickerViewController alloc] initWithConfiguration:c]; p.delegate = self; [self presentViewController:p animated:YES completion:nil]; }
- (void)picker:(PHPickerViewController*)p didFinishPicking:(NSArray<PHPickerResult*>*)results {
    [p dismissViewControllerAnimated:YES completion:nil]; if (!results.count) return; dispatch_group_t g = dispatch_group_create(); NSMutableArray* got = [NSMutableArray array]; for (NSUInteger i = 0; i < results.count; i++) [got addObject:NSNull.null];
    [results enumerateObjectsUsingBlock:^(PHPickerResult* r, NSUInteger at, BOOL* stop) {
        dispatch_group_enter(g); [r.itemProvider loadFileRepresentationForTypeIdentifier:UTTypeImage.identifier completionHandler:^(NSURL* u, NSError* e) {
            if (u) { NSString* f = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString]; if ([NSFileManager.defaultManager copyItemAtPath:u.path toPath:f error:nil]) { Photo* x = [Photo new]; x.path = f; x.name = u.lastPathComponent; x.size = (long long)[[NSFileManager.defaultManager attributesOfItemAtPath:f error:nil] fileSize]; @synchronized(got) { got[at] = x; } } }
            dispatch_group_leave(g); }]; }];
    dispatch_group_notify(g, dispatch_get_main_queue(), ^{
        NSMutableArray* l = [NSMutableArray array]; for (id x in got) if ([x isKindOfClass:Photo.class]) { NSString* i = [NSString stringWithFormat:@"p%@", [NSUUID.UUID.UUIDString.lowercaseString stringByReplacingOccurrencesOfString:@"-" withString:@""]]; @synchronized(self->phone->photos) { self->phone->photos[i] = x; } [l addObject:ns(app::Json().put("id", cs(i)).put("name", cs(((Photo*)x).name)).put("size", ((Photo*)x).size).end())]; }
        if (!l.count) { [self trouble:"unreadable"]; return; } [self say:[NSString stringWithFormat:@"{\"on\":\"picked\",\"items\":[%@]}", [l componentsJoinedByString:@","]]]; });
}
/** .rgm files from the Files app go into our own folder, so that they stay on the list. */
- (void)documentPicker:(UIDocumentPickerViewController*)p didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    std::vector<std::pair<std::string, std::string>> l; NSFileManager* fm = NSFileManager.defaultManager;
    for (NSURL* u in urls) { if (![u.pathExtension.lowercaseString isEqualToString:@"rgm"]) continue; NSString* mine = [documents() stringByAppendingPathComponent:u.lastPathComponent]; if (![fm contentsEqualAtPath:mine andPath:u.path]) { mine = freeName(documents(), u.lastPathComponent); if (![fm copyItemAtPath:u.path toPath:mine error:nil]) continue; } l.push_back({ "doc:" + cs(mine.lastPathComponent), cs(mine.lastPathComponent) }); }
    core->adopt(l);
}
- (void)openFile:(NSURL*)url { waiting = url; [self handleWaiting]; }
- (void)handleWaiting {
    if (!waiting || !ready || ![self agreed]) return; NSURL* u = waiting; waiting = nil; BOOL open = [u startAccessingSecurityScopedResource]; NSString* f = [NSTemporaryDirectory() stringByAppendingPathComponent:@"opened.rgm"]; [NSFileManager.defaultManager removeItemAtPath:f error:nil];
    BOOL ok = [NSFileManager.defaultManager copyItemAtPath:u.path toPath:f error:nil]; if (open) [u stopAccessingSecurityScopedResource]; if (ok) core->viewUri(cs(f), cs(u.lastPathComponent)); else [self trouble:"missing"];
}
- (void)shareItems:(NSArray*)items { UIActivityViewController* v = [[UIActivityViewController alloc] initWithActivityItems:items applicationActivities:nil]; v.popoverPresentationController.sourceView = self.view; v.popoverPresentationController.sourceRect = CGRectMake(CGRectGetMidX(self.view.bounds), CGRectGetMaxY(self.view.bounds) - 60, 1, 1); [self presentViewController:v animated:YES completion:nil]; }

// ---------------------------------------------------------------- files for the screens
- (void)answer:(id<WKURLSchemeTask>)t data:(NSData*)d type:(NSString*)type {
    dispatch_async(dispatch_get_main_queue(), ^{
        if (![self->live containsObject:t]) return; [self->live removeObject:t]; const BOOL keep = [type isEqualToString:@"image/jpeg"];
        NSHTTPURLResponse* r = [[NSHTTPURLResponse alloc] initWithURL:t.request.URL statusCode:d ? 200 : 404 HTTPVersion:@"HTTP/1.1" headerFields:@{ @"Content-Type" : type, @"Content-Length" : [NSString stringWithFormat:@"%lu", (unsigned long)d.length], @"Cache-Control" : keep ? @"max-age=3600" : @"no-store" }];
        [t didReceiveResponse:r]; if (d) [t didReceiveData:d]; [t didFinish]; });
}
- (void)webView:(WKWebView*)view startURLSchemeTask:(id<WKURLSchemeTask>)t {
    [live addObject:t]; NSArray<NSString*>* p = t.request.URL.pathComponents; if (p.count != 3) { [self answer:t data:nil type:@"text/plain"]; return; } NSString* kind = p[1]; NSString* name = p[2];
    if ([kind isEqualToString:@"thumb"]) { [self thumb:name for:t]; return; }
    NSString* e = name.pathExtension; NSString* type = [e isEqualToString:@"html"] ? @"text/html" : [e isEqualToString:@"css"] ? @"text/css" : [e isEqualToString:@"js"] ? @"text/javascript" : [e isEqualToString:@"ttf"] ? @"font/ttf" : [kind isEqualToString:@"lib"] ? @"image/jpeg" : @"image/bmp"; NSString* f = nil;
    if ([kind isEqualToString:@"ui"]) f = [[NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"ui"] stringByAppendingPathComponent:name.lastPathComponent]; else if ([kind isEqualToString:@"f"]) f = ns(core->previewFile(cs(name))); else if ([kind isEqualToString:@"lib"]) f = ns(core->thumbFile(cs(name)));
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ [self answer:t data:f.length ? [NSData dataWithContentsOfFile:f] : nil type:type]; });
}
- (void)webView:(WKWebView*)view stopURLSchemeTask:(id<WKURLSchemeTask>)t { [live removeObject:t]; }
- (void)thumb:(NSString*)i for:(id<WKURLSchemeTask>)t {
    Photo* p = phone->photo(cs(i)); if (!p) { [self answer:t data:nil type:@"text/plain"]; return; }
    if (!p.asset) { NSString* f = p.path; dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ UIImage* x = [[UIImage imageWithContentsOfFile:f] imageByPreparingThumbnailOfSize:CGSizeMake(400, 400)]; [self answer:t data:x ? UIImageJPEGRepresentation(x, 0.8) : nil type:@"image/jpeg"]; }); return; }
    PHImageRequestOptions* o = [PHImageRequestOptions new]; o.networkAccessAllowed = YES; o.deliveryMode = PHImageRequestOptionsDeliveryModeHighQualityFormat; o.resizeMode = PHImageRequestOptionsResizeModeFast;
    [PHImageManager.defaultManager requestImageForAsset:p.asset targetSize:CGSizeMake(300, 300) contentMode:PHImageContentModeAspectFill options:o resultHandler:^(UIImage* x, NSDictionary* info) { dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ [self answer:t data:x ? UIImageJPEGRepresentation(x, 0.8) : nil type:@"image/jpeg"]; }); }];
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow* window;
@end
@implementation AppDelegate
- (BOOL)application:(UIApplication*)app didFinishLaunchingWithOptions:(NSDictionary*)o { self.window = [[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds]; self.window.rootViewController = [Screen new]; [self.window makeKeyAndVisible]; return YES; }
- (BOOL)application:(UIApplication*)app openURL:(NSURL*)url options:(NSDictionary<UIApplicationOpenURLOptionsKey, id>*)o { if (!url.isFileURL) return NO; [(Screen*)self.window.rootViewController openFile:url]; return YES; }
- (void)applicationDidBecomeActive:(UIApplication*)app { [(Screen*)self.window.rootViewController awake]; }
@end
int main(int argc, char** argv) { @autoreleasepool { return UIApplicationMain(argc, argv, nil, NSStringFromClass(AppDelegate.class)); } }
