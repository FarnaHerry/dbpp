#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <string.h>

// C strings cross the C++ module boundary with explicit ownership.
extern "C" char* DbppMacContentType(const char* suffix) {
  @autoreleasepool {
    if (@available(macOS 12.0, *)) {
      UTType* type = [UTType typeWithFilenameExtension:[NSString stringWithUTF8String:suffix]];
      if (type) return strdup(type.identifier.UTF8String);
    }
    return nullptr;
  }
}

extern "C" char* DbppMacDefaultBundle(const char* identifier, char** name) {
  @autoreleasepool {
    if (@available(macOS 12.0, *)) {
      UTType* type = [UTType typeWithIdentifier:[NSString stringWithUTF8String:identifier]];
      if (!type) return nullptr;
      NSURL* url = [NSWorkspace.sharedWorkspace URLForApplicationToOpenContentType:type];
      if (!url) return nullptr;
      NSString* bundle = [NSBundle bundleWithURL:url].bundleIdentifier;
      *name = strdup(url.URLByDeletingPathExtension.lastPathComponent.UTF8String);
      return bundle ? strdup(bundle.UTF8String) : nullptr;
    }
    return nullptr;
  }
}

// Called only by the association worker. AppKit may ask for confirmation on
// the main queue. Wait on the worker so prompts for several types stay serial.
extern "C" bool DbppMacSetDefault(const char* identifier, const char* bundle) {
  @autoreleasepool {
    if (@available(macOS 12.0, *)) {
      UTType* type = [UTType typeWithIdentifier:[NSString stringWithUTF8String:identifier]];
      NSWorkspace* workspace = NSWorkspace.sharedWorkspace;
      NSURL* app = bundle ? [workspace URLForApplicationWithBundleIdentifier:
                                      [NSString stringWithUTF8String:bundle]]
                          : NSBundle.mainBundle.bundleURL;
      if (!type || !app) return false;
      dispatch_semaphore_t done = dispatch_semaphore_create(0);
      __block bool success = false;
      dispatch_async(dispatch_get_main_queue(), ^{
        [workspace setDefaultApplicationAtURL:app toOpenContentType:type
                            completionHandler:^(NSError* error) {
          success = error == nil;
          dispatch_semaphore_signal(done);
        }];
      });
      const auto deadline = dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_SEC);
      return dispatch_semaphore_wait(done, deadline) == 0 && success;
    }
    return false;
  }
}
