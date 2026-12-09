# Service discovery (DNS-SD over mDNS): proposal

**Status: agreed. Built: the API and the Apple backend (0.4.0); our own mDNS engine for Windows, Android and Linux (0.5.0); Android's multicast lock (0.7.0).** Asked for by campello_fui's network viewers (its `docs/VIEWERS.md`, D-050): viewers advertise themselves and wait; the app browses for them, and for Chromecasts, and connects.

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
| Windows, Android, Linux | **Our own mDNS engine**, in campello_net, on 224.0.0.251 / ff02::fb port 5353 (`mdns_engine.hpp`, `mdns_socket.hpp`, `mdns_service.hpp`) | See below. Built on Apple platforms too (not used there), so it's tested against mDNSResponder. |
| Emscripten | Not built | Browsers can't. |

### Why our own engine on Windows, Android and Linux

- **Windows**' system route is `windns.h` (`DnsServiceRegister`, `DnsServiceBrowse`; Windows 10 1809+). Dropped after the first design (agreed 2026-12-09): it doesn't rename on a name conflict, needs the host name and addresses passed in, can only change a TXT record by registering again, and calls back on its own threads with cancellations whose lifetimes are easy to get wrong. Our engine shares port 5353 with Windows' own mDNS responder (`SO_REUSEADDR`), as browsers do.

- **Android**'s system route is `NsdManager`, a Java API: callbacks on its own threads, one resolve at a time before Android 14, TXT records missing from browse results on older versions. Our engine behaves the same on every version, and is tested on the CI's Linux runner. It needs a Wi-Fi multicast lock (`WifiManager.MulticastLock`, Java) or many phones drop incoming multicast: campello_net takes the `JavaVM` once (`campello_net::android::set_java_vm(vm, context)`, as campello_widgets' `setAndroidJavaVM()`) and holds the lock while an advertiser or browser runs (0.7.0). The `context` was added while building it: the lock comes from `WifiManager`, which needs a `Context`, and a VM alone only reaches one through the hidden `ActivityThread.currentApplication()`, kept as the fallback. Without the VM it still works on Ethernet (Android TV boxes) and on phones that don't filter. The app needs the `CHANGE_WIFI_MULTICAST_STATE` permission.
- **Linux**'s system route is Avahi over D-Bus: an LGPL library and a daemon that isn't always there (containers, minimal images). Our engine shares port 5353 with Avahi when it runs (`SO_REUSEPORT`), as other mDNS libraries do.

### What the engine does

Only what DNS-SD on a LAN needs (RFC 6762 / 6763), no wide-area DNS:

- **Messages**: DNS packets with name compression; PTR, SRV, TXT, A, AAAA and NSEC records; the cache-flush and unicast-response bits.
- **Advertising**: probe the instance and host names three times, 250 ms apart, renaming on conflict ("Name (2)", "host-2") and breaking ties between simultaneous probes; announce twice, a second apart; answer queries with the receiving interface's addresses, the SRV, TXT and addresses as additional records, NSEC for a missing address family, known answers left out, no record multicast twice in a second on an interface, and one-shot (legacy unicast) resolvers answered by unicast; goodbye (TTL 0) on stop; re-announce when the TXT changes or the interfaces do.
- **Browsing**: query at 1 s, 2 s, 4 s... up to an hour, with known answers; ask for a service's SRV, TXT and addresses when they're missing; a cache with TTLs and cache-flush, refreshed at 80% and 90% of a record's life; services reported once SRV, TXT and an address are in; lost on goodbye (in a second) or expiry (two minutes after an unplugged device's SRV and addresses).
- **Interfaces**: every interface that is up, running and multicast-capable, not loopback or point-to-point, IPv4 and IPv6; one socket per family, the receiving interface from `IP_PKTINFO` / `IPV6_PKTINFO` (`WSARecvMsg` on Windows); rescanned every 5 seconds.

Tests: the message encoder and decoder (round trips, a packet written by hand, malformed packets; checked by hand against replies from real Chromecasts); the engine against a fake clock and network (`tests/test_mdns_engine.cpp`: found, late browser, instance and host conflicts, simultaneous probes, TXT update, goodbye, expiry, traffic over ten minutes, unicast replies, known answers, IPv6); and on each CI OS an advertiser and a browser in one process over real sockets, plus, on macOS, the engine and mDNSResponder finding each other both ways (`tests/test_mdns_service.cpp`).

## IPv6

`transport::Address` has no interface scope, so a link-local address (`fe80::…`) can't be connected to. Until it has one, `ServiceInfo::addresses` leaves link-local IPv6 out; IPv4 and routable IPv6 are enough on the LANs campello_fui meets. Adding a scope id to `Address` is a separate change.

## Version

campello_net 0.4.0 (new API, nothing removed); 0.5.0 for the engine.

## Order

1. The API and the Apple backend, with the in-process test on macOS and iOS builds. Done (0.4.0).
2. ~~Windows through `windns`~~: replaced by 3.
3. The mDNS engine, on Windows, Android and Linux. Done (0.5.0).
4. Android's multicast lock, with campello_fui's Android viewer. Done (0.7.0).
