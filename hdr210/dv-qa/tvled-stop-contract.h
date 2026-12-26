// Fixed child-to-guard shutdown contract. No generic commands or repeat SET.
#pragma once
#include <string>
namespace tvled_stop {
struct Handshake {
    bool received=false,attempted=false,disarmed=false,ack=false,ended=false;
    std::string reason;
    bool receive(const std::string& line,const std::string& nonce){
        if(received||nonce.empty())return false;
        const std::string prefix="STOP_REQUIRED "+nonce+" ";
        if(line.rfind(prefix,0)!=0)return false;
        const std::string r=line.substr(prefix.size());
        const char* allowed[]={"NORMAL","USER_STOP","FULLSCREEN","FOCUS","GEOMETRY","TOPOLOGY","TRANSPORT","OCCLUDED",
            "DEVICE_REMOVED","STALE","FRAME","LEASE","IPC","RENDER"};
        for(const char* item:allowed)if(r==item){received=true;reason=r;return true;}
        return false;
    }
    bool confirm(bool actual_not_mode7){
        if(!received||attempted)return false;
        attempted=true;disarmed=actual_not_mode7;return disarmed;
    }
    void sent(bool actual_sent){if(disarmed&&!ack)ack=actual_sent;}
    bool abort_line(const std::string& l,const std::string& nonce){
        if(!received||!disarmed||!ack||ended||reason=="NORMAL"||
           l!="ERROR "+nonce+" RENDER_OR_ADMISSION")return false;
        ended=true;return true;
    }
    bool exit_line(const std::string& l,const std::string& nonce){
        if(!received||!disarmed||!ack||ended||l!="EXIT "+nonce)return false;
        ended=true;return true;
    }
};
}
