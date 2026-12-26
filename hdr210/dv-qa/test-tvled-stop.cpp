#include "tvled-stop-contract.h"
#include <cstdio>
using namespace tvled_stop;
int main(){
    const std::string n="abcd",stop="STOP_REQUIRED "+n+" NORMAL",done="EXIT "+n;
    {Handshake h;if(!h.receive(stop,n)||h.receive(stop,n)||h.exit_line(done,n)||!h.confirm(true)||h.confirm(true))return 1;
     h.sent(true);if(!h.exit_line(done,n)||h.exit_line(done,n))return 2;}
    {Handshake h;if(!h.receive(stop,n)||h.confirm(false)||h.confirm(true))return 3;
     h.sent(true);if(h.exit_line(done,n))return 4;} // MODE_OFF accepted but readback still mode7
    {Handshake h;if(h.receive("STOP_REQUIRED wrong NORMAL",n)||h.receive(stop+" extra",n)||
        h.receive("STOP_REQUIRED abcd arbitrary",n)||h.confirm(true)||h.exit_line(done,n))return 5;}
    {Handshake h;if(!h.receive(stop,n)||!h.confirm(true))return 6;h.sent(false);if(h.exit_line(done,n))return 7;}
    {Handshake h;if(!h.receive("STOP_REQUIRED abcd DEVICE_REMOVED",n)||!h.confirm(true))return 8;h.sent(true);
        if(h.exit_line("EXIT wrong",n)||!h.exit_line(done,n)||h.reason!="DEVICE_REMOVED")return 9;}
    {Handshake h;if(!h.receive("STOP_REQUIRED abcd USER_STOP",n)||!h.confirm(true))return 10;h.sent(true);
        if(h.abort_line("ERROR other RENDER_OR_ADMISSION",n)||!h.abort_line("ERROR abcd RENDER_OR_ADMISSION",n)||
           h.abort_line("ERROR abcd RENDER_OR_ADMISSION",n)||h.exit_line(done,n))return 11;}
    {Handshake h;if(!h.receive(stop,n)||!h.confirm(true))return 12;h.sent(true);
        if(h.abort_line("ERROR abcd RENDER_OR_ADMISSION",n))return 13;}
    puts("7 shutdown contract cases / duplicate, false GET, invalid nonce, dropped ACK and fault reason rejected");return 0;
}
