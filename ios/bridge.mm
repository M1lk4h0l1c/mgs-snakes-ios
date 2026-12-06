// iOS platform bridge: Files document picker, system HTTPS and small device facts.
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <dispatch/dispatch.h>

#include <algorithm>

#include "bridge.h"

namespace {
NSString* ns(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }

bool exclude(NSString* path) {
    if (path == nil) return false;
    NSURL* url = [NSURL fileURLWithPath:path];
    NSError* error = nil;
    const BOOL ok = [url setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:&error];
    return ok && error == nil;
}

UIWindow* keyWindow() {
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:[UIWindowScene class]]) continue;
        for (UIWindow* window in ((UIWindowScene*)scene).windows)
            if (window.isKeyWindow) return window;
    }
    return nil;
}

NSURL* documentsURL() {
    NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    return paths.firstObject ? [NSURL fileURLWithPath:paths.firstObject isDirectory:YES] : nil;
}
}  // namespace

@interface R2DocumentPicker : NSObject <UIDocumentPickerDelegate>
@property(nonatomic, strong) dispatch_semaphore_t done;
@property(nonatomic, copy) NSString* result;
@end

@implementation R2DocumentPicker
- (void)documentPicker:(UIDocumentPickerViewController*)controller didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSURL* source = urls.firstObject;
    NSURL* documents = documentsURL();
    if (source != nil && documents != nil) {
        // asCopy: the picker already made a local copy in the app's temporary folder. Moving it
        // into Documents is fast; fall back to a copy if the provider gave a foreign volume.
        const BOOL access = [source startAccessingSecurityScopedResource];
        NSURL* destination = [documents URLByAppendingPathComponent:source.lastPathComponent];
        NSFileManager* fm = [NSFileManager defaultManager];
        [fm removeItemAtURL:destination error:nil];
        NSError* error = nil;
        if (![fm moveItemAtURL:source toURL:destination error:&error]) {
            error = nil;
            if ([fm copyItemAtURL:source toURL:destination error:&error]) {
                [fm removeItemAtURL:source error:nil];
            }
        }
        if (access) [source stopAccessingSecurityScopedResource];
        if (error == nil) {
            exclude(destination.path);
            self.result = destination.path;
        } else {
            NSLog(@"Twin Snakes Recomp: cannot import %@: %@", source.lastPathComponent, error.localizedDescription);
        }
    }
    dispatch_semaphore_signal(self.done);
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
    (void)controller;
    dispatch_semaphore_signal(self.done);
}
@end

namespace rt::ios {
bool excludeFromBackup(const std::string& path) {
    @autoreleasepool {
        return exclude(ns(path));
    }
}

int excludeDiscsFromBackup(const std::string& folder) {
    @autoreleasepool {
        NSFileManager* fm = [NSFileManager defaultManager];
        NSString* dir = ns(folder);
        if (dir == nil) return 0;
        NSError* error = nil;
        NSArray<NSString*>* names = [fm contentsOfDirectoryAtPath:dir error:&error];
        if (names == nil) return 0;
        NSSet<NSString*>* extensions = [NSSet setWithObjects:@"iso", @"gcm", @"rvz", @"wia", @"gcz", nil];
        int count = 0;
        for (NSString* name in names) {
            NSString* ext = [[name pathExtension] lowercaseString];
            if (![extensions containsObject:ext]) continue;
            if (exclude([dir stringByAppendingPathComponent:name])) count++;
        }
        return count;
    }
}

std::string pickDiscDocument() {
    if ([NSThread isMainThread]) return {};  // the caller waits; presenting on the main thread would deadlock
    @autoreleasepool {
        R2DocumentPicker* picker = [R2DocumentPicker new];
        picker.done = dispatch_semaphore_create(0);
        dispatch_async(dispatch_get_main_queue(), ^{
          UIWindow* window = keyWindow();
          UIViewController* root = window.rootViewController;
          while (root.presentedViewController != nil) root = root.presentedViewController;
          if (root == nil) {
              dispatch_semaphore_signal(picker.done);
              return;
          }
          UIDocumentPickerViewController* controller =
              [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[ UTTypeData ] asCopy:YES];
          controller.delegate = picker;
          controller.allowsMultipleSelection = NO;
          [root presentViewController:controller animated:YES completion:nil];
        });
        const intptr_t timedOut = dispatch_semaphore_wait(
            picker.done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)600 * NSEC_PER_SEC));
        if (timedOut != 0) return {};
        return picker.result != nil ? std::string(picker.result.UTF8String ?: "") : std::string();
    }
}

HttpResponse httpFetch(const std::string& url, const std::string& post, const std::string& contentType,
                       const std::string& userAgent, const std::vector<std::string>& headers, int timeoutSeconds) {
    HttpResponse out;
    @autoreleasepool {
        NSURL* nsurl = [NSURL URLWithString:ns(url)];
        if (nsurl == nil) return out;
        const NSTimeInterval timeout = timeoutSeconds > 0 ? timeoutSeconds : 300;
        NSMutableURLRequest* request =
            [NSMutableURLRequest requestWithURL:nsurl
                                    cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                timeoutInterval:timeout];
        request.HTTPMethod = post.empty() ? @"GET" : @"POST";
        if (!userAgent.empty()) [request setValue:ns(userAgent) forHTTPHeaderField:@"User-Agent"];
        if (!post.empty()) {
            request.HTTPBody = [NSData dataWithBytes:post.data() length:post.size()];
            [request setValue:ns(contentType.empty() ? "application/x-www-form-urlencoded" : contentType)
                forHTTPHeaderField:@"Content-Type"];
        }
        for (const std::string& line : headers) {
            const size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string name = line.substr(0, colon);
            std::string value = line.substr(colon + 1);
            while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
            if (!name.empty()) [request setValue:ns(value) forHTTPHeaderField:ns(name)];
        }

        __block NSData* data = nil;
        __block NSURLResponse* response = nil;
        __block NSError* error = nil;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        NSURLSessionDataTask* task = [[NSURLSession sharedSession]
            dataTaskWithRequest:request
              completionHandler:^(NSData* body, NSURLResponse* reply, NSError* failure) {
                data = body;
                response = reply;
                error = failure;
                dispatch_semaphore_signal(done);
              }];
        [task resume];
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(timeout + 5) * NSEC_PER_SEC)) != 0) {
            [task cancel];
            return out;
        }
        if (error != nil || ![response isKindOfClass:[NSHTTPURLResponse class]]) return out;
        out.ok = true;
        out.status = int(((NSHTTPURLResponse*)response).statusCode);
        if (data.length != 0) out.body.assign(static_cast<const char*>(data.bytes), data.length);
    }
    return out;
}

double screenAspect() {
    @autoreleasepool {
        UIScreen* screen = keyWindow().windowScene.screen;
        if (screen == nil) return 16.0 / 9.0;
        CGRect bounds = screen.nativeBounds;
        if (bounds.size.width <= 0 || bounds.size.height <= 0) return 16.0 / 9.0;
        return double(std::max(bounds.size.width, bounds.size.height) / std::min(bounds.size.width, bounds.size.height));
    }
}

bool isPad() {
    return UIDevice.currentDevice.userInterfaceIdiom == UIUserInterfaceIdiomPad;
}
}  // namespace rt::ios
