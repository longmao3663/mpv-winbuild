// SPDX-License-Identifier: GPL-2.0-or-later
// V8 foundation is an offline executable. This translation unit never includes
// the legacy V7.7 native driver/owner/sentinel code, even with an old build flag.
#include "tvled-v8-recovery-mock.h"
#include "tvled-p62-mock.h"
#include <iostream>
#include <cstring>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
int main(int argc,char**argv) {
    if(argc==2&&!std::strcmp(argv[1],"--v8-status-json")){
        std::puts("{\"version\":8,\"phase\":\"foundation\",\"physical_output_enabled\":false,\"writes_display\":false}");
        return 0;
    }
    const bool recovery=argc==2&&!std::strcmp(argv[1],"--v8-recovery-replay");
    const bool timing=argc==2&&!std::strcmp(argv[1],"--v8-p6-timing-replay");
    const bool joined=argc==2&&!std::strcmp(argv[1],"--v8-p61-session-replay");
    const bool backend=argc==2&&!std::strcmp(argv[1],"--v8-p62-backend-replay");
    if(recovery||timing||joined||backend){
        #ifdef _WIN32
        if(_setmode(_fileno(stdin),_O_BINARY)==-1)return 2;
#endif
        char example[64]{}; unsigned used=0; bool terminated=false,cr=false,invalid=false;
        // Bounded, single ASCII token followed by an optional final newline. Reject
        // trailing data or embedded NUL instead of silently truncating a fixture name.
        for(int ch; (ch=std::cin.get())!=std::char_traits<char>::eof();) {
            if(terminated){invalid=true;break;}
            if(cr&&ch!='\n'){invalid=true;break;}
            if(ch=='\r'){cr=true;continue;}
            if(ch=='\n'){cr=false;terminated=true;continue;}
            if(!((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='-') || used>=sizeof(example)-1){invalid=true;break;}
            example[used++]=char(ch);
        }
        if(invalid||cr||std::cin.bad()||!used||!(backend ? tvled_v8::p62::scenario(example,true) :
            joined ? tvled_v8::p61::scenario(example,true) :
            recovery ? tvled_v8::mock::scenario(example,true) : tvled_v8::p6::mock::scenario(example,true))){
            std::fputs("Expected one supported synthetic fixture name; no display change.\n",stderr);
            return 2;
        }
        return 0;
    }
    std::fputs("V8 software foundation: real HDMI and all former driver/launcher arguments disabled.\n",stderr);
    return 64;
}
