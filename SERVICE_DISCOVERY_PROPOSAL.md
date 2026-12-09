# Service discovery (DNS-SD over mDNS): proposal

**Status: agreed; step 1 (the API and the Apple backend) built in 0.4.0.** Asked for by campello_fui's network viewers (its `docs/VIEWERS.md`, D-050): viewers advertise themselves and wait; the app browses for them, and for Chromecasts, and connects.

## Why not `LanDiscovery`

`LanDiscovery` broadcasts our own beacon. It's fine between our own programs, but:

- **Nobody else speaks it.** Chromecasts (and printers, AirPlay receivers, NDI senders) advertise with DNS-SD over multicast DNS (RFC 6762, RFC 6763). Finding them means speaking DNS-SD.
- **iOS won't let it run.** Sending or receiving raw broadcast or multicast on iOS needs the `com.apple.developer.networking.multicast` entitlement, which Apple grants by request. Bonjour through the system needs none, only `NSLocalNetworkUsageDescription` and `NSBonjourServices` in Info.plist.
- **One name per service**, conflicts, TXT records, services going away cleanly: DNS-SD has all of these.

`LanDiscovery` stays as it is.

## API

Poll-based, like the rest of campello_net: nothing calls back on another thread. Callbacks fire inside `poll()`, on the caller's thread.

```cpp
namespace systems::leal::campello_net::discovery {

/// A DNS-SD service type: "_campello-fui._tcp", "_googlecast._tcp".
/// Domain is always "local." (no wide-area DNS-SD).

struct ServiceInfo {
    std::string name;    ///< Instance name, UTF-8: "Stage left TV".
    std::string type;    ///< "_campello-fui._tcp"
    std::string host;    ///< "stage-left-tv.local."
    std::uint16_t port = 0;
    /// Its addresses with `port`, IPv4 first. IPv6 link-local ones only
    /// where Address can carry the interface (see "IPv6").
    std::vector<transport::Address> addresses;
    /// TXT record. Keys are case-insensitive (stored lower-case); a key
    /// with no '=' has an empty value.
    std::map<std::string, std::string> txt;
};

struct Advertisement {
    std::string name;    ///< Wanted instance name; renamed on conflict.
    std::string type;
    std::uint16_t port = 0;
    std::map<std::string, std::string> txt;
};

/// Publishes one service on every interface.
class ServiceAdvertiser {
public:
    ServiceAdvertiser();
    ~ServiceAdvertiser();  ///< Withdraws it (goodbye packets).

    /// False, and why in `error`, if the platform service is missing or
    /// the advertisement is invalid (type syntax, a TXT entry over 255 bytes).
    bool start(const Advertisement& ad, std::string& error);
    void stop();

    /// Replaces the TXT record (the viewer's "taken" changes).
    void set_txt(std::map<std::string, std::string> txt);

    /// The name in use: `ad.name`, or "Stage left TV (2)" after a conflict.
    /// Empty until registration finishes (on_registered).
    [[nodiscard]] const std::string& name() const noexcept;
    void on_registered(std::function<void(const std::string& name)>);
    void on_error(std::function<void(const std::string& error)>);

    void poll();
};

/// Watches for services of one type.
class ServiceBrowser {
public:
    ServiceBrowser();
    ~ServiceBrowser();

    bool start(const std::string& type, std::string& error);
    void stop();

    /// A service appears only once resolved (host, port, TXT, at least one
    /// address): callers never resolve by hand.
    void on_found(std::function<void(const ServiceInfo&)>);
    void on_updated(std::function<void(const ServiceInfo&)>);  ///< TXT, port or addresses changed.
    void on_lost(std::function<void(const ServiceInfo&)>);     ///< Goodbye, or its records expired.

    [[nodiscard]] const std::vector<ServiceInfo>& services() const noexcept;

    void poll();
};

}
```

Both are `poll()`ed every frame or every 100 ms, like `LanDiscovery`. An app may browse several types with several browsers.

