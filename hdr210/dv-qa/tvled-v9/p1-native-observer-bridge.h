// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-supervisor-lease.h"
namespace p1kodi_get {
using Digest=tvled_p1::supervision::Digest;
struct Reading{Digest target{},state{};uint64_t begin{},end{};};
// All these are original GET-only functions from the fixed Kodi build. No
// HWND, candidate, custom timing or profile setter, even in the owner process.
bool start(Reading& r)noexcept;
bool fresh_ordinary(Reading& r)noexcept;
bool fresh_ready_sdr(Reading& r)noexcept;
enum class Observed:uint8_t {unknown, origin, ready_sdr, tagged_carrier};
enum class PrepTransient:uint8_t{unknown,hdr_rgb8,sdr_wcg,tagged_sdr};
enum class SampleQuality:uint8_t{unavailable,invalid,stable};
struct Observation {
    Observed phase=Observed::unknown;Reading reading{};
    PrepTransient transient=PrepTransient::unknown;
    SampleQuality quality=SampleQuality::unavailable;
    const char* reason="no-sample";
};
// One in-role double sample, one classification; do not call the three separate
// phase checks sequentially to manufacture a mixed-time receipt. When an
// SDR baseline already matches, distinguish preparation by the current nonce.
// The marker alone cannot satisfy a display sample.
Observation classify_hdr_origin(const tvled_p1::supervision::Nonce* session=nullptr) noexcept;
void describe_display() noexcept;
bool fresh_carrier(Reading& r)noexcept;
}
