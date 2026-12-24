#include "software_update.h"

#import <Foundation/Foundation.h>
#import <Sparkle/Sparkle.h>

// A user default that points the updater at another feed, for testing a
// release before it is published. Updates from it must still be signed.
static NSString *const kFeedOverride = @"FuseCraftUpdateFeedURL";

@interface FuseCraftUpdaterDelegate : NSObject <SPUUpdaterDelegate>
@end

@implementation FuseCraftUpdaterDelegate
- (nullable NSString *)feedURLStringForUpdater:(SPUUpdater *)updater {
    (void)updater;
    NSString *override = [[NSUserDefaults standardUserDefaults] stringForKey:kFeedOverride];
    return override.length > 0 ? override : nil;
}
@end

namespace SoftwareUpdate {
namespace {
SPUStandardUpdaterController *controller = nil;
FuseCraftUpdaterDelegate *delegate = nil;
} // namespace

bool available() {
    NSBundle *bundle = [NSBundle mainBundle];
    if (![bundle.bundlePath.pathExtension isEqualToString:@"app"]) return false;
    NSDictionary *info = bundle.infoDictionary;
    return [info[@"SUFeedURL"] length] > 0 && [info[@"SUPublicEDKey"] length] > 0;
}

void start() {
    if (controller || !available()) return;
    delegate = [[FuseCraftUpdaterDelegate alloc] init];
    controller = [[SPUStandardUpdaterController alloc] initWithStartingUpdater:YES
                                                               updaterDelegate:delegate
                                                            userDriverDelegate:nil];
}

void checkForUpdates() {
    start();
    if (controller) [controller checkForUpdates:nil];
}

bool automaticChecks() {
    start();
    return controller && controller.updater.automaticallyChecksForUpdates;
}

void setAutomaticChecks(bool on) {
    start();
    if (controller) controller.updater.automaticallyChecksForUpdates = on;
}

} // namespace SoftwareUpdate
