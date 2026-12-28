// SPDX-License-Identifier: GPL-2.0-or-later
// CPU-only fault injection through the public P4 and P6 mock contracts.
// Define P61_BASELINE only with 147d0d45 headers, which predate the joined session.
#include "tvled-p6-timing-mock.h"
#ifndef P61_BASELINE
#include "tvled-p61-session.h"
#endif
#include <cstdio>
#include <cstdlib>

namespace {
using namespace tvled_v8;
namespace r = tvled_v8::recovery;
namespace m = tvled_v8::mock;
namespace t = tvled_v8::p6;

struct Results {
    const char *group;
    unsigned total = 0, failed = 0;
    void check(bool ok, const char *test, unsigned variant) {
        ++total;
        if (!ok) {
            ++failed;
            std::printf("FAIL %s %s variant=%u\n", group, test, variant);
        }
    }
    void report() const {
        std::printf("%s passed=%u total=%u failed=%u\n", group, total - failed, total, failed);
    }
};

void setup(bool ok) {
    if (!ok) {
        std::fputs("Invalid positive control or failed fixture setup\n", stderr);
        std::exit(2);
    }
}

struct Exit {
    r::Rehearsal session;
    r::Tx tx{751, 91, 92, 103, 15000};
    r::Proof proof{};
    HdmiLinkState original = m::hdr(100);

    Exit() {
        proof.nonce = tx.nonce;
        proof.actor_id = tx.owner;
        proof.owned_lease = tx.timing_lease;
        proof.authenticated = proof.owner_alive = proof.sentinel_alive = true;
        proof.renderer_stopped = proof.independent = proof.set7_intent = true;
    }

    r::Decision step(const HdmiLinkState &s) {
        proof.now = s.end_ms;
        return session.step(s, proof);
    }

    // Each injected sample immediately precedes a specific owner intent,
    // a restored desktop verification, or the first delayed checkpoint.
    HdmiLinkState before(unsigned point) {
        if (point == 0) return original;
        setup(session.begin(original, tx, 100).intent == r::Intent::quiesce_renderer);
        auto active = m::dv(200, 7, true);
        if (point == 1) return active;
        setup(step(active).intent == r::Intent::end_dv_once);
        auto tagged = m::dv(300, 0, true);
        if (point == 2) return tagged;
        setup(step(tagged).intent == r::Intent::revoke_owned_timing);
        setup(step(m::neutral(400)).phase == r::Phase::neutral);
        auto stable = m::neutral(520);
        if (point == 3) return stable;
        setup(step(stable).intent == r::Intent::release_carrier);
        proof.carrier_released = true;
        auto released = m::neutral(650);
        if (point == 4) return released;
        setup(step(released).intent == r::Intent::restore_color);
        auto color = m::neutral(780);
        color.color = original.color;
        color.windows.value->encoding = 2;
        color.windows.value->bpc = 12;
        if (point == 5) return color;
        setup(step(color).intent == r::Intent::restore_original_advanced);
        auto restored = m::hdr(900);
        if (point == 6) return restored;
        setup(step(restored).phase == r::Phase::verify);
        setup(step(m::hdr(1020)).phase == r::Phase::observe);
        return m::hdr(6020);
    }

