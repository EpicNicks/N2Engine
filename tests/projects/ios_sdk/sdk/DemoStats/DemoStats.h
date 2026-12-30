#import <Foundation/Foundation.h>

/// A made-up static SDK, written in Swift (Stats.swift) with an Objective-C category beside it
@interface DemoStats : NSObject
- (NSString *)name;
@end

@interface NSString (DemoStats)
- (NSString *)demoStatsTwice;
@end
