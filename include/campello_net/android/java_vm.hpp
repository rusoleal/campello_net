#pragma once

#include <jni.h>

namespace systems::leal::campello_net::android {

/// Gives campello_net the Java VM, for what only Java can do on Android.
///
/// Today: the Wi-Fi multicast lock. Many phones drop incoming multicast on
/// Wi-Fi unless an app holds a `WifiManager.MulticastLock`, and mDNS
/// (service_discovery.hpp) is multicast. With the VM, campello_net holds
/// one while a ServiceAdvertiser or ServiceBrowser runs, and lets it go
/// when the last stops. Without it, discovery still works on Ethernet and
/// on phones that don't filter.
///
/// `context` is any Context of the app (the Activity: `ANativeActivity::clazz`);
/// campello_net keeps its application context. Without one, it uses the
/// app's Application object.
///
/// Call once, before discovery starts: in `JNI_OnLoad`, or in
/// `ANativeActivity_onCreate`. The app needs, in its manifest:
///
/// @code
/// <uses-permission android:name="android.permission.CHANGE_WIFI_MULTICAST_STATE" />
/// @endcode
///
/// Without that permission the lock is refused and discovery goes on
/// without it.
void set_java_vm(JavaVM* vm, jobject context = nullptr);

/// True while campello_net holds the multicast lock (for tests and logs).
[[nodiscard]] bool multicast_lock_held() noexcept;

} // namespace systems::leal::campello_net::android