    void transfer() {
        proof.actor = r::Actor::sentinel;
        proof.actor_id = tx.sentinel;
        proof.owner_alive = false;
        proof.transferred = true;
    }
};

bool denied(r::Decision d) {
    return d.phase == r::Phase::manual && d.intent == r::Intent::none;
}

void missing_reads(Results &out) {
    for (unsigned point = 0; point < 8; ++point) {
        for (unsigned fault = 0; fault < 6; ++fault) {
            Exit e;
            auto s = e.before(point);
            switch (fault) {
                case 0: s.avi.value.reset(); break;
                case 1: s.avi.status.reset(); break;
                case 2: s.avi.status = -1; break; // retain stale payload
                case 3: s.vrr.value.reset(); break;
                case 4: s.vrr.status.reset(); break;
                case 5: s.vrr.status = -1; break;
            }
            auto d = point == 0 ? e.session.begin(s, e.tx, 100) : e.step(s);
            constexpr const char *faults[] = {"missing AVI", "unattempted AVI", "failed AVI",
                                              "missing VRR", "unattempted VRR", "failed VRR"};
            out.check(denied(d) && e.session.checkpoints() == 0, faults[fault], point);
        }
    }
    for (unsigned fault = 0; fault < 4; ++fault) {
        Exit e;
        auto s = e.before(7);
        switch (fault) {
            case 0: ++s.avi.value->content_type; break;
            case 1: ++s.avi.value->extended_colorimetry; break;
            case 2: s.vrr.value->indicator = true; break;
            case 3: s.vrr.value->requested = true; break;
        }
        out.check(denied(e.step(s)) && e.session.checkpoints() == 0, "monitor drift", fault);
    }
}

void sentinel(Results &out) {
    for (unsigned point = 1; point <= 6; ++point) {
        Exit e;
        auto s = e.before(point);
        e.transfer();
        auto d = e.step(s);
        out.check(denied(d), "handoff before observe", point);
        e.proof.actor = r::Actor::owner;
        e.proof.actor_id = e.tx.owner;
        e.proof.owner_alive = true;
        e.proof.transferred = false;
        s.end_ms += 10;
        s.begin_ms = s.end_ms;
        out.check(denied(e.step(s)), "no owner rearm", point);
    }
    Exit e;
    auto s = e.before(7);
    e.transfer();
    for (auto delay : {5000u, 30000u, 120000u, 300000u, 600000u}) {
        s.begin_ms = s.end_ms = 1020 + delay;
        e.proof.physical = r::Picture::visible;
        auto d = e.step(s);
        out.check(d.intent == r::Intent::none && d.phase ==
                  (delay == 600000 ? r::Phase::software_observed : r::Phase::observe),
                  "passive simulated monitor", delay);
    }
}

void tail(Results &out) {
    for (unsigned variant = 0; variant < 4; ++variant) {
        Exit e;
        auto s = e.before(2);
        s.color.value->colorimetry = 8;
        s.avi.value->extended_colorimetry = 6;
        auto d = e.step(s);
        out.check(d.intent == r::Intent::none && d.phase == r::Phase::timing, "CC8 wait", variant);
        s.begin_ms = s.end_ms = 750;
        out.check(e.step(s).intent == r::Intent::none, "CC8 repeated", variant);
        if (variant == 0) {
            out.check(e.step(m::dv(900, 0, true)).intent == r::Intent::revoke_owned_timing,
                      "CC0 recovery", variant);
        } else if (variant == 1) {
            s.begin_ms = s.end_ms = 1300;
            out.check(denied(e.step(s)), "CC8 expiry", variant);
        } else if (variant == 2) {
            out.check(denied(e.step(m::neutral(900))), "foreign untag", variant);
        } else {
            out.check(denied(e.step(m::dv(900, 7, true))), "mode7 rebound", variant);
        }
    }
}

void revoke(Results &out) {
    for (unsigned variant = 0; variant < 7; ++variant) {
        t::mock::Fixture f;
        t::P6TimingTransaction session(f.lock);
        setup(f.open(session).phase == t::Phase::ready);
        setup(session.request_trial(f.request(501), 550).intent == t::Intent::mock_apply_trial);
        auto ack = f.ack(t::Intent::mock_apply_trial, 501, 560, 580);
        setup(session.acknowledge(ack, 590).phase == t::Phase::trial_reads);
        setup(session.observe_trial(f.pair(f.trial, 620, 740), 750).ownership ==
              t::Ownership::verified_owned);
        auto reads = f.pair(f.trial, 900, 1020);
        if (variant & 1) reads.first.value.color.value->colorimetry = 8;
        if (variant & 2) reads.second.value.color.value->colorimetry = 8;
        if (variant & 4) reads.first.value.avi.value->extended_colorimetry = 6;
        auto d = session.request_revoke(f.request(502), reads, 1030);
        if (variant == 0) {
            out.check(d.intent == t::Intent::mock_revoke_trial &&
                      d.ownership == t::Ownership::revoke_pending, "two neutral samples", variant);
            continue;
        }
        out.check(d.intent == t::Intent::none && d.phase == t::Phase::manual &&
                  d.ownership == t::Ownership::uncertain, "CC8 or AVI tail", variant);
        auto retry = session.request_revoke(f.request(503), f.pair(f.trial, 1100, 1220), 1230);
        out.check(retry.intent == t::Intent::none && retry.phase == t::Phase::manual &&
                  retry.ownership == t::Ownership::uncertain, "no retry", variant);
    }
}

#ifndef P61_BASELINE
namespace b = tvled_v8::bridge;

struct Joined {
    t::mock::Fixture f;
    b::P61Session session{f.lock};
    HdmiLinkState active = f.trial;
    HdmiLinkState tail8 = f.trial;

