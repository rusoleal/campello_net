#pragma once

namespace systems::leal::campello_net::discovery {

/// Holds Android's Wi-Fi multicast lock while it lives (android/java_vm.hpp);
/// several at once share one lock. Does nothing elsewhere, and on Android
/// before set_java_vm().
class MulticastHold {
public:
    MulticastHold();
    ~MulticastHold();
    MulticastHold(const MulticastHold&) = delete;
    MulticastHold& operator=(const MulticastHold&) = delete;
};

} // namespace systems::leal::campello_net::discovery
