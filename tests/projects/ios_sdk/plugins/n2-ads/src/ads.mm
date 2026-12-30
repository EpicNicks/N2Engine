// Shows a made-up SDK's advertisement from a script and posts an event when it closed (docs/apple.html#plugins-sdk)
#include <n2plugin.h>

#import <DemoAds/DemoAds.h>
#import <DemoStats/DemoStats.h>
#import <StoreKit/StoreKit.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    const n2_host *g_host = nullptr;
    int g_frames = 0; // the main thread's, like everything here

    int fail(char *error, const std::uint32_t capacity, const char *message)
    {
        std::snprintf(error, capacity, "%s", message);
        return 1;
    }

    /// The text of a file in the app or in one of its bundles
    NSString *Resource(NSBundle *bundle, NSString *name)
    {
        NSString *path = [bundle pathForResource:name ofType:@"txt"];
        NSString *text = path == nil ? nil : [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
        return text == nil ? @"(none)" : [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    }

    NSBundle *Inner(NSString *name)
    {
        NSURL *url = [NSBundle.mainBundle URLForResource:name withExtension:@"bundle"];
        return url == nil ? nil : [NSBundle bundleWithURL:url];
    }

    int frame(void *, const n2_value *, std::uint32_t, n2_value *, char *, std::uint32_t)
    {
        ++g_frames;
        return 0;
    }

    int show(void *, const n2_value *, std::uint32_t, n2_value *, char *error, const std::uint32_t capacity)
    {
        n2_platform platform{};
        platform.struct_size = sizeof(platform);
        if (g_host->get_platform(g_host->context, &platform) != 0 || platform.kind != N2_PLATFORM_IOS || platform.view_controller == nullptr)
        {
            return fail(error, capacity, "no view controller to show it over");
        }
        const int before = g_frames;
        [DemoAds showFrom:(__bridge UIViewController *)platform.view_controller closed:^(NSString *appId) {
            // The category is in the static SDK, whose code is linked only with -ObjC; its class is Swift
            NSString *text = [NSString stringWithFormat:@"%@, %d frames while it was there, %@, %@, %@, %@, %@", appId, g_frames - before,
                                                        [[[DemoStats alloc] init] name], [@"x" demoStatsTwice], Resource(NSBundle.mainBundle, @"n2ads"),
                                                        Resource(Inner(@"N2Ads"), @"inner"), Resource(Inner(@"DemoStats"), @"stats")];
            const char *data = text.UTF8String;
            g_host->post_event(g_host->context, "closed", data, static_cast<std::uint32_t>(std::strlen(data)));
        }];
        return 0;
    }
}

N2_PLUGIN_ENTRY(n2_ads)
{
    constexpr std::uint64_t needed = N2_FEATURE_POST_EVENT | N2_FEATURE_PLATFORM;
    if (host->abi < N2_PLUGIN_ABI || (host->engine_features & needed) != needed)
    {
        return fail(error, error_capacity, "the engine is older than this plugin");
    }
    g_host = host;
    info->abi = N2_PLUGIN_ABI;
    info->name = "n2-ads";
    info->version = "1.0";
    if ([SKPaymentQueue class] == nil)
    {
        return fail(error, error_capacity, "StoreKit is not linked");
    }
    if (host->register_function(host->context, "frame", frame, nullptr) != 0 || host->register_function(host->context, "show", show, nullptr) != 0)
    {
        return fail(error, error_capacity, "a function could not be registered");
    }
    return 0;
}
