// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-app-trial-wire.h"
#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <memory>
namespace p1app {
// Local GUI process endpoint. Only inherited allowlisted handles reach the
// guardian. No named/public IPC, shell, env consent, or ordinary stdin flag.
class Launcher{
 Plan plan_{};TrustedPins pins_{};
 Handle app_lock_,candidate_lock_,process_,cmd_,reply_,status_,urgent_;
 Handle map_child_,parent_child_,cmd_child_,reply_child_,urgent_child_,status_child_;
 std::thread writer_;
 std::mutex mutex_;std::condition_variable cv_;
 std::deque<std::string> queue_;
 bool closing_=false,launched_=false;
 std::atomic<bool> failed_{false};
 void worker(){
   for(;;){std::string line;
     {std::unique_lock<std::mutex> l(mutex_);cv_.wait(l,[&]{return closing_||!queue_.empty();});
       if(closing_)return;line=std::move(queue_.front());queue_.pop_front();}
     if(!write_exact(cmd_.h,line.data(),DWORD(line.size()))){failed_=true;if(urgent_.ok())SetEvent(urgent_.h);return;}
   }
 }
 void stop_writer()noexcept{
   {std::lock_guard<std::mutex> l(mutex_);closing_=true;queue_.clear();}cv_.notify_all();
   if(writer_.joinable()){
#ifdef _MSC_VER
     while(WaitForSingleObject(writer_.native_handle(),2)==WAIT_TIMEOUT)CancelSynchronousIo(writer_.native_handle());
#else
     // MSVC is the production Windows runner toolchain. Mock builds with
     // win32-thread MinGW also expose HANDLE as native_handle; avoid blocking.
     while(WaitForSingleObject(reinterpret_cast<HANDLE>(writer_.native_handle()),2)==WAIT_TIMEOUT)
       CancelSynchronousIo(reinterpret_cast<HANDLE>(writer_.native_handle()));
#endif
     writer_.join();
   }
   cmd_.reset();
 }
 bool child_end(Handle& original,Handle& child,DWORD rights=0){
   if(!duplicate_inherit(original.h,rights,child))return false;original.reset();return true;
 }
public:
 Launcher()=default;Launcher(const Launcher&)=delete;Launcher& operator=(const Launcher&)=delete;
 ~Launcher(){if(process_.ok()&&WaitForSingleObject(process_.h,0)==WAIT_TIMEOUT)signal_stop();stop_writer();}
 const Plan& plan()const{return plan_;}
 bool prepare(Plan p,const TrustedPins& trust){
   if(map_child_.ok()||launched_||!trust.accepts(p))return false;
   uint64_t pid=0,birth=0,session=0;
   if(!identity(GetCurrentProcess(),pid,birth,session)||p.app_pid!=pid||p.app_birth!=birth||p.app_session!=session||
      _wcsicmp(process_path(GetCurrentProcess()).c_str(),trust.app_path.c_str())||
      !valid(p,GetTickCount64()))return false;
   auto app=lock_image(trust.app_path,p.app_image),candidate=lock_image(trust.candidate_path,p.candidate_image);
   if(!app.ok()||!candidate.ok())return false;
   Handle map(CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,DWORD(sizeof(Plan)),nullptr));
   if(!map.ok())return false;
   {View v(MapViewOfFile(map.h,FILE_MAP_WRITE,0,0,sizeof(Plan)));if(!v.p)return false;memcpy(v.p,&p,sizeof(p));}
   Handle cmd_read,reply_write,status_write;
   urgent_=Handle(CreateEventW(nullptr,TRUE,FALSE,nullptr));
   if(!urgent_.ok()||!pipe_pair(cmd_read,cmd_)||!pipe_pair(reply_,reply_write)||!pipe_pair(status_,status_write)||
      !child_end(map,map_child_,FILE_MAP_READ)||!duplicate_inherit(GetCurrentProcess(),SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,parent_child_)||
      !child_end(cmd_read,cmd_child_)||!child_end(reply_write,reply_child_)||
      !duplicate_inherit(urgent_.h,SYNCHRONIZE,urgent_child_)||!child_end(status_write,status_child_))return false;
   plan_=p;pins_=trust;app_lock_=std::move(app);candidate_lock_=std::move(candidate);return true;
 }
 bool launch(){
   if(launched_||!map_child_.ok()||!valid(plan_,GetTickCount64())||
      WaitForSingleObject(urgent_.h,0)!=WAIT_TIMEOUT)return false;
   launched_=true;
   std::array<HANDLE,6> list{map_child_.h,parent_child_.h,cmd_child_.h,reply_child_.h,urgent_child_.h,status_child_.h};
   SIZE_T n=0;InitializeProcThreadAttributeList(nullptr,1,0,&n);if(!n)return false;
   std::vector<uint8_t> storage(n);auto* attr=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
   if(!InitializeProcThreadAttributeList(attr,1,0,&n))return false;
   struct Clean{LPPROC_THREAD_ATTRIBUTE_LIST a;~Clean(){DeleteProcThreadAttributeList(a);}} clean{attr};
   if(!UpdateProcThreadAttribute(attr,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,list.data(),sizeof(list),nullptr,nullptr))return false;
   std::wstring args=L"\""+pins_.candidate_path+L"\" --p1-app-trial-inherited-v1";
   for(auto h:list)args+=L" "+std::to_wstring(uintptr_t(h));
   // Only known canonical image and fixed binary handle arguments. A child
   // cannot inherit any other handles opened by unrelated app subsystems.
   STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);startup.lpAttributeList=attr;
   PROCESS_INFORMATION info{};
   auto working=pins_.candidate_path.substr(0,pins_.candidate_path.find_last_of(L"\\"));
   // Do not inherit arbitrary plugin paths/environment. Cohort verification
   // must additionally retain locks for all app and candidate dependencies.
   std::wstring env;
   auto push=[&](const wchar_t* key,const std::wstring& value){env+=key;env+=L"=";env+=value;env.push_back(0);};
   wchar_t sys[32768]{};DWORD syslen=GetSystemWindowsDirectoryW(sys,DWORD(std::size(sys)));
   if(!syslen||syslen>=std::size(sys))return false;
   push(L"PATH",std::wstring(sys)+L"\\System32;"+working);
   push(L"SystemRoot",sys);push(L"WINDIR",sys);env.push_back(0);
   const bool ok=CreateProcessW(pins_.candidate_path.c_str(),args.data(),nullptr,nullptr,TRUE,
      EXTENDED_STARTUPINFO_PRESENT|CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT,env.data(),working.c_str(),&startup.StartupInfo,&info);
   map_child_.reset();parent_child_.reset();cmd_child_.reset();reply_child_.reset();urgent_child_.reset();status_child_.reset();
   if(!ok)return false;
   process_=Handle(info.hProcess);Handle initial_thread(info.hThread);
   if(_wcsicmp(process_path(process_.h).c_str(),pins_.candidate_path.c_str())){
      signal_stop();return false; // never kill guardian/child on verification failure
   }
   try{writer_=std::thread([this]{worker();});}catch(...){signal_stop();return false;}
   return true;
 }
 bool signal_stop()noexcept{return urgent_.ok()&&SetEvent(urgent_.h);}
 bool send(std::string_view line){
   if(line.empty()||line.size()>97||line.back()!='\n'||
      line.substr(0,line.size()-1).find_first_not_of(" !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~")!=std::string_view::npos)return false;
   std::lock_guard<std::mutex> l(mutex_);
   if(!launched_||closing_||failed_||queue_.size()>=8)return false;
   queue_.emplace_back(line);cv_.notify_one();return true;
 }
 // Nonblocking read, 0 no data, -1 invalid/closed pipe. App bounds framing.
 int read(unsigned channel,uint8_t* out,unsigned cap){
   HANDLE h=channel==0?reply_.h:channel==1?status_.h:nullptr;
   if(!out||!cap||cap>4096||!h)return -1;DWORD avail=0;
   if(!peek(h,avail))return -1;if(!avail)return 0;DWORD n=0;
   return ReadFile(h,out,std::min<DWORD>(avail,cap),&n,nullptr)?int(n):-1;
 }
 int exit_code(int& rc){
   if(!process_.ok())return -1;auto w=WaitForSingleObject(process_.h,0);if(w==WAIT_TIMEOUT)return 0;
   DWORD v=0;if(w!=WAIT_OBJECT_0||!GetExitCodeProcess(process_.h,&v))return -1;rc=int(v);return 1;
 }
 void close_commands(){signal_stop();stop_writer();}
};
} // p1app
