// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Policy for the V9 fixed-link MOVIE candidate, not a general TV-led detector.
// A DRS app/base profile is not a physical-display VRR sample.
namespace v9fixed {
struct Link {
    bool readOk{}, possible{}, enabled{}, requested{}, inMode{};
    constexpr bool fixed() const {
        return readOk && !possible && !enabled && !requested && !inMode;
    }
};
enum class Base { missing, enabled, disabled, unknown };
struct Probe {
    bool cleanSession{}, appAbsent{}, nameAbsent{}, ownerAbsent{};
    Base base{Base::unknown};
    constexpr bool admissible() const {
        // This candidate is intentionally no broader than the approved stream15
        // baseline. The old physical trial refused an existing/global-off profile.
        return cleanSession && appAbsent && nameAbsent && ownerAbsent &&
               (base == Base::missing || base == Base::enabled);
    }
};
constexpr bool permit(bool oldDisplayGates, Link link, Probe probe, bool tempLease) {
    return oldDisplayGates && !tempLease && link.fixed() && probe.admissible();
}
}