    link::FirstFrameEvidence p{};

    Joined() {
        auto orig = f.pair(f.orig, 120, 230);
        auto prepared = f.pair(f.prepared, 410, 530);
        setup(session.open(f.key, orig, prepared, t::Recipe{1, f.trial}, 540).timing.phase == t::Phase::ready);
        setup(session.request_trial(f.request(1), 550).timing.intent == t::Intent::mock_apply_trial);
        auto ack = f.ack(t::Intent::mock_apply_trial, 1, 560, 580);
        setup(session.acknowledge(ack, 590).timing.phase == t::Phase::trial_reads);
        setup(session.observe_trial(f.pair(f.trial, 620, 740), 750).timing.phase == t::Phase::owned);

        active.hdr.value->mode = 7;
        active.color.value->colorimetry = 8;
        active.avi.value->extended_colorimetry = 6;
        tail8 = active;
        tail8.hdr.value->mode = 0;
        p.grant = {f.key.transaction, f.key.generation, f.key.owner.pid, f.key.renderer.pid, 760, 8};
        p.first = p.second = p.grant;
        p.first.observed_ms = 820;
        p.second.observed_ms = 940;
        p.now_ms = 950;
        p.lease_expires_ms = f.key.deadline_ms;
        p.reference_target_qualified = p.guardian_alive = p.owner_alive = true;
        p.ready_authenticated = p.same_adapter_fse = p.exact_coverage = p.clean_carrier = true;
        p.locked_stop_clear = p.bl_present = p.el_present = p.el_pair_confirmed = true;
        p.same_frame_rpu = p.gpu_ready = p.pts_known = true;
    }

