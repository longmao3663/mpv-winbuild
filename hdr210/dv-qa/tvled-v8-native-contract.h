// SPDX-License-Identifier: GPL-2.0-or-later
// Native Sony experiment model. No OS calls or display mutators are here.
#pragma once
#include "tvled-p6-timing-transaction.h"
#include "tvled-stop-contract.h"
#include <sstream>

namespace tvled_v8::native {
enum class State { original_hdr, ordinary, tagged, active };
inline bool profile(const HdmiLinkState& s, State state) {
    if (!p6::complete(s)) return false;
    const bool hdr = state == State::original_hdr;
    const bool tagged = state == State::tagged || state == State::active;
    const auto& t = *s.timing.value;
    const auto& w = *s.windows.value;
    const auto& v = *s.vrr.value;
    const auto& a = *s.avi.value;
    const auto& c = *s.color.value;
    const auto& h = *s.hdr.value;
    return link::classify_timing(s) == (tagged ? link::TimingClass::tagged : link::TimingClass::ordinary) &&
        t.name == (tagged ? "CUST:3840x2160x23.976Hz" : "HDMI EXT: 3840x2160x23.98/24hz") &&
        !t.flags && t.logical_rr == 24 && t.aspect == 0x100009 && t.repetition == 1 &&
        w.hdr_supported && w.wcg_supported && !w.wcg_user && w.hdr_user == hdr &&
        w.active_mode == (hdr ? 2u : 0u) && !w.encoding && w.bpc == 8 &&
        *s.output.value == (hdr ? 1u : 0u) &&
        !v.enabled && !v.in_mode && !v.requested && !v.possible && !v.indicator &&
        !a.vic && !a.space && a.colorimetry == ((hdr || state == State::active) ? 3u : 0u) &&
        a.extended_colorimetry == (hdr ? 6u : 0u) && a.rgb_range == 2 && a.ycc_range == 2 &&
        !a.pixel_repeat && a.it_content == 1 && !a.content_type &&
        !c.format && !c.range && c.bpc == 2 && c.colorimetry == (hdr ? 8u : 0u) &&
        !c.policy && !c.depth && !h.format && !h.range && h.bpc == 2 &&
        h.mode == (hdr ? 2u : state == State::active ? 7u : 0u);
}
inline bool matches(const HdmiLinkState& base, const HdmiLinkState& s, State state) {
    return profile(s, state) && link::same_endpoint(base, s) && base.os_timing.known() &&
        *base.os_timing.value == *s.os_timing.value;
}
// Windows source and target IDs are zero-based. Only the NV display handle,
// endpoint identity proof and HDMI path must be present.
inline bool endpoint_id_valid(const LinkIdentity& id) {
    return (id.adapter_hi || id.adapter_lo) && id.nv_id && id.hdmi &&
        !id.gdi.empty() && !id.path.empty();
}
inline bool decimal_token(const std::string& token, uint64_t& out) {
    if (token.empty() || token.size() > 20) return false;
    out = 0;
    for (char c : token) {
        if (c < '0' || c > '9' || out > (UINT64_MAX - uint64_t(c - '0')) / 10)
            return false;
        out = out * 10 + uint64_t(c - '0');
    }
    return true;
}
// Meaningful stop proof cannot be replaced by a boolean calculated from
// a failed wait or a partial/malformed STOP message.
enum class StopProof { none, protocol_quiesced, process_exited };
struct StopReceipt {
    tvled_stop::Handshake handshake;
    uint64_t attempted{}, accepted{}, unknown{};
    bool receive(const std::string& line, const std::string& nonce) {
        if (handshake.received || nonce.empty()) return false;
        const std::string prefix = "STOP_REQUIRED " + nonce + " ";
        if (line.rfind(prefix, 0) != 0) return false;
        std::istringstream fields(line.substr(prefix.size()));
        std::string reason, att, acc, unk, tail;
        if (!(fields >> reason >> att >> acc >> unk) || fields >> tail) return false;
        uint64_t a{}, b{}, c{};
        if (!decimal_token(att,a) || !decimal_token(acc,b) || !decimal_token(unk,c) ||
            b > a || c > 1 || a-b != c) return false;
        const std::string canonical = prefix + reason + " " + std::to_string(a) +
            " " + std::to_string(b) + " " + std::to_string(c);
        if (line != canonical || !handshake.receive(prefix + reason, nonce)) return false;
        attempted=a; accepted=b; unknown=c;
        return true;
    }
    StopProof proof() const {
        return handshake.received && !unknown ? StopProof::protocol_quiesced : StopProof::none;
    }
};
enum class Submission { absent, witnessed, unknown };
inline Submission submission_proof(const StopReceipt& stop,bool play_attempted,bool first_present) {
    if (!play_attempted) {
        if (first_present || (stop.handshake.received && (stop.attempted || stop.accepted || stop.unknown)))
            return Submission::unknown;
        return Submission::absent;
    }
    if (!stop.handshake.received || stop.unknown) return Submission::unknown;
    if (!stop.attempted && !stop.accepted && !first_present) return Submission::absent;
    if (first_present && stop.accepted>0) return Submission::witnessed;
    return Submission::unknown;
}
inline bool precheck_matches(const std::string& line, const std::string& nonce,
        const std::string& identity, uint64_t pid, uint64_t birth) {
    return pid && birth && !nonce.empty() && !identity.empty() &&
        line == "PRECHECK_OK " + nonce + " " + identity + " " +
        std::to_string(pid) + " " + std::to_string(birth);
}
inline bool carrier_ready_matches(const std::string& line, const std::string& nonce,
        const std::string& identity, bool prechecked, bool ordinary) {
    return prechecked && ordinary && !nonce.empty() && !identity.empty() &&
        line == "CARRIER_READY " + nonce + " " + identity;
}
enum class Action { hdr_down, trial, enter, off, revert, hdr_up };
struct JournalRecord {
    Action action{};
    uint64_t issued_ms{}, received_ms{};
    std::optional<int> status;
    bool receipt_valid{}, settled{};
};
enum class Diagnostic { unavailable, original, ordinary, tagged, active, unknown };
inline const char* name(Action a) {
    switch (a) {
    case Action::hdr_down: return "windows-hdr-off";
    case Action::trial: return "try-custom";
    case Action::enter: return "dv-enter";
    case Action::off: return "dv-off";
    case Action::revert: return "revert-trial";
    case Action::hdr_up: return "windows-hdr-restore";
    }
    return "invalid";
}

// Device supplies now, intent, apply, receipt, read and wait. The live adapter
// is the only implementation that calls public setters; tests use memory only.
template<class Device> class Owner {
    Device& io;
    HdmiLinkState base, ordinary, tagged, active;
    bool hdr_call{}, trial_call{}, dv_call{}, touched{}, closed{}, uncertain_{};
    uint64_t deadline, cleanup_deadline;
    bool cleaning{};
    std::array<JournalRecord,6> journal{};
    unsigned journal_size{};
    Diagnostic diagnostic_=Diagnostic::unavailable;

    void diagnose() {
        // This is deliberately read-only and NOT independent physical proof.
        const auto before=io.now();
        const auto s=io.read();
        const auto now=io.now();
        diagnostic_=Diagnostic::unknown;
        if (!p6::complete(s) || s.begin_ms < before || s.end_ms > now ||
            now - s.end_ms > 250 || !link::same_endpoint(base,s)) return;
        if (p6::exact_snapshot(base,s)) diagnostic_=Diagnostic::original;
        else if (matches(base,s,State::ordinary)) diagnostic_=Diagnostic::ordinary;
        else if (matches(base,s,State::tagged)) diagnostic_=Diagnostic::tagged;
        else if (matches(base,s,State::active)) diagnostic_=Diagnostic::active;
    }

    bool read_exact(const HdmiLinkState& expected, uint64_t until) {
        const auto before = io.now();
        const auto s = io.read();
        const auto now = io.now();
        return now < until && s.begin_ms >= before && s.end_ms <= now && now - s.end_ms <= 250 &&
            p6::exact_snapshot(expected, s);
    }
    bool write(Action a, uint64_t until) {
        if (uncertain_ || closed || io.now() >= until) {
            uncertain_ = true;
            return false;
        }
        if (!io.ready(a) || io.now() >= until) return false;
        if (journal_size >= journal.size()) { uncertain_=true; return false; }
        for (unsigned i=0; i<journal_size; ++i)
            if (journal[i].action==a) { uncertain_=true; return false; }
        if (!io.intent(a)) {
            uncertain_ = true;
            return false;
        }
        // Readiness and persistent intent can block. Never dispatch after
        // expiry, and an expired recorded intent remains unresolved.
        const auto issue_ms=io.now();
        if (issue_ms >= until) { uncertain_=true; return false; }
        auto& record=journal[journal_size++];
        record.action=a; record.issued_ms=issue_ms;
        touched = true;
        const auto status = io.apply(a);
        record.status=status; record.received_ms=io.now();
        record.receipt_valid=io.receipt(a,status);
        if (!record.receipt_valid || status != 0 || io.now() >= until) {
            uncertain_ = true;
            return false;
        }
        if (a == Action::hdr_down || a == Action::hdr_up) hdr_call = true;
        if (a == Action::trial) trial_call = true;
        if (a == Action::enter || a == Action::off) dv_call = true;
        return true;
    }
    // After an acknowledged write, transitional snapshots are allowed until
    // the first target read. Two fresh exact reads are required to seal a state.
    bool pair(State state, HdmiLinkState& out, uint64_t until) {
        const auto start = io.now();
        HdmiLinkState first{};
        while (io.now() < until) {
            const auto s = io.read();
            const auto now = io.now();
            if (!p6::complete(s) || !link::same_endpoint(base, s) || s.begin_ms < start ||
                s.end_ms > now || now >= until || now - s.end_ms > 250) return false;
            if (!matches(base, s, state)) {
                if (first.end_ms) return false;
                io.wait(30);
                continue;
            }
            if (first.end_ms) {
                if (s.begin_ms < first.end_ms || s.end_ms - first.end_ms < 100 ||
                    !p6::exact_snapshot(first, s) || now - first.end_ms > 250) return false;
                out = s;
                return true;
            }
            first = s;
            io.wait(105);
        }
        return false;
    }
    bool settle(State state, HdmiLinkState& out, uint64_t until) {
        const bool ok=pair(state,out,until);
        if (ok && journal_size) journal[journal_size-1].settled=true;
        return ok;
    }
    bool bounds(uint64_t& until, uint64_t budget) {
        const auto limit = cleaning ? cleanup_deadline : deadline;
        until = std::min(limit, io.now() + budget);
        if (io.now() >= until) {
            uncertain_ = true;
            return false;
        }
        return true;
    }
public:
    Owner(Device& d, const HdmiLinkState& original, uint64_t until, uint64_t recover_until = 0)
        : io(d), base(original), deadline(until), cleanup_deadline(std::max(until, recover_until)) {}
    Owner(const Owner&) = delete;
    Owner& operator=(const Owner&) = delete;
    bool prepare() {
        if (touched || closed || uncertain_ || !profile(base, State::original_hdr)) return false;
        const auto start = io.now();
        if (!read_exact(base, deadline)) return false;
        uint64_t until{};
        if (!bounds(until, 2500) || !write(Action::hdr_down, until) ||
            !settle(State::ordinary, ordinary, until)) return false;
        return ordinary.begin_ms >= start && matches(base, ordinary, State::ordinary);
    }
    bool trial() {
        if (uncertain_ || closed || !hdr_call || dv_call || !read_exact(ordinary, deadline)) return false;
        uint64_t until{};
        if (!bounds(until, 2500) || !write(Action::trial, until) ||
            !settle(State::tagged, tagged, until)) return false;
        return matches(base, tagged, State::tagged);
    }
    bool enter() {
        if (uncertain_ || closed || !trial_call || dv_call || !read_exact(tagged, deadline)) return false;
        uint64_t until{};
        if (!bounds(until, 2500) || !write(Action::enter, until) ||
            !settle(State::active, active, until)) return false;
        return matches(base, active, State::active);
    }
    bool live() {
        return !closed && !uncertain_ && dv_call && read_exact(active, deadline);
    }
    // Failed returns and unrecognized readbacks never enter this cleanup path.
    bool rollback(StopProof stop) {
        if (closed) return false;
        if (uncertain_ || stop==StopProof::none) { diagnose(); return false; }
        cleaning = true;
        if (!touched) {
            closed=read_exact(base,cleanup_deadline);
            if (!closed) diagnose();
            return closed;
        }
        HdmiLinkState observed{}, verified{};
        uint64_t until{};

        if (dv_call) {
            if (!bounds(until, 1000) || !pair(State::active, observed, until) ||
                !p6::exact_snapshot(observed, active)) {
                if (!bounds(until, 1000) || !pair(State::tagged, observed, until)) {
                    uncertain_ = true;
                    return false;
                }
            }
            if (profile(observed, State::active)) {
                if (!bounds(until, 1000) || !write(Action::off, until)) return false;
                dv_call = false;
                if (!settle(State::tagged, verified, until)) {
                    uncertain_ = true;
                    return false;
                }
            }
            dv_call = false;
        }
        if (trial_call) {
            if (!bounds(until, 1000) || !pair(State::tagged, observed, until) ||
                !p6::exact_snapshot(observed, tagged)) {
                // Only a successful call by this process authorizes this revert.
                if (!bounds(until, 1000) || !pair(State::ordinary, observed, until) ||
                    !matches(base, observed, State::ordinary)) {
                    uncertain_ = true;
                    return false;
                }
            }
            if (!bounds(until, 1000) || !write(Action::revert, until)) return false;
            trial_call = false;
            if (!settle(State::ordinary, verified, until)) {
                uncertain_ = true;
                return false;
            }
        }
        if (hdr_call) {
            if (!bounds(until, 1000) || !pair(State::ordinary, observed, until) ||
                !matches(base, observed, State::ordinary)) {
                uncertain_ = true;
                return false;
            }
            if (!bounds(until, 1500) || !write(Action::hdr_up, until)) return false;
            hdr_call = false;
            if (!settle(State::original_hdr, verified, until)) {
                uncertain_ = true;
                return false;
            }
        }
        if (!p6::exact_snapshot(base, verified) && !read_exact(base, cleanup_deadline)) {
            uncertain_ = true;
            return false;
        }
        closed = true;
        return true;
    }
    bool owns_trial() const { return trial_call; }
    bool dv_active_owned() const { return dv_call; }
    bool ambiguous() const { return uncertain_; }
    bool has_touched() const { return touched; }
    unsigned journal_count() const { return journal_size; }
    const JournalRecord* record(unsigned index) const {
        return index < journal_size ? &journal[index] : nullptr;
    }
    Diagnostic diagnostic() const { return diagnostic_; }
    Diagnostic diagnose_only() { diagnose(); return diagnostic_; }
};
} // namespace tvled_v8::native
