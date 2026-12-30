// Shows a made-up SDK's advertisement from a script and posts an event when it closed (docs/android.html#plugins-sdk)
#include <n2plugin.h>

#include <jni.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace
{
    const n2_host *g_host = nullptr;
    std::atomic<int> g_frames{0};
    jclass g_bridge = nullptr; // a global reference
    jmethodID g_show = nullptr;

    int fail(char *error, const std::uint32_t capacity, const char *message)
    {
        std::snprintf(error, capacity, "%s", message);
        return 1;
    }

    /// The game's thread: the player attached it to the Java machine
    JNIEnv *Environment(n2_platform &platform)
    {
        std::memset(&platform, 0, sizeof(platform));
        platform.struct_size = sizeof(platform);
        JNIEnv *env = nullptr;
        if (g_host->get_platform(g_host->context, &platform) != 0 || platform.kind != N2_PLATFORM_ANDROID ||
            static_cast<JavaVM *>(platform.java_vm)->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK)
        {
            return nullptr;
        }
        return env;
    }

    bool Failed(JNIEnv *env)
    {
        if (!env->ExceptionCheck())
        {
            return false;
        }
        env->ExceptionDescribe();
        env->ExceptionClear();
        return true;
    }

    jint JNICALL Frames(JNIEnv *, jclass) { return g_frames.load(); }

    /// On the app's UI thread
    void JNICALL Closed(JNIEnv *env, jclass, jstring text)
    {
        const char *data = env->GetStringUTFChars(text, nullptr);
        if (data != nullptr)
        {
            g_host->post_event(g_host->context, "closed", data, static_cast<std::uint32_t>(std::strlen(data)));
            env->ReleaseStringUTFChars(text, data);
        }
    }

    /// FindClass on this thread knows only the system's classes: the app's come from its class loader
    bool FindBridge(JNIEnv *env, jobject activity)
    {
        const jmethodID getLoader = env->GetMethodID(env->FindClass("java/lang/Class"), "getClassLoader", "()Ljava/lang/ClassLoader;");
        const jobject loader = env->CallObjectMethod(env->GetObjectClass(activity), getLoader);
        const jmethodID load = env->GetMethodID(env->FindClass("java/lang/ClassLoader"), "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
        const auto bridge = static_cast<jclass>(env->CallObjectMethod(loader, load, env->NewStringUTF("com.example.n2ads.Bridge")));
        if (Failed(env))
        {
            return false;
        }
        const JNINativeMethod natives[] = {
            {"frames", "()I", reinterpret_cast<void *>(&Frames)},
            {"closed", "(Ljava/lang/String;)V", reinterpret_cast<void *>(&Closed)},
        };
        g_show = env->GetStaticMethodID(bridge, "show", "(Landroid/app/Activity;)V");
        if (Failed(env) || env->RegisterNatives(bridge, natives, 2) != JNI_OK)
        {
            Failed(env);
            return false;
        }
        g_bridge = static_cast<jclass>(env->NewGlobalRef(bridge));
        return true;
    }

    int frame(void *, const n2_value *, std::uint32_t, n2_value *, char *, std::uint32_t)
    {
        ++g_frames;
        return 0;
    }

    int show(void *, const n2_value *, std::uint32_t, n2_value *, char *error, const std::uint32_t capacity)
    {
        n2_platform platform;
        JNIEnv *env = Environment(platform);
        if (env == nullptr)
        {
            return fail(error, capacity, "no activity to show it over");
        }
        env->CallStaticVoidMethod(g_bridge, g_show, static_cast<jobject>(platform.activity));
        return Failed(env) ? fail(error, capacity, "the SDK threw (see the log)") : 0;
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
    n2_platform platform;
    JNIEnv *env = Environment(platform);
    if (env == nullptr)
    {
        return fail(error, error_capacity, "it is for Android");
    }
    // The references made here end with the frame: this thread does not go back to Java, which would let go of them
    if (env->PushLocalFrame(16) != 0)
    {
        return fail(error, error_capacity, "out of memory");
    }
    const bool found = FindBridge(env, static_cast<jobject>(platform.activity));
    env->PopLocalFrame(nullptr);
    if (!found)
    {
        return fail(error, error_capacity, "the app has no com.example.n2ads.Bridge");
    }
    if (host->register_function(host->context, "frame", frame, nullptr) != 0 || host->register_function(host->context, "show", show, nullptr) != 0)
    {
        return fail(error, error_capacity, "a function could not be registered");
    }
    return 0;
}
