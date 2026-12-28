// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-app-trial-wire.h"
#include "p1-trial-supervise.h"
#include <filesystem>
#include <sstream>
#include <set>
#ifdef YU_P1_CB1_MASTER
#include "candidate-pin.h"
#endif
namespace p1releaseauth {
namespace fs=std::filesystem;
using Digest=p1app::Digest;using H=p1app::Handle;
inline constexpr wchar_t qa[]=LR"(D:\tvled-workspace\br_dev_dv\qa\v9-core15)";
inline constexpr wchar_t exe_name[]=L"yu-tvled-p1-trial.exe";
inline constexpr wchar_t mf_name[]=L"p1-release-cohort.manifest";
inline constexpr wchar_t sig_name[]=L"p1-release-cohort.sig";
inline std::string hex(const Digest& d){const char t[]="0123456789abcdef";std::string v;for(auto b:d){v+=t[b>>4];v+=t[b&15];}return v;}
inline bool unhex(std::string_view s,Digest& d){if(s.size()!=64)return false;auto one=[](char c){return c>='0'&&c<='9'?int(c-'0'):c>='a'&&c<='f'?int(c-'a'+10):-1;};
 for(size_t i=0;i<32;i++){auto a=one(s[i*2]),b=one(s[i*2+1]);if(a<0||b<0)return false;d[i]=uint8_t(a*16+b);}return p1app::nz(d);}
inline H read_locked(const fs::path& p,std::vector<uint8_t>& bytes,size_t lim){
 H h(CreateFileW(p.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 LARGE_INTEGER size{};if(!h.ok()||!p1app::canonical_file(h.h,p.wstring())||!GetFileSizeEx(h.h,&size)||size.QuadPart<1||uint64_t(size.QuadPart)>lim)return {};
 bytes.resize(size_t(size.QuadPart));DWORD got=0;if(!ReadFile(h.h,bytes.data(),DWORD(bytes.size()),&got,nullptr)||got!=bytes.size())return {};return h;
}
inline bool standard_verify(const std::array<uint8_t,64>& public_xy,const std::vector<uint8_t>& manifest,const std::vector<uint8_t>& sig){
 if(sig.size()!=64||manifest.empty()||!p1app::nz(public_xy))return false;
 Digest d{};if(!p1app::sha(manifest.data(),manifest.size(),d))return false;
 BCRYPT_ECCKEY_BLOB hdr{BCRYPT_ECDSA_PUBLIC_P256_MAGIC,32};std::array<uint8_t,sizeof hdr+64> blob{};
 memcpy(blob.data(),&hdr,sizeof hdr);memcpy(blob.data()+sizeof hdr,public_xy.data(),64);
 BCRYPT_KEY_HANDLE key{};if(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE,nullptr,BCRYPT_ECCPUBLIC_BLOB,&key,blob.data(),ULONG(blob.size()),0)!=0)return false;
 const auto rc=BCryptVerifySignature(key,nullptr,d.data(),DWORD(d.size()),const_cast<PUCHAR>(sig.data()),DWORD(sig.size()),0);BCryptDestroyKey(key);return rc==0;
}
#if defined(YU_P1_PINNED_RELEASE) && YU_P1_PINNED_RELEASE
#include "p1-trial-p256-public.inc"
#else
inline constexpr std::array<uint8_t,64> release_public_xy{};
#endif
inline bool relative_code(std::string v){
 if(v.empty()||v.size()>512||v.front()=='/'||v.find("..")!=v.npos||v.find("//")!=v.npos)return false;
 for(unsigned char c:v)if(!(c>='a'&&c<='z')&&!(c>='A'&&c<='Z')&&!(c>='0'&&c<='9')&&c!='+'&&c!='-'&&c!='_'&&c!='.'&&c!='/'&&c!=' ')return false;
 std::transform(v.begin(),v.end(),v.begin(),[](char c){return c>='A'&&c<='Z'?char(c-'A'+'a'):c;});
 return v.ends_with(".dll")||v.ends_with(".exe")||v.ends_with(".so");
}
inline std::string lower_ascii(std::string v){for(auto&c:v)if(c>='A'&&c<='Z')c=char(c-'A'+'a');return v;}
struct Verified {p1app::TrustedPins pins{};std::vector<H> held;size_t code_count{};};
inline bool bind_leaf(Verified& v,std::wstring_view requested){
 std::wstring leaf(requested);if(!p1trial::leaf_ok(leaf))return false;
 auto path=fs::path(p1trial::approved_root)/leaf;
 H dir(CreateFileW(path.c_str(),FILE_LIST_DIRECTORY|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
 OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
 if(!dir.ok()||!p1trial::valid_path_handle(dir.h,path.wstring())||!p1trial::empty(path.wstring()))return false;
 v.pins.leaf=p1app::utf8(leaf);return true;
}
inline std::optional<Verified> verify(bool need_leaf,bool check_staged_only=false,std::wstring_view requested_leaf={})noexcept{try{
 if(check_staged_only&&need_leaf)return {};
 Verified v;auto folder=fs::path(qa);std::vector<uint8_t> raw,sig;
 H mf=read_locked(folder/(check_staged_only?L"p1-release-staging.manifest":mf_name),raw,262144),sf=read_locked(folder/(check_staged_only?L"p1-release-staging.sig":sig_name),sig,64);
 if(!mf.ok()||!sf.ok()||!standard_verify(release_public_xy,raw,sig))return {};
 v.held.emplace_back(std::move(mf));v.held.emplace_back(std::move(sf));
 if(raw.back()!='\n'||std::any_of(raw.begin(),raw.end(),[](auto c){return c!='\n'&&(c<32||c>126);}))return {};
 std::istringstream text(std::string(raw.begin(),raw.end()));std::string head;
 if(!std::getline(text,head)||head!="YU-TVLED-P1-RELEASE/1")return {};
 auto field=[&](std::string prefix)->std::string{std::string line;return std::getline(text,line)&&line.starts_with(prefix)?line.substr(prefix.size()):"";};
 Digest key_id{};if(!p1app::sha(release_public_xy.data(),release_public_xy.size(),key_id)||!unhex(field("cohort="),v.pins.cohort)||key_id!=v.pins.cohort)return {};auto ap=field("app_path=");
 if(ap.empty()||ap.size()>1024)return {};v.pins.app_path={ap.begin(),ap.end()};
 fs::path app(v.pins.app_path);if(!app.is_absolute()||app.lexically_normal()!=app||_wcsicmp(app.filename().c_str(),L"YUPlayer.exe"))return {};
 v.pins.candidate_path=(folder/exe_name).wstring();Digest sdk{},audio{};
 if(!unhex(field("app="),v.pins.app)||!unhex(field("candidate="),v.pins.candidate)||!unhex(field("sdk_pins="),sdk)||!unhex(field("audio="),audio)||
  field("endpoint_policy=")!="same-sony-exact-active-recheck")return {};
 auto lock=[&](const fs::path& p,const Digest& digest){fs::path normalized=p;normalized.make_preferred();auto h=p1app::lock_image(normalized.wstring(),digest);if(!h.ok())return false;v.held.emplace_back(std::move(h));return true;};
 if(!lock(app,v.pins.app)||!lock(v.pins.candidate_path,v.pins.candidate)||!lock(folder/L"candidate-pins.inc",sdk)||!lock(folder/L"libmpv-p1-audio.dll",audio))return {};
#ifdef YU_P1_CB1_MASTER
 Digest engine{},placebo{};
 constexpr candidate_pin::FilePin modules[]={
#include "master/p1-master-pins.inc"
 };
 if(!unhex(field("cb1_master="),engine)||!unhex(field("cb1_placebo="),placebo)||
    hex(engine)!=modules[1].sha||hex(placebo)!=modules[0].sha||
    !lock(modules[1].name,engine)||!lock(modules[0].name,placebo))return {};
#endif
 std::set<std::string> signed_files;std::string line;
 while(std::getline(text,line)){
  if(line.size()<67||line[64]!=' '||signed_files.size()>=512)return {};Digest d{};auto name=line.substr(65);
  if(!unhex(line.substr(0,64),d)||!relative_code(name)||!signed_files.insert(lower_ascii(name)).second||!lock(app.parent_path()/fs::path(name),d))return {};
 }
 if(!signed_files.contains("data/app.so")||!signed_files.contains("yuplayer.exe"))return {};
 std::set<std::string> seen;std::error_code ec;fs::recursive_directory_iterator it(app.parent_path(),fs::directory_options::none,ec),end;if(ec)return {};
 for(;it!=end;it.increment(ec)){if(ec)return {};const auto& p=it->path();auto a=GetFileAttributesW(p.c_str());
   if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_REPARSE_POINT))return {};
   if(!(a&FILE_ATTRIBUTE_DIRECTORY)){auto ext=lower_ascii(p.extension().string());if(ext==".so"||ext==".dll"||ext==".exe"){
    auto rel=p.lexically_relative(app.parent_path()).generic_string();if(!relative_code(rel)||!seen.insert(lower_ascii(rel)).second)return {};
   }}
 }
 if(ec||seen!=signed_files)return {};v.code_count=seen.size();
 if(need_leaf&&!bind_leaf(v,requested_leaf))return {};
 return v;
 }catch(...){return {};}}
}
