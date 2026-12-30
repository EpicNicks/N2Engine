#import "DemoAds.h"

@implementation DemoAds
+ (void)showFrom:(UIViewController *)controller closed:(void (^)(NSString *appId))closed
{
    UIViewController *advertisement = [[UIViewController alloc] init];
    advertisement.view.backgroundColor = [UIColor colorWithWhite:0 alpha:0.5];
    // The game's own view controller does not disappear under this style
    advertisement.modalPresentationStyle = UIModalPresentationOverFullScreen;
    [controller presentViewController:advertisement animated:YES completion:^{
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            [controller dismissViewControllerAnimated:YES completion:^{
                closed([NSBundle.mainBundle objectForInfoDictionaryKey:@"DemoAdsAppId"]);
            }];
        });
    }];
}
@end
