// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-trial-reply-pump.h"
#include <cstdio>
int main(){int n=0;auto ck=[&](bool v){if(!v)throw n+1;++n;};try{
 HANDLE r{},w{};ck(CreatePipe(&r,&w,nullptr,1024));HANDLE e=CreateEventW(nullptr,TRUE,FALSE,nullptr);ck(e!=nullptr);
 p1trial::ReplyPump p;ck(p.open(w,e));ck(!p.open(w,e));ck(p.emit("P1 READY 1\n"));
 char b[32]{};DWORD got{};ck(ReadFile(r,b,31,&got,nullptr)&&std::string(b,got)=="P1 READY 1\n");
 bool over=false;const auto t=GetTickCount64();for(int i=0;i<1000;++i)if(!p.emit(std::string(950,'a'))){over=true;break;}
 ck(over);ck(GetTickCount64()-t<500);ck(WaitForSingleObject(e,500)==WAIT_OBJECT_0);ck(!p.healthy());
 auto end=GetTickCount64();p.close();ck(GetTickCount64()-end<300);ck(!p.emit("x"));CloseHandle(r);CloseHandle(w);CloseHandle(e);
 ck(CreatePipe(&r,&w,nullptr,1024));e=CreateEventW(nullptr,TRUE,FALSE,nullptr);ck(e!=nullptr);
 p1trial::ReplyPump broken;ck(broken.open(w,e));CloseHandle(r);ck(broken.emit("ack\n"));ck(WaitForSingleObject(e,1000)==WAIT_OBJECT_0);ck(!broken.healthy());
 broken.close();CloseHandle(w);CloseHandle(e);printf("P1 actual local control-pipe reply: %d assertions; pressure/disconnect signal fault; physical=0\n",n);return 0;
 }catch(int k){fprintf(stderr,"reply test failed %d\n",k);return 1;}}
