// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-joint-film.h"
#include "p1-supervisor-lease.h"
#include "p1-control-pipe.h"
#include "movie-bridge.h"
namespace p1film {
// Adapter binds the actual Kodi controller/device retained by ORIGINAL realOwner,
// not an independent fullscreen window or another/DWM swapchain.
// No enabled physical dispatcher exists. kWiredNativeTransport becomes true
// only by a reviewed source change after private per-process signed receipts,
// native watchdog + durable recovery have been implemented and tested together.
inline constexpr bool kWiredNativeTransport=false;
template<class Output,class Resources>
class KodiOwnerHost final : public Host {
    using Stop=tvled_p1::supervision::Stop;
    using Lease=tvled_p1::supervision::Lease;
    using Actor=tvled_p1::supervision::Actor;
    using Digest=tvled_p1::supervision::Digest;
    Output& out;Resources& res;Lease& lease;const Actor bound;const Digest target_digest;
    HANDLE stop,commands;std::function<bool()> coverage;std::function<void()> events;
    ctrl::Emit emit;std::function<void(Stop)> notify_supervisor;
    static Stop map(ctrl::End e)noexcept{
        switch(e){case ctrl::End::focus_loss:return Stop::focus;
          case ctrl::End::fullscreen_exit:return Stop::fullscreen_exit;
          case ctrl::End::pipe_closed:return Stop::pipe_closed;
          case ctrl::End::timeout:return Stop::expired;case ctrl::End::protocol:return Stop::protocol;
          case ctrl::End::backend:return Stop::backend;case ctrl::End::eof:return Stop::eof;default:return Stop::user;}
    }
public:
    KodiOwnerHost(Output& o,Resources& r,Lease& l,const Actor& id,const Digest& td,
                  HANDLE urgent,HANDLE control_pipe,std::function<bool()> clean,std::function<void()> pump_window,
                  ctrl::Emit to_ui,std::function<void(Stop)> notify)
        :out(o),res(r),lease(l),bound(id),target_digest(td),stop(urgent),commands(control_pipe),
         coverage(std::move(clean)),events(std::move(pump_window)),emit(std::move(to_ui)),notify_supervisor(std::move(notify)){}
    Target target()const noexcept override{return Target::physical;}
    bool cancelled()const noexcept override{
        if(!kWiredNativeTransport||!Lease::physical_authority||!stop||stop==INVALID_HANDLE_VALUE)return true;
        return WaitForSingleObject(stop,0)!=WAIT_TIMEOUT||
            !lease.current_public_state(GetTickCount64(),bound,target_digest).admitted;
    }
    bool admitted()const noexcept override{
        if(cancelled())return false;
        try{return bool(coverage)&&coverage();}catch(...){return false;}
    }
    void pump(ctrl::Session& c)override{
        if(cancelled()){c.end(ctrl::End::user);return;}
        if(events)events();
        if(!admitted()){c.end(ctrl::End::focus_loss);return;}
        ctrl::poll_pipe(c,commands);
    }
    bool publish(ID3D11Texture2D* t,unsigned epoch,int64_t)override{
        if(!epoch||!admitted()||!v9movie::valid_target(res.GetD3DDevice(),t))return false;
        return v9movie::present_admitted(out,res,t,[this]{return admitted();});
    }
    void receipt(std::string s)override{if(emit)emit(std::move(s));}
    void post_restore(ctrl::End why)noexcept override{
        auto reason=map(why);lease.urgent_stop(reason,GetTickCount64());
        try{if(notify_supervisor)notify_supervisor(reason);}catch(...){}
    }
};
} // namespace p1film
