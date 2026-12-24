// SPDX-License-Identifier: BSD-2-Clause
// Resolve the parent's file and folder bookmarks before opening project files.
// Keep their URLs available to GUI helpers and nested compiler subprocesses.
#import <Foundation/Foundation.h>
#include "macos_project_access.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if !__has_feature(objc_arc)
#error "Project access requires Objective-C automatic reference counting"
#endif

static NSArray<NSURL *> *projectURLs;

CFArrayRef fusecraft_project_access_urls(void) {
    return (__bridge CFArrayRef)projectURLs;
}

static void closeProjectAccess(void) {
    for (NSURL *url in projectURLs) [url stopAccessingSecurityScopedResource];
    projectURLs = nil;
}

static bool restoreProjectAccess(const char *encoded) {
    @autoreleasepool {

        if (strnlen(encoded, 262145) > 262144) return false;
        NSString *text = [NSString stringWithUTF8String:encoded];
        if (!text) return false;
        NSData *data = [[NSData alloc] initWithBase64EncodedString:text options:0];
        if (!data) return false;
        id value = [NSPropertyListSerialization propertyListWithData:data
            options:NSPropertyListImmutable format:NULL error:NULL];
        if (![value isKindOfClass:[NSArray class]] || [value count] > 64) return false;
        NSMutableArray<NSURL *> *opened = [NSMutableArray array];
        projectURLs = opened;
        for (id bookmark in value) {
            if (![bookmark isKindOfClass:[NSData class]] || [bookmark length] > 65536)
                return false;
            NSURL *url = [NSURL URLByResolvingBookmarkData:bookmark
                options:NSURLBookmarkResolutionWithoutUI relativeToURL:nil
                bookmarkDataIsStale:NULL error:NULL];
            // Implicit-scope bookmarks start access when resolved.
            if (!url || !url.isFileURL) return false;
            [opened addObject:url];
        }
        if (atexit(closeProjectAccess) != 0) return false;
        return true;
    }
}

__attribute__((constructor)) static void openProjectAccess(void) {
    const char *encoded = getenv("FUSECRAFT_PROJECT_ACCESS");
    if (!encoded || !*encoded) return;
    if (!restoreProjectAccess(encoded)) {
        closeProjectAccess();
        fputs("FuseCraft: could not restore project folder access\n", stderr);
        _exit(78);
    }
}
