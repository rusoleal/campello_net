// Android's Wi-Fi multicast lock, through JNI (android/java_vm.hpp).

#include "../discovery/multicast_lock.hpp"

#if defined(__ANDROID__)

#include "campello_net/android/java_vm.hpp"

#include <android/log.h>
#include <mutex>

namespace systems::leal::campello_net {

namespace {

std::mutex g_mutex;
JavaVM* g_vm = nullptr;
jobject g_context = nullptr; // global ref: the application context
jobject g_lock = nullptr;    // global ref: the WifiManager.MulticastLock
int g_holds = 0;

void log(const char* what) {
    __android_log_print(ANDROID_LOG_INFO, "campello_net", "multicast lock: %s", what);
}

/// The calling thread's JNIEnv, attaching it for the time it lives if it
/// wasn't attached.
class Env {
public:
    explicit Env(JavaVM* vm) : vm_(vm) {
        if (vm_ == nullptr) {
            return;
        }
        void* env = nullptr;
        const jint got = vm_->GetEnv(&env, JNI_VERSION_1_6);
        if (got == JNI_OK) {
            env_ = static_cast<JNIEnv*>(env);
        } else if (got == JNI_EDETACHED && vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
            attached_ = true;
        }
    }
    ~Env() {
        if (attached_) {
            vm_->DetachCurrentThread();
        }
    }
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;
    JNIEnv* operator->() const {
        return env_;
    }
    explicit operator bool() const {
        return env_ != nullptr;
    }
    JNIEnv* get() const {
        return env_;
    }

private:
    JavaVM* vm_;
    JNIEnv* env_ = nullptr;
    bool attached_ = false;
};

/// True (and cleared) if a Java exception is pending.
bool failed(JNIEnv* env) {
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return true;
    }
    return false;
}

/// The app's Application, from android.app.ActivityThread.
jobject current_application(JNIEnv* env) {
    jclass thread = env->FindClass("android/app/ActivityThread");
    if (failed(env) || thread == nullptr) {
        return nullptr;
    }
    jmethodID current = env->GetStaticMethodID(thread, "currentApplication", "()Landroid/app/Application;");
    jobject app = failed(env) || current == nullptr ? nullptr : env->CallStaticObjectMethod(thread, current);
    if (failed(env)) {
        app = nullptr;
    }
    env->DeleteLocalRef(thread);
    return app;
}

/// WifiManager.createMulticastLock("campello_net"), not reference counted
/// (we count). Null if anything fails.
jobject create_lock(JNIEnv* env) {
    jobject context = g_context != nullptr ? env->NewLocalRef(g_context) : current_application(env);
    if (context == nullptr) {
        log("no context: discovery runs without it");
        return nullptr;
    }
    jobject lock = nullptr;
    jclass context_class = env->FindClass("android/content/Context");
    jmethodID get_service =
        env->GetMethodID(context_class, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jstring wifi = env->NewStringUTF("wifi");
    jobject manager = failed(env) ? nullptr : env->CallObjectMethod(context, get_service, wifi);
    if (failed(env)) {
        manager = nullptr;
    }
    if (manager != nullptr) {
        jclass manager_class = env->GetObjectClass(manager);
        jmethodID create = env->GetMethodID(manager_class, "createMulticastLock",
                                            "(Ljava/lang/String;)Landroid/net/wifi/WifiManager$MulticastLock;");
        jstring tag = env->NewStringUTF("campello_net");
        jobject local = failed(env) ? nullptr : env->CallObjectMethod(manager, create, tag);
        if (failed(env)) {
            local = nullptr;
        }
        if (local != nullptr) {
            jclass lock_class = env->GetObjectClass(local);
            jmethodID counted = env->GetMethodID(lock_class, "setReferenceCounted", "(Z)V");
            env->CallVoidMethod(local, counted, JNI_FALSE);
            if (!failed(env)) {
                lock = env->NewGlobalRef(local);
            }
            env->DeleteLocalRef(lock_class);
            env->DeleteLocalRef(local);
        }
        env->DeleteLocalRef(tag);
        env->DeleteLocalRef(manager_class);
        env->DeleteLocalRef(manager);
    } else {
        log("no WifiManager: discovery runs without it");
    }
    env->DeleteLocalRef(wifi);
    env->DeleteLocalRef(context_class);
    env->DeleteLocalRef(context);
    return lock;
}

/// Calls lock.acquire() or lock.release(). False if Java refused (no
/// CHANGE_WIFI_MULTICAST_STATE permission).
bool call(JNIEnv* env, const char* method) {
    jclass lock_class = env->GetObjectClass(g_lock);
    jmethodID m = env->GetMethodID(lock_class, method, "()V");
    env->CallVoidMethod(g_lock, m);
    env->DeleteLocalRef(lock_class);
    return !failed(env);
}

bool g_held = false;

} // namespace

namespace android {

void set_java_vm(JavaVM* vm, jobject context) {
    std::lock_guard<std::mutex> guard(g_mutex);
    g_vm = vm;
    Env env(vm);
    if (!env) {
        return;
    }
    if (g_context != nullptr) {
        env->DeleteGlobalRef(g_context);
        g_context = nullptr;
    }
    if (context != nullptr) {
        // The application context: it outlives any Activity.
        jclass context_class = env->FindClass("android/content/Context");
        jmethodID get_app = env->GetMethodID(context_class, "getApplicationContext", "()Landroid/content/Context;");
        jobject app = env->CallObjectMethod(context, get_app);
        if (failed(env.get()) || app == nullptr) {
            app = env->NewLocalRef(context);
        }
        g_context = env->NewGlobalRef(app);
        env->DeleteLocalRef(app);
        env->DeleteLocalRef(context_class);
    }
}

bool multicast_lock_held() noexcept {
    std::lock_guard<std::mutex> guard(g_mutex);
    return g_held;
}

} // namespace android

namespace discovery {

MulticastHold::MulticastHold() {
    std::lock_guard<std::mutex> guard(g_mutex);
    if (++g_holds != 1 || g_vm == nullptr) {
        return;
    }
    Env env(g_vm);
    if (!env) {
        return;
    }
    if (g_lock == nullptr) {
        g_lock = create_lock(env.get());
    }
    if (g_lock == nullptr) {
        return;
    }
    g_held = call(env.get(), "acquire");
    log(g_held ? "held" : "refused (is CHANGE_WIFI_MULTICAST_STATE in the manifest?)");
}

MulticastHold::~MulticastHold() {
    std::lock_guard<std::mutex> guard(g_mutex);
    if (--g_holds != 0 || !g_held) {
        return;
    }
    Env env(g_vm);
    if (env) {
        call(env.get(), "release");
        log("let go");
    }
    g_held = false;
}

} // namespace discovery

} // namespace systems::leal::campello_net

#else

namespace systems::leal::campello_net::discovery {

MulticastHold::MulticastHold() = default;
MulticastHold::~MulticastHold() = default;

} // namespace systems::leal::campello_net::discovery

#endif
