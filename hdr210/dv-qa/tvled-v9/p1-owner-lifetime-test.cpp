// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-owner-lifetime.h"
#include <string>
#include <cstdio>
struct M {volatile LONG fault,dtor;};
struct Dummy {M* m;explicit Dummy(M* x):m(x){} ~Dummy(){InterlockedIncrement(&m->dtor);}};
struct Throws{explicit Throws(M* m){if(!m->fault)throw 5;}};
static int child(wchar_t* mode,wchar_t* maparg,wchar_t* eventarg){
 auto cv=[](wchar_t*s){return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(_wcstoui64(s,nullptr,10)));};
 HANDLE map=cv(maparg),event=cv(eventarg);M* m=(M*)MapViewOfFile(map,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(M));if(!m)return 97;
 p1owner::EmergencyChannel ec{&m->fault,event,GetCurrentProcessId()};
 if(!wcscmp(mode,L"unused")){p1owner::Contained<Dummy> x(ec);return 0;}
 if(!wcscmp(mode,L"wrong-owner")){ec.dedicated_pid=0;p1owner::Contained<Dummy>x(ec);return x.create(m)?99:0;}
 if(!wcscmp(mode,L"constructor")){p1owner::Contained<Throws>x(ec);try{x.create(m);}catch(...){return 0;}return 98;}
 {p1owner::Contained<Dummy>x(ec);if(!x.create(m)||x.create(m))return 96;
 if(!wcscmp(mode,L"unwind"))return 95;
 if(!wcscmp(mode,L"no-claim"))ec.abandon(p1owner::Unknown::failed_claim);
 bool b=x.destroy_verified([&]{return wcscmp(mode,L"target")!=0;},[&]{return wcscmp(mode,L"missing")!=0;});
 if(!b||x.destroy_verified([]{return true;},[]{return true;}))return 94;}
 return 0;
}
struct Case{const wchar_t* mode;DWORD rc;LONG fault,dtor;};
int wmain(int argc,wchar_t**v){
 if(argc==5&&!wcscmp(v[1],L"--self-contained-child"))return child(v[2],v[3],v[4]);
 if(argc!=2||wcscmp(v[1],L"--offscreen-lifecycle"))return 64;
 Case cases[]={{L"unused",0,0,0},{L"wrong-owner",0,0,0},{L"exact",0,0,1},{L"unwind",216,1,0},{L"constructor",216,1,0},{L"target",216,2,0},{L"missing",216,4,0},{L"no-claim",216,3,0}};
 wchar_t exe[32768];if(!GetModuleFileNameW(nullptr,exe,32768))return 91;int n=0;
 for(auto c:cases){
 SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
 HANDLE m=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(M),nullptr),e=CreateEventW(&sa,TRUE,FALSE,nullptr);
 if(!m||!e)return 92;
 M* state=(M*)MapViewOfFile(m,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(M));if(!state)return 93;
 SIZE_T size=0;InitializeProcThreadAttributeList(nullptr,1,0,&size);auto* list=(LPPROC_THREAD_ATTRIBUTE_LIST)HeapAlloc(GetProcessHeap(),0,size);
 HANDLE inherited[]={m,e};
 if(!list||!InitializeProcThreadAttributeList(list,1,0,&size)||!UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,inherited,sizeof(inherited),nullptr,nullptr))return 94;
 STARTUPINFOEXW si{};si.StartupInfo.cb=sizeof(si);si.lpAttributeList=list;PROCESS_INFORMATION pi{};
 std::wstring args=L"\""+std::wstring(exe)+L"\" --self-contained-child "+c.mode+L" "+std::to_wstring((uintptr_t)m)+L" "+std::to_wstring((uintptr_t)e);
 BOOL ok=CreateProcessW(exe,args.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,nullptr,&si.StartupInfo,&pi);
 DeleteProcThreadAttributeList(list);HeapFree(GetProcessHeap(),0,list);if(!ok)return 95;
 if(WaitForSingleObject(pi.hProcess,5000)!=WAIT_OBJECT_0)return 96;
 DWORD rc=0;GetExitCodeProcess(pi.hProcess,&rc);bool signal=WaitForSingleObject(e,0)==WAIT_OBJECT_0;
 if(rc!=c.rc||state->fault!=c.fault||state->dtor!=c.dtor||signal!=(c.fault!=0)){printf("case %ls mismatch rc=%lu fault=%ld dtor=%ld signal=%d\n",c.mode,rc,state->fault,state->dtor,(int)signal);return 97;}
 ++n;CloseHandle(pi.hThread);CloseHandle(pi.hProcess);UnmapViewOfFile(state);CloseHandle(m);CloseHandle(e);
 }printf("PASS dedicated_children=%d unknown_teardowns_without_destructor=5 exact_teardown=1 physical=0\n",n);return 0;
}