    void stop() {
        setup(session.admit(f.request(2), f.pair(active, 820, 940, false), p, 950).admitted);
        setup(session.request_stop(f.request(3), 960).recovery_state.intent == r::Intent::quiesce_renderer);
        setup(session.off(f.request(4), f.sample(active, 1000), 1010).recovery_state.intent ==
              r::Intent::end_dv_once);
    }
};

bool blocked(const b::SessionDecision &d) {
    return d.timing.phase == t::Phase::manual && d.timing.ownership == t::Ownership::uncertain &&
           d.timing.intent == t::Intent::none && d.recovery_state.intent == r::Intent::none;
}

void rejected_frame(Results &out) {
    for (unsigned fault = 0; fault < 5; ++fault) {
        Joined j;
        auto &f = j.f;
        auto &s = j.session;
        auto evidence = j.p;
        auto frames = f.pair(j.active, 820, 940, false);
        switch (fault) {
            case 0: ++evidence.rpu_pts; break;
            case 1: evidence.ready_authenticated = false; break;
            case 2: frames.first.value.avi.status = -1; break;
            case 3: frames.second.value.vrr.value.reset(); break;
            case 4: frames.second.reader = f.key.sentinel; break;
        }
        const auto first = s.admit(f.request(2), frames, evidence, 950);
        auto locked = [&](const b::SessionDecision &d, const char *where) {
            out.check(blocked(d) && !d.admitted && d.timing.reason != t::Reason::none &&
                      d.timing.reason == first.timing.reason && d.timing.op_id == 0 &&
                      d.recovery_state.phase == r::Phase::manual, where, fault);
        };
        locked(first, "first frame denied");
        // New independent observations and corrected evidence must not rearm this lease.
        auto valid = j.p;
        valid.grant.observed_ms = 960;
        valid.first.observed_ms = 1000;
        valid.second.observed_ms = 1120;
        valid.now_ms = 1130;
        locked(s.admit(f.request(2), f.pair(j.active, 1000, 1120, false), valid, 1130), "valid replay");
        locked(s.request_stop(f.request(3), 1140), "STOP");
        locked(s.off(f.request(4), f.sample(j.active, 1180), 1190), "OFF");
        locked(s.request_revoke(f.request(5), f.pair(f.trial, 1220, 1340), 1350), "revoke");
        locked(s.observe_revoked(f.request(6), f.pair(f.prepared, 1400, 1520), 1530), "release");
        locked(s.restore(f.request(7), f.sample(f.prepared, 1580), true, 1590), "restore");
        locked(s.request_trial(f.request(8), 1600), "apply again");
        locked(s.tick(f.key.deadline_ms), "expiry");
    }
}

void joined(Results &out) {
    static_assert(!b::P61Session::physical_output_enabled);
    for (unsigned variant = 0; variant < 11; ++variant) {
        Joined j;
        j.stop();
        auto &f = j.f;
        auto &s = j.session;
        auto d = s.off(f.request(5), f.sample(j.tail8, 1100), 1110);
        out.check(d.timing.phase == t::Phase::owned && d.timing.intent == t::Intent::none &&
                  d.recovery_state.intent == r::Intent::none, "tail holds lease", variant);
        if (variant == 0) {
            d = s.off(f.request(6), f.sample(j.tail8, 1800), 1810);
            out.check(d.timing.phase == t::Phase::owned && d.timing.intent == t::Intent::none &&
                      d.recovery_state.intent == r::Intent::none, "wait again", variant);
            d = s.tick(2100);
        } else if (variant == 1) {
            d = s.off(f.request(6), f.sample(j.active, 1250), 1260);
        } else {
            // A single stale CC8 read on either side invalidates the pair.
            t::Pair pair{f.sample(variant == 2 ? j.tail8 : f.trial, 1250),
                         f.sample(variant == 3 ? j.tail8 : f.trial, 1370)};
            auto owner = f.request(7);
            switch (variant) {
                case 4: pair.second.value.avi.value->extended_colorimetry = 6; break;
                case 5: pair.first.value.vrr.value.reset(); break;
                case 6: pair.second.value.avi.status = -1; break;
                case 7: owner.caller = f.key.sentinel; break;
                case 8: pair.first.reader = f.key.sentinel; break;
                case 9: pair.second.owner_alive = false; break;
            }
            d = s.request_revoke(owner, pair, 1380);
            if (variant == 10) {
                out.check(d.timing.intent == t::Intent::mock_revoke_trial &&
                          d.timing.ownership == t::Ownership::revoke_pending &&
                          d.recovery_state.intent == r::Intent::none, "single P6 revoke", variant);
                auto duplicate = s.request_revoke(owner, pair, 1381);
                out.check(duplicate.timing.intent == t::Intent::none &&
                          duplicate.recovery_state.intent == r::Intent::none, "no double revoke", variant);
                continue;
            }
        }
        out.check(blocked(d), "unsafe revoke denied", variant);
        auto retry = s.request_revoke(f.request(8), f.pair(f.trial, 2200, 2320), 2330);
        out.check(blocked(retry), "clean reads cannot rearm", variant);
    }
}
#endif
} // namespace

int main() {
    static_assert(!r::Decision::physical_output_enabled && !t::P6TimingTransaction::physical_output_enabled);
    Results reads{"P4-AVI-VRR"}, actors{"P4-sentinel"}, wait{"P4-CC8"}, timing{"P6-revoke"};
    missing_reads(reads);
    sentinel(actors);
    tail(wait);
    revoke(timing);
    Results bridge{"P61-CC8"}, frame{"P61-frame"};
#ifndef P61_BASELINE
    joined(bridge);
    rejected_frame(frame);
#endif
    unsigned failed = 0;
    for (const auto &result : {reads, actors, wait, timing, bridge, frame}) {
        result.report();
        failed += result.failed;
    }
    std::printf("failed=%u physical_output_enabled=false\n", failed);
    return failed ? 1 : 0;
}

