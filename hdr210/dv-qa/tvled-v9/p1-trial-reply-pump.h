// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <atomic>
#include <deque>
#include <mutex>
#include <memory>
#include <string>
namespace p1trial {
// Producer never waits for the UI to read. Renderer/restore must not do a
// blocking WriteFile while holding the only original HDMI owner context.
class ReplyPump final {
 struct State{
  HANDLE pipe{},fault{},wake{};std::mutex lock;std::deque<std::string> q;
  std::atomic<uint64_t> write_since{};std::atomic<bool> ended{},failed{};
  ~State(){if(pipe)CloseHandle(pipe);if(fault)CloseHandle(fault);if(wake)CloseHandle(wake);}
  void fail(){if(!failed.exchange(true)&&fault)SetEvent(fault);}
 };
 std::shared_ptr<State> s;HANDLE thread{};
 static bool dup(HANDLE h,HANDLE& out,DWORD access){
  return h&&h!=INVALID_HANDLE_VALUE&&DuplicateHandle(GetCurrentProcess(),h,GetCurrentProcess(),&out,access,FALSE,0);
 }
 static DWORD WINAPI worker(void* arg)noexcept{
  std::unique_ptr<std::shared_ptr<State>> argptr(static_cast<std::shared_ptr<State>*>(arg));auto p=*argptr;
  try{while(!p->ended&&!p->failed){
   std::string m;{std::lock_guard l(p->lock);if(!p->q.empty()){m=std::move(p->q.front());p->q.pop_front();}}
   if(m.empty()){if(WaitForSingleObject(p->wake,100)==WAIT_FAILED){p->fail();break;}continue;}
   p->write_since=GetTickCount64();DWORD n{};
   const bool ok=WriteFile(p->pipe,m.data(),DWORD(m.size()),&n,nullptr)&&n==m.size();p->write_since=0;
   if(!ok&&!p->ended){p->fail();break;}
  }}catch(...){p->fail();}return 0;
 }
public:
 ReplyPump()=default;ReplyPump(const ReplyPump&)=delete;ReplyPump& operator=(const ReplyPump&)=delete;
 ~ReplyPump(){close();}
 bool open(HANDLE pipe,HANDLE fault)noexcept{try{
  if(s||!pipe||GetFileType(pipe)!=FILE_TYPE_PIPE)return false;auto p=std::make_shared<State>();
  if(!dup(pipe,p->pipe,GENERIC_WRITE)||!dup(fault,p->fault,EVENT_MODIFY_STATE))return false;
  p->wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!p->wake)return false;
  auto arg=std::make_unique<std::shared_ptr<State>>(p);thread=CreateThread(nullptr,0,&worker,arg.get(),0,nullptr);
  if(!thread)return false;arg.release();s=std::move(p);return true;
 }catch(...){return false;}}
 bool healthy()noexcept{
  if(!s||s->ended||s->failed)return false;const auto t=s->write_since.load(),n=GetTickCount64();
  if(t&&n>=t&&n-t>300){s->fail();return false;}return true;
 }
 bool emit(std::string m)noexcept{try{
  if(!healthy()||m.empty()||m.size()>1024)return false;
  {std::lock_guard l(s->lock);if(s->q.size()>=32){s->fail();return false;}s->q.emplace_back(std::move(m));}
  if(!SetEvent(s->wake)){s->fail();return false;}return true;
 }catch(...){if(s)s->fail();return false;}}
 void close()noexcept{
  if(!s)return;s->ended=true;SetEvent(s->wake);
  // The worker owns copies, never stack references. If a driver misbehaves it
  // may outlive this object; it cannot delay recovery, issue SET or use freed data.
  if(thread){CancelSynchronousIo(thread);CancelIoEx(s->pipe,nullptr);WaitForSingleObject(thread,40);CloseHandle(thread);thread=nullptr;}
  s.reset();
 }
};
}
