// SPDX-License-Identifier: GPL-2.0-or-later
// Independent data-only fault injection. No device backend or native SDK.
#include "tvled-p62-backend.h"
#include "tvled-p61-mock.h"
#include <cstdio>
#include <cstdlib>

namespace {
using namespace tvled_v8;
using namespace tvled_v8::p62;
using O = Operation;
using T = p6::Phase;
using A = p6::Intent;
using Pic = p6::Picture;
constexpr uint64_t off_ms = 960;
constexpr uint64_t desktop_ms = 1820;

struct Checks {
    const char *name;
    unsigned count{}, failed{};
    void check(bool ok, const char *label, unsigned id) {
        ++count;
        if (!ok) {
            ++failed;
            std::printf("FAIL %s %s %u\n", name, label, id);
        }
    }
};

void require(bool ok, const char *step) {
    if (!ok) {
        std::fprintf(stderr, "Independent control failed at %s\n", step);
        std::exit(2);
    }
}

bool denied(const Report &r) {
    return r.fault != Fault::none && r.timing.phase == T::manual && r.pending == O::none &&
           r.timing.intent == A::none && !r.physical_output_enabled && !r.physical_confirmed;
}

struct Rig : p61::Inputs {
    OfflineBackend backend{lock};

    Receipt receipt() const {
        auto c = backend.pending();
        require(c != nullptr, "pending command");
        return {*c, key.owner, c->issued_ms + 5, c->issued_ms + 12, true, true, true, true, 0};
    }

    void accept(O op) {
        auto a = receipt();
        require(a.command.operation == op, "operation order");
        auto d = backend.receive(a, a.end_ms + 3);
        require(d.fault == Fault::none && d.pending == O::none &&
                backend.record(d.count - 1)->accepted, "receipt accepted");
    }

    // Stop at a pending operation, before its receipt. Use separate before/after
    // snapshots so an old pair cannot accidentally satisfy a later stage.
    explicit Rig(O until, bool sdr = false) : p61::Inputs(sdr) {
        auto desktop = pair(orig, 120, 230);
        auto baseline = pair(prepared, 410, 530);
        require(backend.open(key, desktop, baseline, {1, trial}, 540).timing.phase == T::ready, "open");
        require(backend.trial(request(10), 550).pending == O::trial, "trial");
        if (until == O::trial) return;
        accept(O::trial);
        require(backend.observe_trial(pair(trial, 610, 730), 740).timing.phase == T::owned, "owned");
        require(backend.admit(request(20), pair(active, 780, 900, false), frame, 910).fault == Fault::none, "admit");
        require(backend.stop(request(30), 920).fault == Fault::none, "stop");
        require(backend.off(request(40), sample(active, 950), off_ms).pending == O::off, "off");
        if (until == O::off) return;
        accept(O::off);
        require(backend.revoke(request(50), pair(trial, 1080, 1200), 1210).pending == O::revoke, "revoke");
        if (until == O::revoke) return;
        accept(O::revoke);
        require(backend.ordinary(request(60), pair(prepared, 1260, 1380), 1390).pending == O::release, "release");
        if (until == O::release) return;
        accept(O::release);
        require(backend.resync(pair(prepared, 1440, 1560), 1570).ordinary_sdr, "stable SDR");
        auto d = backend.restore(request(70), sample(prepared, 1600), 1610);
        if (!sdr) {
            require(d.pending == O::color, "color");
            if (until == O::color) return;
            accept(O::color);
            auto adjusted = prepared;
            adjusted.color = orig.color;
            adjusted.windows.value->encoding = orig.windows.value->encoding;
            adjusted.windows.value->bpc = orig.windows.value->bpc;
            require(backend.restore(request(80), sample(adjusted, 1650), 1660).pending == O::advanced, "advanced");
            if (until == O::advanced) return;
            accept(O::advanced);
        }
        auto restored = backend.restored(pair(orig, 1700, desktop_ms), desktop_ms + 10);
        require(restored.timing.phase == T::observe_restore, "restored");
    }

    SignalReport sink(uint64_t when, uint64_t seqno, Pic p = Pic::simulated_no_signal) const {
        return {key, *orig.identity.value, key.observer, seqno, when, true, true, p};
    }

