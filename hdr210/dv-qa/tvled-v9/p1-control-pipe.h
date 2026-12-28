// Dedicated P1 anonymous-pipe reader for the owner polling loop. No setters.
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "p1-control-session.h"
namespace tvled_p1 {
// stdin belongs exclusively to this CONTROL endpoint. Never use the stream15
// production owner's STOP-only stdin or a terminal/file fallback. Handle is
// borrowed, not closed; there is no reader thread to terminate during cleanup.
inline void poll_pipe(Session& session, HANDLE read_only_pipe) {
    if (session.state()==State::closed || session.state()==State::restoring ||
        session.state()==State::idle) return;
    if (!read_only_pipe || read_only_pipe==INVALID_HANDLE_VALUE ||
        GetFileType(read_only_pipe)!=FILE_TYPE_PIPE) {
        session.end(End::pipe_closed);return;
    }
    DWORD available=0;
    if(!PeekNamedPipe(read_only_pipe,nullptr,0,nullptr,&available,nullptr)){
        session.end(End::pipe_closed);return;
    }
    if(!available)return;
    // Single reader required. Never wait for a line/frame or spin indefinitely;
    // process at most 512 bytes before returning to media/control watchdog.
    char bytes[512];DWORD got=0;
    DWORD count=available<sizeof(bytes)?available:static_cast<DWORD>(sizeof(bytes));
    if(!ReadFile(read_only_pipe,bytes,count,&got,nullptr) || got==0){
        session.end(End::pipe_closed);return;
    }
    session.feed({bytes,got});
}
} // namespace tvled_p1
#endif
