// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-app-trial-launch.h"
#include <iostream>
#include <cstring>
using namespace p1app;
static int count=0;
#define REQUIRE(x) do{++count;if(!(x)){std::cerr<<__LINE__<<":"<<#x<<"\n";return 1;}}while(0)
static TrustedPins fixture_trust(){
 // Same QA-only executable on both sides. No real candidate/driver/display.
 auto file=process_path(GetCurrentProcess());Handle image(CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 Digest d{};if(!image.ok()||!hash_locked(image.h,d))return {};
 TrustedPins t;t.app=t.candidate=d;t.cohort.fill(9);t.app_path=t.candidate_path=file;t.leaf="p1-hdmi-"+std::string(32,'1');return t;
}
static Plan fixture_plan(const TrustedPins&t){
 Plan p;identity(GetCurrentProcess(),p.app_pid,p.app_birth,p.app_session);
 p.run=1;p.issued_ms=GetTickCount64();p.expires_ms=p.issued_ms+8000;
 p.nonce.fill(0x11);p.first_challenge.fill(0x22);p.fresh_challenge.fill(0x33);
 p.app_image=t.app;p.candidate_image=t.candidate;p.cohort=t.cohort;
 p.target.fill(4);p.baseline.fill(5);p.guardian_report.fill(6);p.native_report.fill(7);
 p.media=*make_media("bd","F:\\Movies","01001");p.media_identity.fill(10);set_text(p.leaf,t.leaf);
 set_text(p.endpoint,"wasapi/{0.0.0.00000000}.{11111111-1111-1111-1111-111111111111}");
 auto ep=get_text(p.endpoint);sha(ep.data(),ep.size(),p.endpoint_hash);seal(p);return p;
}
static int child(int argc,wchar_t**argv){
 if(argc!=8||wcscmp(argv[1],L"--p1-app-trial-inherited-v1"))return 64;
 std::array<HANDLE,6> h{};
 for(size_t i=0;i<6;i++)if(!parse_handle(argv[i+2],h[i]))return 65;
 View ro(MapViewOfFile(h[0],FILE_MAP_READ,0,0,sizeof(Plan)));
 View rw(MapViewOfFile(h[0],FILE_MAP_WRITE,0,0,sizeof(Plan)));
 if(!ro.p||rw.p)return 66;
 Plan p;memcpy(&p,ro.p,sizeof(p));auto t=fixture_trust();
 const auto parent_path=process_path(h[1]);
 if(_wcsicmp(parent_path.c_str(),t.app_path.c_str())){
   const auto basename=parent_path.substr(parent_path.find_last_of(L"\\")+1);
   if(_wcsicmp(basename.c_str(),L"flutter_tester.exe")&&_wcsicmp(basename.c_str(),L"dart.exe"))return 75;
   auto parent_image=lock_image(parent_path,p.app_image);
   if(!parent_image.ok())return 76;
   t.app_path=parent_path;t.app=p.app_image;
 }
 if(!valid(p,GetTickCount64())||!parent_matches(h[1],p,t))return 67;
 // Private mock command/reply only. No actual guardian or GUI use.
 const char ready[]="P1 READY 1\n";
 if(!write_exact(h[3],ready,sizeof(ready)-1))return 68;
 const auto end=GetTickCount64()+4000;bool seen=false;
 while(GetTickCount64()<end&&WaitForSingleObject(h[4],0)==WAIT_TIMEOUT){
   DWORD avail{};if(!peek(h[2],avail))return 69;
   if(!avail){Sleep(2);continue;}
   char buf[97]{};DWORD n{};if(!ReadFile(h[2],buf,std::min<DWORD>(96,avail),&n,nullptr))return 70;
   if(std::string_view(buf,n)!="C 1 1 PAUSE 0\n")return 71;
   const char ack[]="A 1 1 PAUSED\n";if(!write_exact(h[3],ack,sizeof(ack)-1))return 72;seen=true;
 }
 if(!seen||WaitForSingleObject(h[4],0)!=WAIT_OBJECT_0)return 73;
 Status s;s.kind=StatusKind::refused;s.sequence=1;
 s.flags=status_exact|status_owner_exited|status_native_exit|status_journal_retained;
 s.nonce=p.nonce;s.challenge=p.fresh_challenge;s.approval=p.approval;s.cohort=p.cohort;
 s.baseline=p.baseline;s.endpoint_hash=p.endpoint_hash;
 return write_exact(h[5],&s,sizeof(s))?0:74;
}
static std::vector<uint8_t> collect(Launcher& l,unsigned channel,size_t want){
 std::vector<uint8_t> out;const auto end=GetTickCount64()+3000;
 while(out.size()<want&&GetTickCount64()<end){uint8_t b[512];auto n=l.read(channel,b,sizeof(b));if(n<0)break;
 if(n)out.insert(out.end(),b,b+n);else Sleep(2);}
 return out;
}
int wmain(int argc,wchar_t**argv){
 if(argc>1)return child(argc,argv);
 const auto trust=fixture_trust();REQUIRE(trust.valid());auto p=fixture_plan(trust);REQUIRE(valid(p,GetTickCount64()));
 {auto bad=p;bad.app_pid++;seal(bad);Launcher l;REQUIRE(!l.prepare(bad,trust));}
 {auto bad=p;bad.guardian_report=bad.native_report;seal(bad);REQUIRE(!valid(bad,GetTickCount64()));}
 {auto bad=p;bad.start_us=1;seal(bad);REQUIRE(!valid(bad,GetTickCount64()));}
 {auto bad=p;bad.expires_ms=bad.issued_ms;seal(bad);REQUIRE(!valid(bad,GetTickCount64()));}
 {auto bad=p;bad.baseline[0]^=1;REQUIRE(!valid(bad,GetTickCount64()));}
 {auto bad=trust;bad.candidate[0]^=1;Launcher l;REQUIRE(!l.prepare(p,bad));}
 {auto bad=trust;bad.app_path+=L".invalid";Launcher l;REQUIRE(!l.prepare(p,bad));}
 {Launcher l;TrustedPins none;REQUIRE(!l.prepare(p,none));}
 SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
 Handle leak_read,leak_write;REQUIRE(CreatePipe(&leak_read.h,&leak_write.h,&sa,0));
 // An unrelated inheritable object must not leak to the child.
 Launcher l;REQUIRE(l.prepare(p,trust));REQUIRE(l.launch());leak_write.reset();
 const auto ready=collect(l,0,11);REQUIRE(std::string(ready.begin(),ready.end())=="P1 READY 1\n");
 DWORD available=0;REQUIRE(!peek(leak_read.h,available)&&GetLastError()==ERROR_BROKEN_PIPE);
 REQUIRE(l.send("C 1 1 PAUSE 0\n"));const auto ack=collect(l,0,13);
 REQUIRE(std::string(ack.begin(),ack.end())=="A 1 1 PAUSED\n");
 REQUIRE(l.signal_stop());REQUIRE(l.signal_stop());
 auto status=collect(l,1,sizeof(Status));REQUIRE(status.size()==sizeof(Status));Status s;memcpy(&s,status.data(),sizeof(s));
 REQUIRE(status_valid(s,p,0)&&!status_valid(s,p,1)&&s.kind==StatusKind::refused&&s.presented==0);
 {auto stale=s;stale.challenge[0]^=1;REQUIRE(!status_valid(stale,p,0));}
 REQUIRE((s.flags&status_attempted)==0);
 int rc=-1;const auto deadline=GetTickCount64()+1000;while(l.exit_code(rc)==0&&GetTickCount64()<deadline)Sleep(2);
 REQUIRE(l.exit_code(rc)==1&&rc==0);std::cout<<"Outer private handle bridge: "<<count<<" assertions passed (mock; 0 HDMI/AO)\n";return 0;
}
