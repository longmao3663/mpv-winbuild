// SPDX-License-Identifier: GPL-2.0-or-later
#include "tvled-v8-native-contract.h"
#include "tvled-v8-recovery-mock.h"
#include "tvled-p62-mock.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace tvled_v8;
using namespace tvled_v8::native;
using State = tvled_v8::native::State;

namespace {
struct Device {
    uint64_t time{1000};
    State state{State::original_hdr};
    std::vector<Action> calls;
    int fail_next{-1};
    uint64_t ready_delay{},intent_delay{};
    unsigned apply_count{};
    bool ignore_off{};
    bool ignore_trial{};
    bool ignore_revert{};
    bool ignore_hdr_up{};
    bool receipt_ok{true};

    uint64_t now() const { return time; }
    bool ready(Action) { time+=ready_delay; return true; }
    bool intent(Action a) { calls.push_back(a); time+=intent_delay; return true; }
    int apply(Action a) {
        ++apply_count;
        if (fail_next >= int(calls.size()) - 1) {
            const int rc = -7;
            fail_next = -1;
            return rc;
        }
        switch (a) {
        case Action::hdr_down: state = State::ordinary; break;
        case Action::trial: if (!ignore_trial) state = State::tagged; break;
        case Action::enter: state = State::active; break;
        case Action::off: if (!ignore_off) state = State::tagged; break;
        case Action::revert: if (!ignore_revert) state = State::ordinary; break;
        case Action::hdr_up: if (!ignore_hdr_up) state = State::original_hdr; break;
        }
        return 0;
    }
    bool receipt(Action, int) { return receipt_ok; }
    void wait(unsigned ms) { time += ms; }
    HdmiLinkState read() {
        time += 10;
        HdmiLinkState s = mock::neutral(time);
        auto& t = *s.timing.value;
        auto& w = *s.windows.value;
        auto& a = *s.avi.value;
        auto& c = *s.color.value;
        auto& h = *s.hdr.value;
        t.logical_rr = 24;
        t.aspect = 0x100009;
        t.repetition = 1;
        t.flags = 0;
        a.it_content = 1;
        a.ycc_range = 2;
        a.rgb_range = 2;
        w.hdr_supported = w.wcg_supported = true;
        if (state == State::original_hdr) {
            w.hdr_user = true;
            w.active_mode = 2;
            *s.output.value = 1;
            c.colorimetry = 8;
            h.mode = 2;
        }
        if (state == State::ordinary || state == State::original_hdr) {
            t.name = "HDMI EXT: 3840x2160x23.98/24hz";
            t.status_bits = 0x17401b03;
        } else {
            t.name = "CUST:3840x2160x23.976Hz";
            t.status_bits = 0x57401b00;
        }
        if (state == State::original_hdr) {
            a.colorimetry = 3;
            a.extended_colorimetry = 6;
        } else {
            a.colorimetry = state == State::active ? 3 : 0;
            a.extended_colorimetry = 0;
        }
        if (state == State::active) {
            h.mode = 7;
            c.colorimetry = 0;
        }
        s.begin_ms = time - 10;
        s.end_ms = time;
        return s;
    }
};
unsigned checks{};
void check(bool ok, const char* message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(1);
    }
}
}
#ifdef TVLED_V8_EMBED_CONTRACT
int tvled_v8_mock_selftest() {
#else
int main() {
#endif
    using A = Action;
    {
        Device d;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        const bool prepared = owner.prepare();
        const bool tried = prepared && owner.trial();
        const bool entered = tried && owner.enter();
        if (!(prepared && tried && entered && owner.live())) {
            std::fprintf(stderr, "lifecycle stages %d %d %d time=%llu state=%d\n",
                         prepared, tried, entered, (unsigned long long)d.now(), int(d.state));
        }
        check(prepared && tried && entered && owner.live(), "normal lifecycle");
        check(owner.rollback(StopProof::protocol_quiesced), "exact restore");
        check(d.calls == std::vector<A>{A::hdr_down, A::trial, A::enter, A::off, A::revert, A::hdr_up},
              "public actions ordered once");
    }
    {
        Device d;
        d.fail_next = 0;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(!owner.prepare() && owner.ambiguous(), "failed call uncertain");
        check(!owner.rollback(StopProof::protocol_quiesced) && d.calls.size() == 1, "never retry failed call");
    }
    {
        Device d;
        d.ignore_trial = true;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(!owner.prepare() || !owner.trial(), "trial without tagged result rejected");
        check(owner.rollback(StopProof::protocol_quiesced), "known own trial reverted");
        check(d.calls == std::vector<A>{A::hdr_down, A::trial, A::revert, A::hdr_up}, "revert once then HDR");
        check(d.state == State::original_hdr, "restored after no-effect trial");
    }
    for (int fault = 0; fault < 6; ++fault) {
        Device d;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(owner.prepare() && owner.trial() && owner.enter(), "setup active");
        if (fault == 0) d.ignore_off = true;
        if (fault == 1) d.ignore_revert = true;
        if (fault == 2) d.ignore_hdr_up = true;
        if (fault == 3) d.fail_next = int(d.calls.size());
        if (fault == 4) d.time += 16000;
        if (fault == 5) d.state = State::ordinary;
        const bool rolled = owner.rollback(StopProof::protocol_quiesced);
        if (rolled) std::fprintf(stderr, "unexpected rollback fault=%d state=%d calls=%zu\n", fault, int(d.state), d.calls.size());
        check(!rolled, "residual or failed return is uncertain");
        check(!owner.rollback(StopProof::protocol_quiesced), "uncertain rollback cannot retry");
        if (fault == 0) {
            check(std::count(d.calls.begin(), d.calls.end(), A::off) == 1, "OFF success residual NV7 not repeated");
        }
        if (fault == 3) {
            check(std::count(d.calls.begin(), d.calls.end(), A::off) == 1, "failed OFF return not retried");
        }
    }
    {
        Device d;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(owner.prepare() && owner.trial() && owner.enter(), "setup before ambiguous return");
        d.receipt_ok = false;
        check(!owner.rollback(StopProof::protocol_quiesced) && owner.ambiguous(), "missing receipt uncertain");
        check(d.calls.size() == 4, "ambiguous OFF sent once");
    }
    {
        Device d;
        d.state = State::ordinary;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(!owner.prepare() && d.calls.empty(), "only Sony HDR baseline allowed");
    }
    {
        Device d;
        Owner<Device> owner(d, d.read(), d.now() + 15000);
        check(owner.prepare() && owner.trial() && owner.enter(), "setup no-quiesce");
        check(!owner.rollback(StopProof::none) && d.calls.size() == 3, "rollback requires renderer quiesced");
    }
    {
        Device d;
        const auto lease = d.now() + 5000;
        Owner<Device> owner(d, d.read(), lease, lease + 5000);
        check(owner.prepare() && owner.trial() && owner.enter() && owner.live(), "setup grace");
        d.time = lease + 100;
        check(owner.rollback(StopProof::protocol_quiesced) && d.state == State::original_hdr, "restore grace after lease expiry");
        check(std::count(d.calls.begin(), d.calls.end(), A::off) == 1 &&
              std::count(d.calls.begin(), d.calls.end(), A::revert) == 1,
              "post-expiry cleanup writes once");
    }
    {
        Device d;
        struct RefusingDevice {
            Device& inner;
            uint64_t now() const { return inner.now(); }
            bool ready(Action a) const { return a != Action::trial; }
            bool intent(Action a) { return inner.intent(a); }
            int apply(Action a) { return inner.apply(a); }
            bool receipt(Action a, int status) { return inner.receipt(a, status); }
            void wait(unsigned ms) { inner.wait(ms); }
            HdmiLinkState read() { return inner.read(); }
        } refusing{d};
        Owner<RefusingDevice> owner(refusing, d.read(), d.now() + 15000);
        check(owner.prepare() && !owner.trial() && !owner.ambiguous(), "public GET failure before trial write");
        check(owner.rollback(StopProof::protocol_quiesced) && d.state == State::original_hdr, "restore after refused trial");
        check(std::count(d.calls.begin(), d.calls.end(), A::trial) == 0 &&
              std::count(d.calls.begin(), d.calls.end(), A::revert) == 0,
              "unissued trial has no revert or tag write");
    }
    {
        Device d;
        auto baseline=d.read();
        auto id=*baseline.identity.value;
        id.source_id=0; id.target_id=0;
        check(endpoint_id_valid(id),"Windows zero-based endpoint IDs permitted");
        id.nv_id=0;
        check(!endpoint_id_valid(id),"invalid NV display not permitted");
        check(precheck_matches("PRECHECK_OK a i 12 34","a","i",12,34),"precheck identity and birth");
        check(!precheck_matches("PRECHECK_OK a i 12 35","a","i",12,34),"wrong child birth rejected");
        check(!carrier_ready_matches("CARRIER_READY a i","a","i",true,false),"carrier cannot precede SDR");
        check(!carrier_ready_matches("READY a i","a","i",true,true),"legacy readiness rejected");
        check(carrier_ready_matches("CARRIER_READY a i","a","i",true,true),"two phase readiness");
        StopReceipt stop;
        check(!stop.receive("STOP_REQUIRED n NORMAL 1 2 0","n"),"impossible accepted count");
        check(!stop.receive("STOP_REQUIRED n NORMAL 2 1 0","n"),"unaccounted attempt");
        check(!stop.receive("STOP_REQUIRED n NORMAL 1 1 1","n"),"unknown without outstanding attempt");
        check(!stop.receive("STOP_REQUIRED n NORMAL 1 1 0 trailing","n"),"malformed receipt");
        check(!stop.receive("STOP_REQUIRED n NORMAL 01 1 0","n"),"noncanonical receipt");
        check(stop.receive("STOP_REQUIRED n NORMAL 2 1 1","n")&&
            stop.proof()==StopProof::none,"uncertain Present not a quiescence proof");
        check(!stop.receive("STOP_REQUIRED n NORMAL 2 2 0","n"),"STOP not replaceable");
        StopReceipt clear;
        check(clear.receive("STOP_REQUIRED n USER_STOP 2 2 0","n")&&
            clear.proof()==StopProof::protocol_quiesced,"authenticated stop contract");
        check(submission_proof(stop,true,false)==Submission::unknown,"unknown submit cannot mean absent");
        check(submission_proof(clear,true,false)==Submission::unknown,"accepted without FIRST is not absence");
        check(submission_proof(clear,true,true)==Submission::witnessed,"accepted plus FIRST witnessed");
        StopReceipt empty,zero;
        check(submission_proof(empty,true,false)==Submission::unknown,"lost STOP after PLAY uncertain");
        check(submission_proof(empty,false,false)==Submission::absent,"preplay absent");
        check(zero.receive("STOP_REQUIRED n NORMAL 0 0 0","n")&&
              submission_proof(zero,true,false)==Submission::absent,"zero receipt after PLAY absent");
        check(submission_proof(zero,true,true)==Submission::unknown,"contradictory first present receipt");
    }
    {
        Device d;
        Owner<Device> owner(d,d.read(),d.now()+15000);
        check(owner.prepare()&&owner.trial()&&owner.enter(),"journal entry");
        check(!owner.rollback(StopProof::none)&&owner.diagnostic()==Diagnostic::active&&
              owner.journal_count()==3,"no stop proof: independent diagnosis needed, no writes");
        check(owner.rollback(StopProof::process_exited)&&owner.journal_count()==6,
              "verified process exit enables one mock cleanup");
        for(unsigned i=0;i<6;++i) {
            auto r=owner.record(i);
            check(r&&r->receipt_valid&&r->status==0&&r->settled&&r->received_ms>=r->issued_ms,"journal ordered receipt and proof");
        }
    }
    {
        Device d; d.fail_next=0;
        Owner<Device> owner(d,d.read(),d.now()+15000);
        check(!owner.prepare()&&owner.ambiguous(),"unknown setter result");
        check(!owner.rollback(StopProof::process_exited)&&owner.journal_count()==1&&
              owner.diagnostic()==Diagnostic::original,"diagnostic does not authorize retry");
    }
    {
        for(int f=0;f<2;++f) {
            Device d;
            if(f==0)d.ready_delay=2500;
            else d.intent_delay=2500;
            Owner<Device> owner(d,d.read(),d.now()+15000);
            check(!owner.prepare()&&!owner.has_touched()&&!d.apply_count&&
                  owner.journal_count()==0,"delayed ready/intent never dispatches");
            check(f==0?!owner.ambiguous():owner.ambiguous(),"expired recorded intent is uncertain");
        }
    }
    // The independent P6.1/P6.2 rehearsal is run as a separate state machine
    // with distinct mock observer/sentinel actors. It cannot mint native authority.
    for(auto scenario:tvled_v8::p62::scenario_names) {
        bool verified=true;
        const bool passed=tvled_v8::p62::run_scenario(scenario,
            [&](uint64_t,const char*,tvled_v8::p62::Report r,
                const tvled_v8::p62::OfflineBackend&,const p6::Key&key) {
                verified=verified&&!r.physical_output_enabled&&!r.physical_confirmed&&p6::valid_key(key);
            });
        check(passed&&verified,"independent P6.2 replay and authority isolation");
    }
    std::printf("v8_native_contract_checks=%u physical_setter_calls=0\n", checks);
    return 0;
}
