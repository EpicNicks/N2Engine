#import <UIKit/UIKit.h>

/// A made-up advertising SDK: an id from Info.plist, a view controller over the game, and a callback when it is gone
@interface DemoAds : NSObject
+ (void)showFrom:(UIViewController *)controller closed:(void (^)(NSString *appId))closed;
@end