## Backends

| Platform | Backend | Notes |
|---|---|---|
| macOS, iOS | **The system's `dns_sd`** (`DNSServiceRegister`, `DNSServiceBrowse`, `DNSServiceResolve`, `DNSServiceGetAddrInfo`; libSystem) | `poll()` checks each ref's socket (`DNSServiceRefSockFD`) without blocking and calls `DNSServiceProcessResult`. The only option on iOS; on the Mac, mDNSResponder owns port 5353 anyway. Apps need `NSLocalNetworkUsageDescription`, and on iOS `NSBonjourServices` listing every type they advertise or browse (macOS 15 asks for local network access too). |
| Windows 10 1809+ | **The system's `windns.h`** (`DnsServiceRegister`, `DnsServiceBrowse`, `DnsServiceResolve`; dnsapi) | Its callbacks run on system threads: they queue results under a mutex, and `poll()` delivers them. |
| Android, Linux | **Our own mDNS engine**, in campello_net, over `UdpSocket` on 224.0.0.251 / ff02::fb port 5353 | See below. |
| Emscripten | Not built | Browsers can't. |

### Why our own engine on Android and Linux

- **Android**'s system route is `NsdManager`, a Java API: callbacks on its own threads, one resolve at a time before Android 14, TXT records missing from browse results on older versions. Our engine behaves the same on every version, and is tested on the CI's Linux runner. It needs a Wi-Fi multicast lock (`WifiManager.MulticastLock`, Java) or many phones drop incoming multicast: campello_net takes the `JavaVM` once (`campello_net::android::set_java_vm()`, as campello_widgets' `setAndroidJavaVM()`) and holds the lock while an advertiser or browser runs. Without the VM it still works on Ethernet (Android TV boxes) and on phones that don't filter. The app needs the `CHANGE_WIFI_MULTICAST_STATE` permission.
- **Linux**'s system route is Avahi over D-Bus: an LGPL library and a daemon that isn't always there (containers, minimal images). Our engine shares port 5353 with Avahi when it runs (`SO_REUSEPORT`), as other mDNS libraries do.

### What the engine does

Only what DNS-SD on a LAN needs (RFC 6762 / 6763), no wide-area DNS:

- **Messages**: DNS packets with name compression; PTR, SRV, TXT, A and AAAA records; the cache-flush and unicast-response bits.
- **Advertising**: probe the name three times, 250 ms apart, and rename on conflict ("Name (2)"); announce twice, a second apart; answer queries (multicast, or unicast when asked), with the SRV, TXT and addresses as additional records; goodbye (TTL 0) on stop; re-announce when the TXT changes or an interface's address does.
- **Browsing**: query at 1 s, 2 s, 4 s... up to an hour; known-answer suppression; a cache with TTLs, refreshed at 80% of a record's life; services reported once SRV, TXT and an address are in; lost on goodbye or expiry.
- **Interfaces**: every up, multicast-capable interface, IPv4 and IPv6; rescanned every few seconds.

Tests: the message encoder and decoder against packets captured from real devices (a Chromecast, macOS' mDNSResponder); the engine's state machines against a fake clock and a loopback network (two engines in one process: probe, conflict, rename, announce, query, expiry); and, on each CI OS, an advertiser and a browser in one process through the real backend.

## IPv6

`transport::Address` has no interface scope, so a link-local address (`fe80::…`) can't be connected to. Until it has one, `ServiceInfo::addresses` leaves link-local IPv6 out; IPv4 and routable IPv6 are enough on the LANs campello_fui meets. Adding a scope id to `Address` is a separate change.

## Version

campello_net 0.4.0 (new API, nothing removed).

## Order

1. The API and the Apple backend, with the in-process test on macOS and iOS builds.
2. Windows.
3. The mDNS engine, on Linux, then Android with the multicast lock.

campello_fui's first viewers are the Mac and Android, so it can start on 1 and use 3 when it lands.