    Report checkpoint(uint64_t delay, Pic picture) {
        auto o = sample(orig, desktop_ms + delay);
        o.picture = picture;
        return backend.monitor(o, o.receipt_ms + 10);
    }

    void finish() {
        for (unsigned delay : {5000u, 30000u, 120000u, 300000u, 600000u})
            require(checkpoint(delay, Pic::simulated_visible).fault == Fault::none, "monitor");
        require(backend.report().software_window_completed && backend.report().checkpoints == 5, "window");
    }

    bool sticky(const Report &first) {
        if (!denied(first) || backend.pending()) return false;
        constexpr uint64_t later = desktop_ms + 700000;
        auto retry = backend.trial(request(100), later);
        auto cleanup = backend.revoke(request(101), pair(trial, later + 100, later + 220), later + 230);
        auto late = backend.tick(later + 500);
        for (auto &d : {retry, cleanup, late}) {
            if (!denied(d) || d.fault != first.fault || d.timing.reason != first.timing.reason ||
                d.count != first.count || backend.record(d.count)) return false;
        }
        return true;
    }
};

constexpr std::array<O, 6> commands{{O::trial, O::off, O::revoke, O::release, O::color, O::advanced}};

void receipt_tests(Checks &out) {
    for (unsigned i = 0; i < commands.size(); ++i) {
        for (unsigned fault = 0; fault < 17; ++fault) {
            Rig f(commands[i]);
            auto &b = f.backend;
            auto a = f.receipt();
            auto now = a.end_ms + 3;
            auto why = Fault::receipt;
            switch (fault) {
                case 0: a.command.operation = O::none; break;
                case 1: ++a.command.key.generation; break;
                case 2: ++a.command.id; break;
                case 3: ++a.command.issued_ms; break;
                case 4: ++a.command.target.target_id; break;
                case 5: ++a.writer.birth; break;
                case 6: a.writer = f.key.sentinel; break;
                case 7: a.authenticated = false; break;
                case 8: a.owner_alive = false; break;
                case 9: a.sentinel_alive = false; break;
                case 10: a.begin_ms = a.command.issued_ms - 1; why = Fault::stale; break;
                case 11: a.begin_ms = a.end_ms + 1; why = Fault::stale; break;
                case 12: a.end_ms = now + 1; why = Fault::stale; break;
                case 13: a.attempted = false; why = Fault::status; break;
                case 14: a.status.reset(); why = Fault::status; break;
                case 15: a.status = -1; why = Fault::status; break;
                case 16: now = a.command.issued_ms + 250; why = Fault::timeout; break;
            }
            auto d = b.receive(a, now);
            auto entry = b.record(i);
            out.check(d.fault == why && d.count == i + 1 && entry && !entry->accepted &&
                      !entry->evidence && f.sticky(d), "command*100+fault", i * 100 + fault);
        }
        Rig f(commands[i]);
        auto a = f.receipt();
        auto d = f.backend.receive(a, a.command.issued_ms + 249);
        out.check(d.fault == Fault::none && f.backend.record(i)->accepted, "249ms accepted", i);
        auto dup = f.backend.receive(a, a.command.issued_ms + 249);
        out.check(f.sticky(dup) && dup.count == i + 1, "duplicate", i);
    }
}

void interrupted(Checks &out) {
    for (unsigned i = 0; i < commands.size(); ++i) {
        Rig f(commands[i]);
        auto &b = f.backend;
        auto a = f.receipt();
        auto t = a.command.issued_ms;
        out.check(b.tick(t + 249).pending == commands[i], "pending without receipt", i);
        auto timeout = b.tick(t + 250);
        auto late = b.receive(a, t + 251);
        out.check(timeout.fault == Fault::timeout && timeout.count == i + 1 && denied(timeout) &&
                  !b.record(i)->received && late.fault == Fault::timeout && f.sticky(late),
                  "timeout, then late receipt", i);
        if (!i) continue;
        Rig next(commands[i]);
        auto replay = *next.backend.record(i - 1)->received;
        auto now = next.receipt().command.issued_ms + 15;
        auto d = next.backend.receive(replay, now);
        out.check(d.fault == Fault::receipt && next.backend.record(i - 1)->accepted &&
                  !next.backend.record(i)->accepted && d.count == i + 1 && next.sticky(d),
                  "prior operation receipt", i);
    }
}

void timing_tests(Checks &out) {
    for (unsigned fault = 0; fault < 9; ++fault) {
        Rig f(O::trial);
        auto &b = f.backend;
        if (fault != 0) f.accept(O::trial);
        auto p = f.pair(f.trial, 610, 730);
        switch (fault) {
            case 1: p.first.value.begin_ms = 561; break; // receipt ends at 562
            case 2: p.first.value.timing = f.prepared.timing; break;
            case 3: p.second.value.timing.value->flags ^= 1; break;
            case 4: ++p.first.value.os_timing.value->pclk_hz; break;
            case 5: p.second.value.identity.value->path += "-other"; break;
            case 6: p.second.sequence = p.first.sequence; break;
            case 7: p.first.picture = Pic::simulated_no_signal; break;
            case 8: p.second.value.timing.status = -1; break;
        }
        auto d = b.observe_trial(p, 740);
        out.check(d.count == 1 && d.timing.ownership == p6::Ownership::uncertain && f.sticky(d),
                  "no trial ownership", fault);
    }
}

void off_tests(Checks &out) {
    for (unsigned delay : {999u, 1000u, 1001u, 12000u}) {
        Rig f(O::off);
        f.accept(O::off);
        auto &b = f.backend;
        unsigned waits = 0;
        for (unsigned dt = 60; dt < 900; dt += 110) {
            auto d = b.residual(f.request(40), f.sample(f.active, off_ms + dt), off_ms + dt + 5);
            if (d.fault == Fault::none && d.pending == O::none && d.count == 2) ++waits;
        }
        out.check(waits == 8, "mode7 wait without duplicate", delay);
        auto now = off_ms + delay;
        auto d = b.tick(now);
        if (delay == 999) {
            out.check(d.fault == Fault::none && d.count == 2, "wait until bound", delay);
            d = b.tick(now + 1);
        }
        out.check(d.timing.reason == p6::Reason::deadline && d.count == 2 && f.sticky(d),
                  "mode7 timeout terminal", delay);
    }
    for (unsigned delay : {999u, 1000u, 1001u, 12000u}) {
        Rig f(O::off);
        f.accept(O::off);
        auto now = off_ms + delay;
        auto pair = f.pair(f.trial, now - 130, now - 10);
        auto d = f.backend.revoke(f.request(50), pair, now);
        if (delay < 1000) {
            out.check(d.pending == O::revoke && d.count == 3, "neutral before deadline", delay);
        } else {
            out.check(d.timing.reason == p6::Reason::deadline && d.count == 2 && f.sticky(d),
                      "late neutral", delay);
        }
    }
    for (unsigned fault = 0; fault < 8; ++fault) {
        Rig f(O::off);
        auto &b = f.backend;
        auto receipt = f.receipt();
        if (fault != 0) f.accept(O::off);
        auto pair = f.pair(f.trial, 1080, 1200);
        auto r = f.request(50);
        switch (fault) {
            case 1: pair.first.value.begin_ms = receipt.end_ms - 1; break;
            case 2: pair.second.value.hdr.status = -1; break; // stale mode0
            case 3: pair.first.value.hdr.value->mode = 7; break;
            case 4: pair.second.value.color.value->colorimetry = 8; break;
            case 5: pair.second.renderer_quiesced = false; break;
            case 6: r.op_id = receipt.command.id; break;
            case 7: r.caller = f.key.sentinel; break;
        }
        auto d = b.revoke(r, pair, 1210);
        out.check(d.count == 2 && f.sticky(d), "revoke forbidden", fault);
    }
    Rig lost(O::off);
    auto d = lost.backend.tick(off_ms + 250);
    out.check(d.fault == Fault::timeout && d.count == 2 && lost.sticky(d), "missing receipt", 0);
}

void ordinary_tests(Checks &out) {
    for (unsigned fault = 0; fault < 9; ++fault) {
        Rig f(O::revoke);
        if (fault != 0) f.accept(O::revoke);
        auto p = f.pair(f.prepared, 1260, 1380);
        switch (fault) {
            case 1: p.first.value.begin_ms = 1221; break; // receipt ends at 1222
            case 2: p.first.value.timing = f.trial.timing; break;
            case 3: p.second.value.timing = f.trial.timing; break;
            case 4: p.first.value.hdr.value->mode = 7; break;
            case 5: p.second.value.color.value->colorimetry = 8; break;
            case 6: p.first.value.avi.status.reset(); break;
            case 7: p.second.value.vrr.value->enabled = true; break;
            case 8: p.first.picture = Pic::simulated_no_signal; break;
        }
        auto d = f.backend.ordinary(f.request(60), p, 1390);
        out.check(!d.ordinary_sdr && d.count == 3 && f.sticky(d),
                  "ordinary proof before release", fault);
    }
    for (unsigned fault = 0; fault < 12; ++fault) {
        Rig f(O::release);
        auto &b = f.backend;
        if (fault != 0) f.accept(O::release);
        auto p = f.pair(f.prepared, 1440, 1560);
        switch (fault) {
            case 1: p.first.value.begin_ms = 1401; break;
            case 2: p.first.value.timing = f.trial.timing; break;
            case 3: p.second.value.timing = f.trial.timing; break;
            case 4: p.second.value.vrr.value.reset(); break;
            case 5: p.first.value.avi.value->extended_colorimetry = 6; break;
            case 6: p.second.value.windows.value->bpc = 10; break;
            case 7: p.second.value.os_timing.value->desktop_x++; break;
            case 8: p.first.picture = Pic::simulated_no_signal; break;
            case 9: p.second.picture = Pic::simulated_no_signal; break;
            case 10: p.second.sequence = p.first.sequence; break;
            case 11: p = f.pair(f.prepared, 1461, 1560); break;
        }
        auto d = b.resync(p, 1570);
        out.check(!d.ordinary_sdr && d.count == 4 && f.sticky(d), "unstable after release", fault);
        if (fault == 8 || fault == 9)
            out.check(d.signal_lost && d.fault == Fault::sdr_loss, "SDR picture loss", fault);
    }
    for (unsigned gap : {100u, 101u}) {
        Rig f(O::release);
        f.accept(O::release);
        auto d = f.backend.resync(f.pair(f.prepared, 1560 - gap, 1560), 1570);
        out.check(d.ordinary_sdr && d.fault == Fault::none && d.count == 4, "SDR stable", gap);
    }
}

void sink_tests(Checks &out) {
    // An authenticated negative can arrive between issuing a command and
    // receiving its ACK. Even the correct ACK can no longer authorize progress.
    for (O op : {O::release, O::color, O::advanced}) {
        Rig f(op);
        auto &b = f.backend;
        auto receipt = f.receipt();
        auto when = receipt.command.issued_ms + 2;
        auto visible = b.signal(f.sink(when, 1, Pic::simulated_visible), when + 1);
        out.check(visible.pending == op && visible.fault == Fault::none &&
                  !visible.physical_confirmed, "presence cannot ACK", visible.count);
        auto lost = b.signal(f.sink(when + 2, 2), when + 3);
        auto late = b.receive(receipt, receipt.end_ms + 1);
        out.check(lost.signal_lost && lost.fault == Fault::sdr_loss &&
                  late.signal_lost && !b.record(lost.count - 1)->accepted && f.sticky(late),
                  "loss during pending operation", lost.count);
    }
    for (unsigned fault = 0; fault < 13; ++fault) {
        Rig f(O::none);
        f.finish();
        auto &b = f.backend;
        constexpr uint64_t end = desktop_ms + 600000;
        auto ok = b.signal(f.sink(end + 100, 3, Pic::simulated_visible), end + 110);
        require(ok.fault == Fault::none && ok.software_window_completed, "sink positive");
        auto o = f.sink(end + 420, 5);
        switch (fault) {
            case 0: o.key.lease++; break;
            case 1: o.key.generation++; break;
            case 2: o.key.observer.birth++; break;
            case 3: o.reader = f.key.owner; break;
            case 4: ++o.reader.birth; break;
            case 5: o.target.path += "-foreign"; break;
            case 6: o.independent = false; break;
            case 7: o.authenticated = false; break;
            case 8: o.sequence = 3; break;
            case 9: o.observed_ms = end + 100; break;
            case 10: o.observed_ms = end + 300; break; // age 251 ms
            case 11: o.observed_ms = end + 552; break;
            case 12: o.sequence = 0; break;
        }
        auto ignored = b.signal(o, end + 551);
        out.check(!ignored.signal_lost && ignored.fault == Fault::none &&
                  ignored.software_window_completed, "reject foreign/stale loss", fault);
        // An invalid high sequence cannot poison the authentic channel.
        auto lost = b.signal(f.sink(end + 350, 4), end + 600);
        out.check(lost.fault == Fault::delayed_loss && lost.signal_lost && lost.count == 6 &&
                  lost.software_window_completed && lost.checkpoints == 5 && f.sticky(lost),
                  "bound loss at age 250ms", fault);
        auto visible = b.signal(f.sink(end + 700, 6, Pic::simulated_visible), end + 710);
        out.check(visible.signal_lost && visible.simulated_picture == Pic::simulated_no_signal &&
                  denied(visible), "late visible cannot clear loss", fault);
    }
}

void monitor_tests(Checks &out) {
    for (bool sdr : {true, false}) {
        Rig f(O::none, sdr);
        f.finish();
        auto d = f.backend.report();
        out.check(d.count == (sdr ? 4u : 6u) && d.ordinary_sdr && !d.physical_confirmed &&
                  d.timing.phase == T::software_observed, "complete software only", sdr);
        for (unsigned i = 0; i < d.count; ++i) {
            auto r = f.backend.record(i);
            out.check(r && r->command.operation == commands[i] && r->accepted &&
                      r->received && bool(r->evidence) == (i < 4), "journal", i);
        }
    }
    for (unsigned fault = 0; fault < 7; ++fault) {
        Rig f(O::none);
        f.finish();
        auto &b = f.backend;
        auto o = f.sample(f.orig, desktop_ms + 600500);
        o.picture = Pic::simulated_no_signal;
        switch (fault) {
            case 0: ++o.key.generation; break;
            case 1: --o.sequence; break;
            case 2: ++o.value.identity.value->target_id; break;
            case 3: o.reader = f.key.sentinel; break;
            case 4: o.independent = false; break;
            case 5: o.authenticated = false; break;
            case 6: o.renderer_quiesced = false; break;
        }
        auto ignored = b.monitor(o, o.receipt_ms + 10);
        out.check(!ignored.signal_lost && ignored.fault == Fault::none &&
                  ignored.software_window_completed, "unbound negative", fault);
        auto lost = f.checkpoint(601000, Pic::simulated_no_signal);
        out.check(lost.fault == Fault::delayed_loss && lost.signal_lost &&
                  lost.checkpoints == 5 && lost.count == 6 && f.sticky(lost), "late negative", fault);
        auto back = f.checkpoint(602000, Pic::simulated_visible);
        out.check(back.signal_lost && back.fault == Fault::delayed_loss && denied(back), "loss latched", fault);
    }
    for (auto at : {4999u, 5000u, 5001u}) {
        Rig f(O::none);
        auto d = f.checkpoint(at, Pic::simulated_no_signal);
        out.check(d.checkpoints == 0 && d.signal_lost && f.sticky(d), "loss before/during sample", at);
    }
}
} // namespace

int main() {
    static_assert(!OfflineBackend::physical_output_enabled && !Report::physical_confirmed);
    Checks a{"receipts"}, b{"timing"}, c{"OFF"}, d{"SDR"}, e{"monitor"}, sink{"sink"};
    Checks aborted{"interrupted"};
    receipt_tests(a);
    interrupted(aborted);
    timing_tests(b);
    off_tests(c);
    ordinary_tests(d);
    monitor_tests(e);
    sink_tests(sink);
    unsigned count = 0, failed = 0;
    for (auto group : {a, b, c, d, e, sink, aborted}) {
        std::printf("%s checks=%u failed=%u\n", group.name, group.count, group.failed);
        count += group.count;
        failed += group.failed;
    }
    std::printf("p62_independent=%u failed=%u physical_output_enabled=false\n", count, failed);
    return failed ? 1 : 0;
}
