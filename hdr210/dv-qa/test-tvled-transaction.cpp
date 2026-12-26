#include "tvled-transaction.h"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace tvled_guard;
struct Mock:Ops {
    std::string fault;
    uint64_t clock=1000;
    Snapshot base={"same-target",42,1,2,1,10,1,true},current=base;
    bool child=false,fse=false,stop=false,restore_called=false,readied=false,played=false;
    int mutations=0,restore_calls=0,windows_hdr_fallbacks=0;
    explicit Mock(std::string f):fault(std::move(f)){}
    uint64_t now()override{return clock;}
    bool snapshot(Snapshot& s)override {s=current;if(fault=="snapshot")s.valid=false;return true;}
    bool same(const Snapshot&s)override{return s.identity==current.identity;}
    bool unchanged_timing(const Snapshot&s)override{return s.timing==current.timing;}
    bool prepare(const Snapshot&,uint64_t)override {
        ++mutations;current.hdr=0;
        if(fault=="prepare-fail")return false;
        current.mode=0;current.range=0;current.bpc=8;current.format=0;
        if(fault=="prepare-wrong-timing")current.timing++;
        return true;
    }
    bool prepared_ok(const Snapshot&)override{return current.hdr==0&&current.mode==0&&current.range==0&&current.bpc==8&&current.format==0;}
    bool arm(const Snapshot&,uint64_t)override {
        child=true;
        return fault!="spawn-uncertain";
    }
    Read wait_ready(const Snapshot&,uint64_t deadline)override {
        if(fault=="ready-deadline") {clock=deadline;return Read::timeout;}
        if(fault=="crash-before-ready"){child=false;return Read::exited;}
        if(fault=="bad-nonce")return Read::bad_message;
        if(fault=="hotplug-ready"){current.identity="different-target";return Read::changed_identity;}
        fse=true;readied=true;
        return Read::ok;
    }
    bool mode7(const Snapshot&,uint64_t)override {
        if(!readied||!fse)throw std::logic_error("mode before READY");
        ++mutations;
        current.mode=7;
        if(fault=="set-mode-fail")return false;
        if(fault=="set-mode-readback")current.bpc=10;
        return true;
    }
    unsigned gates=0;
    bool mode7_ok(const Snapshot&)override{if(++gates==2&&fault=="late-mode-recheck")clock+=15001;return current.mode==7&&current.format==0&&current.bpc==8&&current.range==0;}
    bool play(uint64_t)override {
        if(!mode7_ok(base)||!child||!fse)throw std::logic_error("PLAY without qualified mode");
        played=true;
        return fault!="play-send";
    }
    Read wait_present(const Snapshot&,uint64_t deadline)override {
        if(fault=="present-timeout"){clock=deadline;return Read::timeout;}
        if(fault=="lost-mode"){current.mode=0;return Read::transport_invalid;}
        return Read::ok;
    }
    Read wait_end(const Snapshot&,uint64_t deadline)override {
        if(fault=="hang"||fault=="timeout"){clock=deadline;return Read::timeout;}
        if(fault=="crash-playing"){child=false;fse=false;return Read::exited;}
        if(fault=="hotplug-playing"){current.identity="different-target";return Read::changed_identity;}
        if(fault=="transport-lost"){current.mode=0;return Read::transport_invalid;}
        return Read::ok;
    }
    bool stop_and_join(uint64_t)override {
        stop=true;
        if(fault=="child-wont-exit")return false;
        child=false;fse=false;return true;
    }
    bool restore(const Snapshot&s,uint64_t)override {
        if(child||fse||!same(s))throw std::logic_error("unsafe restore");
        ++mutations;restore_called=true;++restore_calls;
        if(fault=="off-success-still-mode7") { if(current.mode!=7)throw std::logic_error("expected mode7"); /* OFF success but GET remains7 */ return false; }
        if(fault=="identity-during-restore"){current.identity="different-target";return false;}
        if(fault=="restore-fail")return false;
        current=s;if(fault=="restore-drift"||fault=="external-competition")current.range=5;return true;
    }
    bool exact(const Snapshot&s)override{
        return same(s)&&unchanged_timing(s)&&current.hdr==s.hdr&&current.mode==s.mode&&current.range==s.range&&current.bpc==s.bpc&&current.format==s.format;
    }
};
int main(){
    struct Case {const char* name;bool played,present,restored,attempted;};
    const Case cases[]={
        {"nominal",1,1,1,1},{"snapshot",0,0,0,0},{"prepare-fail",0,0,1,1},{"prepare-wrong-timing",0,0,0,0},{"late-mode-recheck",0,0,1,1},
        {"spawn-uncertain",0,0,1,1},{"ready-deadline",0,0,1,1},{"crash-before-ready",0,0,1,1},
        {"bad-nonce",0,0,1,1},{"hotplug-ready",0,0,0,0},{"set-mode-fail",0,0,1,1},
        {"set-mode-readback",0,0,1,1},{"play-send",0,0,1,1},{"present-timeout",1,0,1,1},{"lost-mode",1,0,1,1},
        {"hang",1,1,1,1},{"timeout",1,1,1,1},{"crash-playing",1,1,1,1},
        {"hotplug-playing",1,1,0,0},{"transport-lost",1,1,1,1},
        {"child-wont-exit",1,1,0,0},{"restore-fail",1,1,0,1},{"restore-drift",1,1,0,1},
        {"off-success-still-mode7",1,1,0,1},{"identity-during-restore",1,1,0,1},{"external-competition",1,1,0,1}
    };
    int n=0;for(const auto& c:cases) {
        Mock m(c.name);auto r=run(m,15000);
        if(r.played!=c.played||r.first_present!=c.present||r.restored!=c.restored||r.restore_attempted!=c.attempted||
           (r.restored&&!m.exact(m.base))|| (r.state==State::done)!=c.restored ||
           (r.restored && (m.child||m.fse))||m.restore_calls>1||
           (m.fault=="off-success-still-mode7"&&m.windows_hdr_fallbacks!=0)){std::cerr<<"FAIL "<<c.name<<" "<<r.status<<"\n";return 1;}
        std::cout<<"PASS "<<c.name<<" "<<r.status<<"\n";n++;
    }
    {Mock m("nominal");auto r=run(m,15001);if(m.mutations||r.state!=State::blocked)return 2;n++;}
    std::cout<<n<<" cases passed\n";return 0;
}
