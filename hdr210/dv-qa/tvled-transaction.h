// Pure transaction protocol. All clocks are monotonic, all driver/process
// operations are injected. The production executable cannot invoke this with
// real display write ops. All mutation paths require explicit separate enable.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
namespace tvled_guard {
enum class State { idle, snapshot, prepare, armed, ready, mode_ready, playing, stopping, restoring, done, blocked };
enum class Read { ok, timeout, exited, bad_message, changed_identity, transport_invalid };
struct Snapshot {
    std::string identity; // private in-memory opaque id; never serialized in logs
    uint64_t timing=0;    // backend equality of all captured timing fields
    uint32_t hdr=0, mode=0, range=0, bpc=0, format=0;
    bool valid=false;
};
struct Result {
    State state=State::idle;
    bool played=false, first_present=false, stopped=false, restore_attempted=false, restored=false;
    std::string status;
    std::vector<State> trace;
};
struct Ops {
    virtual ~Ops()=default;
    virtual uint64_t now()=0;
    virtual bool snapshot(Snapshot&)=0;
    virtual bool same(const Snapshot&)=0; // false if any identity field/active count changed
    virtual bool unchanged_timing(const Snapshot&)=0;
    virtual bool prepare(const Snapshot&,uint64_t)=0;
    virtual bool prepared_ok(const Snapshot&)=0;
    virtual bool arm(const Snapshot&,uint64_t)=0; // launches exact child job & authenticated IPC
    virtual Read wait_ready(const Snapshot&,uint64_t)=0; // child FSE and lease checks
    virtual bool mode7(const Snapshot&,uint64_t)=0; // no PLAY if either call/readback fails
    virtual bool mode7_ok(const Snapshot&)=0;
    virtual bool play(uint64_t)=0;
    virtual Read wait_present(const Snapshot&,uint64_t)=0;
    virtual Read wait_end(const Snapshot&,uint64_t)=0; // heartbeats/topology checks, max deadline
    virtual bool stop_and_join(uint64_t)=0; // STOP then terminate only owned child, verify exited
    virtual bool restore(const Snapshot&,uint64_t)=0; // each operation separately identity gated
    virtual bool exact(const Snapshot&)=0;
};
inline Result run(Ops& o,uint64_t ms) {
    Result r;
    auto st=[&](State s){r.state=s;r.trace.push_back(s);};
    // At most 15 s of *total* disruptive transaction (includes preparation).
    // Restoration gets a separate small deadline; do not let child run longer.
    Snapshot base;
    if(!ms || ms>15000){st(State::blocked);r.status="bad-duration";return r;}
    auto valid=[&]{return o.same(base)&&o.unchanged_timing(base);};
    st(State::snapshot);
    if(!o.snapshot(base)||!base.valid||!valid()){
        st(State::blocked);r.status="snapshot-unqualified";return r;
    }
    // Read-only snapshot hashing and qualification never alters the monitor.
    // Start the disruptive 15 s lease immediately before first possible mutation.
    const uint64_t deadline=o.now()+ms;auto within=[&]{return o.now()<deadline;};
    // Mutation might have partially succeeded even if it returns failure.
    // Arm only once and always unwind after prepare was attempted.
    st(State::prepare);
    bool armed=false;
    if(!valid()||!within()) {st(State::blocked);r.status="identity-changed-before-prepare";return r;}
    bool prepared=o.prepare(base,deadline);
    if(!prepared||!within()||!valid()||!o.prepared_ok(base))r.status="prepare-rejected";
    else {
        st(State::armed);armed=true;
        if(!o.arm(base,deadline)||!within())r.status="arm-rejected";
        else if(o.wait_ready(base,deadline)!=Read::ok||!within()||!valid()||!o.prepared_ok(base))r.status="ready-rejected";
        else {
            st(State::ready);
            if(!o.mode7(base,deadline)||!within()||!valid()||!o.mode7_ok(base))r.status="mode7-rejected";
            else {
                st(State::mode_ready);
                if(!valid()||!within()||!o.mode7_ok(base)||!within()||!o.play(deadline))r.status="play-rejected";
                else {
                    st(State::playing);r.played=true;
                    if(o.wait_present(base,deadline)!=Read::ok||!within()||!valid()||!o.mode7_ok(base))r.status="present-unconfirmed";
                    else {
                        r.first_present=true;
                        auto outcome=o.wait_end(base,deadline);
                        switch(outcome){
                            case Read::ok:r.status="child-finished";break;
                            case Read::timeout:r.status="timeout";break;
                            case Read::exited:r.status="child-exited";break;
                            case Read::changed_identity:r.status="identity-changed";break;
                            case Read::transport_invalid:r.status="transport-lost";break;
                            default:r.status="child-protocol-error";break;
                        }
                    }
                }
            }
        }
    }
    st(State::stopping);
    // A child may have been created even when ARM failed, so join whenever arm
    // was attempted. Child must release FSE or be confirmed dead FIRST.
    r.stopped=!armed||o.stop_and_join(o.now()+3000);
    st(State::restoring);
    // Never guess which new monitor occupies a stale GDI name: no restore if
    // current identity cannot be proven, even if timing is identical.
    if(!r.stopped){r.status+="/child-not-confirmed-dead";st(State::blocked);return r;}
    if(!o.same(base)){r.status+="/restore-withheld-identity";st(State::blocked);return r;}
    if(!o.unchanged_timing(base)){r.status+="/restore-withheld-timing";st(State::blocked);return r;}
    r.restore_attempted=true;
    // Backend can avoid SET completely if exact state is already restored.
    r.restored=o.exact(base)||(o.restore(base,o.now()+5000)&&o.same(base)&&o.exact(base));
    if(!r.restored){r.status+="/restore-failed";st(State::blocked);return r;}
    st(State::done);r.status+="/restored";return r;
}
}
