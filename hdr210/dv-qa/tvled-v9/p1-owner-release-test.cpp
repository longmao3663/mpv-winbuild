// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-owner-release.h"
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdio>
struct Sim {
 std::vector<int> calls; bool claim=true,same=true,attempted=true; int deny=0,change=0,throw_on=0,op_fail=0;
 void log(int code){calls.push_back(code);if(code==throw_on)throw std::runtime_error("test");}
 void fence(){log(1);} void request_audio_stop(){log(2);}
 bool same_owner_claim(){log(3);return claim;}
 bool still_same_owner_target(){return same && (int)calls.size()!=change;}
 bool record_before(p1release::Step s){int code=10+(int)s;log(code);return code!=deny;}
 void set_inactive(){log(30);}
 bool mark_original_color_once(){log(31);return op_fail!=31;}
 bool enter_attempted_with_swapchain(){return attempted;}
 void original_leave_present(){log(32);}
 void original_reset(){log(33);}
 bool original_hdr_restore_same_owner(){log(34);return op_fail!=34;}
 bool rebind_after_restore(){log(35);return op_fail!=35;}
 bool complete_matches_origin(){log(36);return op_fail!=36;}
 bool fixed_drs_readback(){log(37);return op_fail!=37;}
};
int main(){
 int n=0; auto check=[&](bool v){++n;if(!v)throw n;};
 using namespace p1release;
 try{
 const std::vector<int> expected{1,2,3,13,30,14,31,15,32,16,33,17,34,18,35,19,36,20,37};
 {Sim s;Once o;check(o.run(s)==Result::owner_readback_matches);check(s.calls==expected);check(o.run(s)==Result::unknown);check(s.calls==expected);}
 {Sim s;Once o;s.claim=false;check(o.run(s)==Result::unknown);check(s.calls==std::vector<int>{1,2,3});}
 {Sim s;Once o;s.same=false;check(o.run(s)==Result::unknown);check(s.calls==std::vector<int>{1,2,3});}
 {Sim s;s.attempted=false;Once o;check(o.run(s)==Result::owner_readback_matches);
  auto v=expected;v.erase(v.begin()+7,v.begin()+9);check(s.calls==v);}
 for(int at=13;at<=20;++at){Sim s;s.deny=at;Once o;check(o.run(s)==Result::unknown);check(s.calls.back()==at);}
 for(int k:expected){Sim s;s.throw_on=k;Once o;check(o.run(s)==Result::unknown);check(s.calls.back()==k);}
 for(int k:{31,34,35,36,37}){Sim s;s.op_fail=k;Once o;check(o.run(s)==Result::unknown);check(s.calls.back()==k);}
 for(int i=3;i<18;i+=2){Sim s;s.change=i;Once o;check(o.run(s)==Result::unknown);check((int)s.calls.size()==i);}
 printf("pass=%d same_owner_only=1 original_sequence_checked=1 hardware_setters=0 physical_picture_confirmed=0\n",n);return 0;
 }catch(...){std::fprintf(stderr,"failed assertion %d\n",n);return 1;}
}
