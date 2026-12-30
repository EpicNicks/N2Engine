#import <Foundation/Foundation.h>

@implementation NSString (DemoStats)
- (NSString *)demoStatsTwice
{
    return [self stringByAppendingString:self];
}
@end
