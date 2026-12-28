// TV-led P1 control, version 1. Owner-event-loop only. No HDMI or process APIs.
#pragma once
#include <cstdint>
#include <functional>
#include <utility>
#include <string>
#include <string_view>
#include <array>
#include <charconv>
#include <system_error>
namespace tvled_p1 {
enum class End { user, fullscreen_exit, focus_loss, eof, pipe_closed, backend, protocol, timeout };
enum class Track { video, audio };
enum class State { idle, playing, paused, seeking, restoring, closed };
struct Effects {
    // True means that BOTH media clocks have reached the requested state.
    virtual bool pause(bool on) noexcept = 0;
    // Stop accepting old output, flush queues and issue async seek. May not
    // re-enter Session here. Owner later calls seek_ready on its event loop.
    // For a seek initiated while paused, allow an explicit user RESUME to
    // prime the NEW audio generation without unmuting or presenting old data.
    // A backend that cannot safely prime must return false. No fake success.
    virtual bool prime_seek_resume(uint32_t /*epoch*/) noexcept {return false;}
    virtual bool seek(uint32_t epoch, int64_t target_us, bool stay_paused) noexcept = 0;
    // Stop presentation and submit a recovery request to the existing guard.
    // Never terminate the recovery owner or wait for physical unplug/replug here.
    virtual void request_restore(End why) noexcept = 0;
    virtual ~Effects() = default;
};
using Emit = std::function<void(std::string)>;
class Session final {
    Effects& fx_; Emit emit_; State s_ = State::idle;
    uint32_t epoch_ = 1, seq_ = 0, seek_id_ = 0, resume_id_ = 0;
    int64_t target_ = 0, duration_; bool video_ready_ = false, primed_ = false, was_paused_ = false, audio_required_, video_eof_ = false, audio_eof_ = false;
    std::string buffer_;
    static constexpr uint32_t max_id = 2147483647;
    static bool number(std::string_view t, int64_t& v) {
        if(t.empty() || t.size()>16 || (t.size()>1 && t.front()=='0') || t.front()<'0' || t.front()>'9') return false;
        auto r = std::from_chars(t.data(), t.data()+t.size(),v);
        return r.ec==std::errc{} && r.ptr==t.data()+t.size() && v>=0;
    }
    void ack(uint32_t id, const char* token) { emit_("A "+std::to_string(id)+" "+std::to_string(epoch_)+" "+token+"\n"); }
    void maybe_prime(){
        if(video_ready_ && audio_required_ && resume_id_ && !primed_){
            primed_=true; if(!fx_.prime_seek_resume(epoch_))end(End::backend);
        }
    }
    void line(std::string_view l) {
        std::array<std::string_view,5> f{};
        for(size_t i=0;i<4;++i) {
            auto p=l.find(' '); if(p==std::string_view::npos){ end(End::protocol);return; }
            f[i]=l.substr(0,p); l.remove_prefix(p+1);
        }
        f[4]=l; int64_t id, ep, arg;
        if(f[0]!="C" || !number(f[1],id) || !number(f[2],ep) || !number(f[4],arg) ||
           id!=int64_t(seq_)+1 || id>max_id || ep<1 || ep>max_id) { end(End::protocol);return; }
        seq_=uint32_t(id);
        // STOP is epoch-independent: a seek and a user exit can cross on the pipe.
        if(f[3]=="STOP" && arg==0){ end(End::user);return; }
        if(ep==epoch_ && s_==State::seeking && was_paused_ && !resume_id_ && f[3]=="RESUME" && arg==0){
            resume_id_=seq_; maybe_prime();return;
        }
        if(ep!=epoch_ || s_==State::seeking){end(End::protocol);return;}
        if((f[3]=="PAUSE" || f[3]=="RESUME") && arg==0){
            bool on = f[3]=="PAUSE";
            if((s_==State::paused)!=on && !fx_.pause(on)){end(End::backend);return;}
            s_=on?State::paused:State::playing; ack(seq_,on?"PAUSED":"PLAYING");return;
        }
        if(f[3]=="SEEK" && duration_>0 && arg<duration_ && epoch_<max_id){
            video_eof_=false; audio_eof_=false; was_paused_=s_==State::paused; s_=State::seeking; target_=arg; seek_id_=seq_; ++epoch_;resume_id_=0;video_ready_=false;primed_=false;
            if(!fx_.seek(epoch_,arg,was_paused_)) end(End::backend);
            else if(was_paused_) emit_("P1 SEEK_PENDING "+std::to_string(seek_id_)+" "+std::to_string(epoch_)+"\n");
            return;
        }
        end(End::protocol);
    }
public:
    // Existing per-session guard owns original display state and the recovery
    // lease. A dedicated P1 pipe is mandatory; V9's unversioned pipe is STOP only.
    Session(Effects& f, Emit out, int64_t duration_us, bool audio_required=true):fx_(f),emit_(std::move(out)),duration_(duration_us),audio_required_(audio_required){}
    Session(const Session&)=delete; Session& operator=(const Session&)=delete;
    State state()const noexcept{return s_;}
    bool awaiting_seek_resume()const noexcept{return s_==State::seeking && was_paused_ && !resume_id_;}
    uint32_t epoch()const noexcept{return epoch_;}
    // Only call after the host actually verifies guard admission and clean fullscreen.
    // An unsuccessful attempt has acquired no output; caller still owns guard cleanup.
    bool attach(bool guard_live, bool clean_fullscreen) {
        if(s_!=State::idle || !guard_live || !clean_fullscreen) return false;
        s_=State::playing; emit_("P1 READY 1\n"); return true;
    }
    void feed(std::string_view data) {
        for(char c:data){
            if(s_==State::closed || s_==State::restoring || s_==State::idle) return;
            if(c=='\n'){line(buffer_);buffer_.clear();}
            else if(c<' ' || c>'~' || buffer_.size()>=96){end(End::protocol);return;}
            else buffer_.push_back(c);
        }
    }
    // Caller resolves per-generation BL/EL+RPU pairing AND audio readiness
    // from actual pipeline state. Never ACK just because a seek was accepted.
    void seek_ready(uint32_t generation, int64_t reached_us, bool video_synced, bool audio_synced) {
        if(s_!=State::seeking || generation!=epoch_) return;
        if(reached_us<target_ || !video_synced) return;
        video_ready_=true;
        if(audio_required_ && !audio_synced){maybe_prime();return;}
        s_=was_paused_?State::paused:State::playing;
        ack(seek_id_,was_paused_?"PAUSED":"PLAYING");
        if(resume_id_){
            if(!fx_.pause(false)){end(End::backend);return;}
            s_=State::playing;ack(resume_id_,"PLAYING");resume_id_=0;
        }
    }
    // Only the current generation can finish the film. A drained BL pair does
    // not end an audio tail. Audio-less sources are declared at construction.
    void track_drained(uint32_t generation, Track track) {
        if(generation!=epoch_ || (s_!=State::playing && s_!=State::paused && s_!=State::seeking)) return;
        if(track==Track::video)video_eof_=true;else audio_eof_=true;
        if(video_eof_ && (!audio_required_ || audio_eof_))end(End::eof);
    }
    bool may_present(uint32_t generation)const noexcept{return s_==State::playing && generation==epoch_;}
    // Render owner reports actual focus/coverage loss (not Flutter losing focus
    // to its own fullscreen child), authenticated media EOF, or IPC EOF/timeout.
    void end(End why){
        if(s_==State::idle || s_==State::restoring || s_==State::closed) return;
        s_=State::restoring;
        fx_.request_restore(why);
        emit_("P1 STOPPING\n");
    }
    // Only accept the guard's authoritative software receipt. No implication
    // that the physical display is restored; caller must ask a human for that.
    void restore_receipt(bool exact){
        if(s_!=State::restoring)return;
        s_=State::closed;emit_(exact?"P1 END EXACT\n":"P1 END UNKNOWN\n");
    }
};
} // namespace tvled_p1
