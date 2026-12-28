// SPDX-License-Identifier: GPL-2.0-or-later
// Separate verifier: no import link to libmpv, never creates a render client.
#include <windows.h>
#include <psapi.h>
#include <mpv/client.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
int main(int argc,char** argv){
    if(argc!=3)return 2;
    auto wide=[](const char*s){int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,nullptr,0);std::wstring v(n>0?size_t(n):0,L'\0');if(n>0)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,v.data(),n);if(!v.empty())v.pop_back();return v;};
    auto path=wide(argv[1]),sdk=wide(argv[2]);
    if(path.empty()||sdk.empty())return 2;
    if(!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS))return 3;
    auto cookie=AddDllDirectory(sdk.c_str());if(!cookie)return 4;
    auto mod=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_USER_DIRS|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!mod){std::printf("LoadLibraryEx error=%lu\n",GetLastError());return 5;}
    auto api=reinterpret_cast<decltype(&mpv_client_api_version)>(GetProcAddress(mod,"mpv_client_api_version"));
    auto create=reinterpret_cast<decltype(&mpv_create)>(GetProcAddress(mod,"mpv_create"));
    auto destroy=reinterpret_cast<decltype(&mpv_terminate_destroy)>(GetProcAddress(mod,"mpv_terminate_destroy"));
    auto option=reinterpret_cast<decltype(&mpv_set_option_string)>(GetProcAddress(mod,"mpv_set_option_string"));
    auto init=reinterpret_cast<decltype(&mpv_initialize)>(GetProcAddress(mod,"mpv_initialize"));
    auto prop=reinterpret_cast<decltype(&mpv_get_property)>(GetProcAddress(mod,"mpv_get_property"));
    if(!api||!create||!destroy||!option||!init||!prop)return 6;
    auto h=create();if(!h)return 7;
    if(option(h,"config","no")<0||option(h,"ao","null")<0||init(h)<0){destroy(h);return 8;}
    int def=1;char* id=nullptr;auto flag=prop(h,"options/wasapi-exact-device",MPV_FORMAT_FLAG,&def);
    auto state=prop(h,"current-audio-device-id",MPV_FORMAT_STRING,&id);
    std::printf("ABI=%lu exact_default=%d status=%d actual_id_unavailable=%d\n",api(),def,flag,state);
    if(api()!=MPV_CLIENT_API_VERSION||flag<0||def!=0||state!=MPV_ERROR_PROPERTY_UNAVAILABLE||id){destroy(h);return 9;}
    HMODULE modules[1024];DWORD bytes=0;
    if(!K32EnumProcessModules(GetCurrentProcess(),modules,sizeof modules,&bytes)||bytes>sizeof modules){destroy(h);return 10;}
    for(size_t i=0;i<bytes/sizeof(HMODULE);++i){
      wchar_t p[32768];auto n=GetModuleFileNameW(modules[i],p,32768);
      if(!n||n>=32768){destroy(h);return 11;}std::printf("module=%ls\n",p);
    }
    destroy(h);FreeLibrary(mod);RemoveDllDirectory(cookie);return 0;
}
