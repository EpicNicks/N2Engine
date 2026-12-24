#pragma once
#if defined(_WIN32)
#if defined(n2vendored_sdk_EXPORTS)
#define VENDOR_API __declspec(dllexport)
#else
#define VENDOR_API __declspec(dllimport)
#endif
#else
#define VENDOR_API __attribute__((visibility("default")))
#endif

VENDOR_API int vendor_answer(void);
