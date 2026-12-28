// SPDX-License-Identifier: GPL-2.0-or-later
// Local QA operator handoff only. No signer, issuer, networking, or display API.
// Trust boundary: the local operator/broker owns this QA directory; chat identity
// is an audit reference, not a signature. Never add an automatic permit issuer.
#pragma once
#include "tvled-v8-p6-owner-session.h"
#include <algorithm>
#include <filesystem>
#include <string>
namespace tvled_v8::p6_qa_grant {
namespace ow=tvled_v8::p6_owner_session;
inline bool hex(const std::string&s,size_t n){return s.size()==n&&s.find_first_not_of("0123456789abcdef")==s.npos;}
inline bool request(const std::wstring&s){return s.size()==32&&s.find_first_not_of(L"0123456789abcdef")==s.npos;}
inline uint64_t seconds(){
    FILETIME f{};GetSystemTimeAsFileTime(&f);
    const auto ft=(uint64_t(f.dwHighDateTime)<<32)|f.dwLowDateTime;
    return ft/10000000ULL-11644473600ULL;
}
inline bool fresh(uint64_t issued,uint64_t now){return issued&&issued<=now&&now-issued<60;}
inline bool ordinary(HANDLE h){
    BY_HANDLE_FILE_INFORMATION i{};return GetFileType(h)==FILE_TYPE_DISK&&GetFileInformationByHandle(h,&i)&&
        !(i.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))&&i.nNumberOfLinks==1;
}
inline bool read_small(const std::wstring&path,std::string&out,ow::Handle&held){
    held=ow::Handle(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    LARGE_INTEGER n{};if(!held.ok()||!ordinary(held.h)||!GetFileSizeEx(held.h,&n)||n.QuadPart<1||n.QuadPart>1024)return false;
    out.resize(size_t(n.QuadPart));DWORD got{};return ReadFile(held.h,out.data(),DWORD(out.size()),&got,nullptr)&&got==out.size();
}
inline bool persist_new(const std::wstring&path,const std::string&payload){
    ow::Handle f(CreateFileW(path.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_WRITE_THROUGH,nullptr));
    DWORD n{};return f.ok()&&ordinary(f.h)&&WriteFile(f.h,payload.data(),DWORD(payload.size()),&n,nullptr)&&n==payload.size()&&FlushFileBuffers(f.h);
}
inline std::string machine(){
    char host[MAX_COMPUTERNAME_LENGTH+1]{};DWORD n=sizeof(host);
    return GetComputerNameA(host,&n)&&n?std::string(host,n):std::string();
}
inline std::string ascii_hex(const std::wstring& text){std::string s;for(auto c:text){if(c>127)return {};s.push_back(static_cast<char>(c));}return s;}
inline std::string prefix(const std::wstring&id,const std::string&image,const std::string&roles,const std::string&host,uint64_t session){
    return "P6QA1|sony-snyb905-timing-hdr-sdr-try-revert-original-hdr-once|"+ascii_hex(id)+"|"+
        image+"|"+roles+"|"+host+"|"+std::to_string(session)+"|";
}
inline bool parse(const std::string&data,const std::string&expected,uint64_t now,uint64_t&issued){
    if(data.size()!=expected.size()+11||data.compare(0,expected.size(),expected)||data.back()!='\n')return false;
    uint64_t v{};for(size_t i=expected.size();i<expected.size()+10;++i){char c=data[i];if(c<'0'||c>'9')return false;v=v*10+uint64_t(c-'0');}
    if(!fresh(v,now))return false;issued=v;return true;
}
inline bool take(const std::filesystem::path&dir,const std::wstring&id,const std::string&image,const std::string&roles,
                 const ow::Binding&b,std::string&receipt,bool fixture=false){
    if(!request(id)||!hex(image,64)||!hex(roles,64)||!b.valid()||!(b.owner==ow::current_identity())||
       GetTickCount64()>=b.entry_until)return false;
    const auto host=machine();if(host.empty()||host.find('|')!=host.npos)return false;
    auto stem=dir/((fixture?L"p6-qa-fixture-":L"p6-qa-operator-")+id);
    std::string data;ow::Handle held;uint64_t issued{};
    const auto expected=prefix(id,image,roles,host,b.owner.session);
    if(!read_small(stem.wstring()+L".permit",data,held)||!parse(data,expected,seconds(),issued))return false;
    const auto nonce=ow::hex_nonce(b.nonce),endpoint=ow::hex_digest(b.endpoint);
    const auto content=data+"nonce="+ascii_hex(nonce)+" generation="+std::to_string(b.generation)+
        " owner="+std::to_string(b.owner.pid)+" controller="+std::to_string(b.controller.pid)+" endpoint="+ascii_hex(endpoint)+"\n";
    // Permanent, CREATE_NEW tombstone before the journal consent and any setters:
    // duplicate sessions or a crash after consumption can never retry the grant.
    if(!persist_new(stem.wstring()+L".used",content)||!fresh(issued,seconds())||GetTickCount64()>=b.entry_until)return false;
    receipt=content;return true;
}
}
