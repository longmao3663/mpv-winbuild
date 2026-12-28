// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <algorithm>
#include <cstdint>
#include <utility>
#include <string>
#include <vector>
#include <cstdio>
// The trial never imports FFmpeg before these approved pinned runtime files
// are opened. Only the movie source (not any helper) depends on this guard.
namespace candidate_pin {
struct FilePin { const wchar_t* name; uint64_t bytes; const char* sha; };
#include "candidate-pins.inc"
struct Held {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Held(HANDLE value):h(value){}
    Held(Held&& o)noexcept:h(std::exchange(o.h,INVALID_HANDLE_VALUE)){}
    Held(const Held&)=delete;
    ~Held(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
};
inline bool expected_path(HANDLE h,const std::wstring& path){
    wchar_t b[32768]{};
    DWORD n=GetFinalPathNameByHandleW(h,b,DWORD(std::size(b)),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
    return n&&n<std::size(b)&&!_wcsicmp(b,(L"\\\\?\\"+path).c_str());
}
inline bool digest(HANDLE h,uint64_t at,uint64_t len,const char* expected){
    LARGE_INTEGER off{};off.QuadPart=at;
    if(!SetFilePointerEx(h,off,nullptr,FILE_BEGIN))return false;
    BCRYPT_HASH_HANDLE sha{};
    std::array<unsigned char,32> out{};
    std::vector<unsigned char> buf(1024*1024);
    bool ok=BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&sha,nullptr,0,nullptr,0,0)>=0;
    while(ok&&len){
        DWORD n{},want=DWORD(std::min<uint64_t>(len,buf.size()));
        if(!ReadFile(h,buf.data(),want,&n,nullptr)||n!=want){ok=false;break;}
        ok=BCryptHashData(sha,buf.data(),n,0)>=0;len-=n;
    }
    ok=ok&&BCryptFinishHash(sha,out.data(),DWORD(out.size()),0)>=0;
    if(sha)BCryptDestroyHash(sha);
    std::array<char,65> hex{};
    const char* digits="0123456789abcdef";
    for(size_t i=0;i<out.size();++i){hex[i*2]=digits[out[i]>>4];hex[i*2+1]=digits[out[i]&15];}
    return ok&&std::string(hex.data())==expected;
}
class Guard {
    std::vector<Held> handles;
    DLL_DIRECTORY_COOKIE dllCookie{};
    bool qualified=false;
    HANDLE lock_file(const std::wstring& path,uint64_t size) {
        HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if(h==INVALID_HANDLE_VALUE)return h;
        Held file(h);LARGE_INTEGER len{};
        BY_HANDLE_FILE_INFORMATION info{};
        if(!expected_path(h,path)||!GetFileSizeEx(h,&len)||uint64_t(len.QuadPart)!=size||
           !GetFileInformationByHandle(h,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
            return INVALID_HANDLE_VALUE;
        handles.emplace_back(std::move(file));return h;
    }
public:
    ~Guard(){if(dllCookie)RemoveDllDirectory(dllCookie);}
    bool verify(bool load_runtime,bool require_fixed_diagnostic_film=true) noexcept {
        if(qualified||!handles.empty())return false;
        try{
            // Fixed physical path and source sample identity. A full movie
            // digest is deliberately not claimed for this 98 GB disc.
            if(require_fixed_diagnostic_film){
                HANDLE film=lock_file(film_path,film_size);
                if(film==INVALID_HANDLE_VALUE||!digest(film,0,film_sample,film_first)||
                    !digest(film,film_size-film_sample,film_sample,film_last))return false;
            }
            // Reject extra runtime DLLs as well as mismatching known files.
            WIN32_FIND_DATAW data{};
            HANDLE search=FindFirstFileW((std::wstring(runtime_path)+L"\\*.dll").c_str(),&data);
            if(search==INVALID_HANDLE_VALUE)return false;
            unsigned count=0;bool valid=true;
            do{
                bool found=false;
                for(auto& pin:runtime_files)if(!_wcsicmp(pin.name,data.cFileName)){found=true;break;}
                valid=valid&&found&&!(data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
                ++count;
            }while(FindNextFileW(search,&data));
            DWORD end=GetLastError();FindClose(search);
            if(!valid||end!=ERROR_NO_MORE_FILES||count!=std::size(runtime_files))return false;
            for(auto& pin:runtime_files){
                const std::wstring path=std::wstring(runtime_path)+L"\\"+pin.name;
                HANDLE h=lock_file(path,pin.bytes);
                if(h==INVALID_HANDLE_VALUE||!digest(h,0,pin.bytes,pin.sha)){
                    fwprintf(stderr,L"Runtime pin rejected: %ls\n",pin.name);return false;
                }
            }
            if(load_runtime){
                if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS))
                    return false;
                dllCookie=AddDllDirectory(runtime_path);if(!dllCookie)return false;
                for(const auto* name:{L"avutil-61.dll",L"avcodec-63.dll",L"avformat-63.dll"}){
                    const std::wstring path=std::wstring(runtime_path)+L"\\"+name;
                    HMODULE m=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|
                                        LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
                    wchar_t loaded[32768]{};
                    DWORD n=m?GetModuleFileNameW(m,loaded,DWORD(std::size(loaded))):0;
                    if(!n||n>=std::size(loaded)||_wcsicmp(path.c_str(),loaded))return false;
                }
            }
            qualified=true;
            printf("fixed diagnostic source checked=%d; %zu runtime DLL SHA256 pins valid; runtime_loaded=%d\n",
                   int(require_fixed_diagnostic_film),std::size(runtime_files),int(load_runtime));
            return true;
        }catch(...){return false;}
    }
};
} // namespace candidate_pin
