# SPDX-License-Identifier: GPL-2.0-or-later
"""Create a separate fixed-link host variant from a *generated* Kodi V9 movie TU.
Does not edit/reference-write the Kodi checkout, original QA files or manifests.
Only fenced anchors, no in-place output. Preserve upstream SetWindow and its
display/timing/colour/recovery work; replace the separate optional DRS hook.
"""
from pathlib import Path
from hashlib import sha256
import argparse
import re

def once(s, a, b):
    if s.count(a) != 1:
        raise ValueError(f"expected one anchor, got {s.count(a)}: {a[:70]}")
    return s.replace(a,b,1)

def block(s, start, end, expected, repl):
    if s.count(start)!=1: raise ValueError("missing/duplicate block: "+start)
    a=s.index(start)
    b=s.index(end,a+len(start))
    if sha256(s[a:b].encode()).hexdigest()!=expected:
        raise ValueError("reference block changed; review before adapting: "+start)
    return s[:a]+repl+"\n"+s[b:]

def adapt(s):
    # The integration-specific optional callback deliberately has no mutation
    # on either enable OR disable. The owner performs independent GET gates
    # immediately on both sides of SetWindow, and before first presentation.
    s=block(s,'void SetFixedRefreshProfile(bool enable)','// The output colour',
      '877024bd61dcf9cf13eb8e8db47442c427507a536dda173096132d0113490da3',
      '''void SetFixedRefreshProfile(bool enable)
{
  fixedhost::note(std::format("YU DRS fixed-link callback: requested_enable={} driver_profile_writes=0; no assertion of display success",enable));
}
''')
    s=once(s,'#include <nvapi.h>', '#include <nvapi.h>\n#include "v9-fixed-drs.h"\n#pragma comment(lib, "advapi32.lib")')
    s=block(s,'struct DrsProbe {','struct CompleteState {',
      'c0f8e21108b06a6c46e70e07de309f74909d4353fb72382c6275c3d8e5333a37', PROBE)
    # Record all four physical VRR bits. Unknown/error never masquerades as false.
    s=once(s,'vrrActive{},wcgSupported{},policyLimited{};',
             'vrrActive{},wcgSupported{},policyLimited{},vrrEnabled{},vrrRequested{};')
    s=once(s,'uint32_t(ac.advancedColorLimitedByPolicy)};',
             'uint32_t(ac.advancedColorLimitedByPolicy),uint32_t(vr.bIsVRREnabled),uint32_t(vr.bIsVRRRequested)};')
    s=once(s,'bool hdr42212Exact(const CompleteState& s) {','''v9fixed::Link fixedLink(const CompleteState& s) {
 return {true, bool(s.vrrPossible),bool(s.vrrEnabled),bool(s.vrrRequested),bool(s.vrrActive)};
}
bool hdr42212Exact(const CompleteState& s) {''')
    s=once(s,'bool testOrigin(const CompleteState& s) {','bool testOrigin(const CompleteState& s) {\n if(!fixedLink(s).fixed())return false;')
    s=once(s,'bool readyCarrier(const CompleteState& s,const CompleteState& original){',
           'bool readyCarrier(const CompleteState& s,const CompleteState& original){\n if(!fixedLink(s).fixed())return false;')
    s=once(s,'a.policyLimited==b.policyLimited;','a.policyLimited==b.policyLimited&&a.vrrEnabled==b.vrrEnabled&&a.vrrRequested==b.vrrRequested;')
    s=once(s,'if(!p){fixedhost::note(std::format("{} GET incomplete; no state inferred",label));return;}',
      '''if(!p){fixedhost::note(std::format("{} GET incomplete; no state inferred",label));return;}
 fixedhost::note(std::format("{} VRR possible={} enabled={} requested={} active={}",label,p->vrrPossible,p->vrrEnabled,p->vrrRequested,p->vrrActive));''')
    s=once(s,'bool ready=before&&testOrigin(*before)&&eligibleDrs(d,true)&&!pending;',
              'bool ready=before&&v9fixed::permit(testOrigin(*before),fixedLink(*before),d,false)&&!pending;')
    s=once(s,'temp_DRS=%d journal_pending=', 'drs_policy_readonly_ok=%d journal_pending=')
    s=once(s,'eligibleDrs(d,true),pending','eligibleDrs(d,false),pending')
    s=once(s,'const bool temporary=permitTemp&&eligibleDrs(initialDrs,true);','const bool temporary=false;')
    s=once(s,'if(!temporary||!eligibleDrs(initialDrs,temporary))',
             'if(!permitTemp||!v9fixed::permit(testOrigin(*before),fixedLink(*before),initialDrs,temporary))')
    s=once(s,'||!eligibleDrs(drsProbe(true),lease.drsTemp)||!saveOwner(lease)',
             '||!v9fixed::permit(testOrigin(*fresh),fixedLink(*fresh),drsProbe(true),lease.drsTemp)||!saveOwner(lease)')
    s=once(s,'auto d=drsProbe(true);bool drsSafe=lease.drsTemp?(d.ourExact||(d.valid&&d.appAbsent&&d.nameAbsent)):eligibleDrs(d,false);',
             'auto d=drsProbe(true);auto post=readComplete();bool drsSafe=post&&sameComplete(*fresh,*post)&&v9fixed::permit(testOrigin(*post),fixedLink(*post),d,lease.drsTemp);')
    # Do not rely solely on swapchain initially being empty for refusal.
    s=once(s,'if(res.GetSwapChain()&&res.GetBackBuffer().Get()&&exact.CanEnable(',
           'if(drsSafe&&res.GetSwapChain()&&res.GetBackBuffer().Get()&&exact.CanEnable(')
    s=once(s,'||(temp!=0&&temp!=1)', '||temp!=0')
    prompt=re.findall(r'if\(MessageBoxW\(nullptr,temporary\?L"([^"\n]+)":L"One experimental Kodi TV-led trial\.[^"\n]+",',s)
    if len(prompt)!=1 or 'temporary Kodi.exe DRS profile' not in prompt[0]:
        raise ValueError('unexpected consent wording')
    s=re.sub(r'if\(MessageBoxW\(nullptr,temporary\?L"[^"\n]+":L"One experimental Kodi TV-led trial\.[^"\n]+",',
             lambda _: 'if(MessageBoxW(nullptr,L"'+prompt[0].replace('temporary Kodi.exe DRS profile','fixed-link DRS read-only; no driver profile changes')+'",',s)
    # All profiles belong to the user. Reject on profile drift on exit, never
    # delete it, not even when it matches Kodi's legacy temporary shape.
    writes=re.findall(r'\bNvAPI_DRS_(?:CreateProfile|CreateApplication|SetSetting|SaveSettings|DeleteProfile|DeleteApplication|DeleteProfileSetting)\s*\(',s)
    if writes: raise ValueError("DRS mutation in generated variant: "+str(writes))
    return s

PROBE=r'''using DrsProbe=v9fixed::Probe;
void drsContext(bool report){
 if(!report)return;
 HANDLE token{};DWORD used{};TOKEN_ELEVATION elev{};int elevated=-1;
 if(OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token)){
   if(GetTokenInformation(token,TokenElevation,&elev,sizeof elev,&used))elevated=int(elev.TokenIsElevated!=0);
   CloseHandle(token);
 }
 // Record only presence, never environment values, identities or tokens.
 fixedhost::note(std::format("DRS context pid={} elevated={} PATH_present={} PROGRAMDATA_present={} runtime_profile_writes=0",
 GetCurrentProcessId(),elevated,GetEnvironmentVariableW(L"PATH",nullptr,0)!=0,GetEnvironmentVariableW(L"PROGRAMDATA",nullptr,0)!=0));
}
DrsProbe drsProbe(bool report) {
 DrsProbe out{};drsContext(report);
 auto trace=[&](const char* stage,NvAPI_Status rc){if(report)fixedhost::note(std::format("DRS GET {} rc={}",stage,int(rc)));return rc;};
 if(trace("Initialize",NvAPI_Initialize())!=NVAPI_OK)return out;
 NvDRSSessionHandle session{};
 if(trace("CreateSession",NvAPI_DRS_CreateSession(&session))==NVAPI_OK){
   if(trace("LoadSettings",NvAPI_DRS_LoadSettings(session))==NVAPI_OK){
     NvAPI_UnicodeString exe{},name{};CopyDrsString(exe,L"kodi.exe");CopyDrsString(name,FIXED_REFRESH_PROFILE);
     NvDRSProfileHandle app{},named{},base{};NVDRS_APPLICATION a{};a.version=NVDRS_APPLICATION_VER;
     out.appAbsent=trace("FindApplication",NvAPI_DRS_FindApplicationByName(session,exe,&app,&a))==NVAPI_EXECUTABLE_NOT_FOUND;
     out.nameAbsent=trace("FindProfile",NvAPI_DRS_FindProfileByName(session,name,&named))==NVAPI_PROFILE_NOT_FOUND;
     // The fixed profile was for kodi.exe, not this host. Don't infer that
     // this owner has no profile just because Kodi's separate lookup missed.
     auto owner=executable().wstring();NvAPI_UnicodeString ownerName{};
     if(!owner.empty()&&owner.size()<std::size(ownerName)){
       CopyDrsString(ownerName,owner.c_str());
       NvDRSProfileHandle selfProfile{};NVDRS_APPLICATION selfApp{};selfApp.version=NVDRS_APPLICATION_VER;
       out.ownerAbsent=trace("FindApplication/actual-full-path",NvAPI_DRS_FindApplicationByName(session,ownerName,&selfProfile,&selfApp))==NVAPI_EXECUTABLE_NOT_FOUND;
       if(report)fixedhost::note(std::format("DRS image={} legacy_target=kodi.exe",KODI::PLATFORM::WINDOWS::FromW(owner)));
     }
     if(out.ownerAbsent&&out.appAbsent&&out.nameAbsent&&trace("GetBaseProfile",NvAPI_DRS_GetBaseProfile(session,&base))==NVAPI_OK){
       NVDRS_SETTING setting{};setting.version=NVDRS_SETTING_VER;
       auto q=trace("GetSetting/VRR_MODE",NvAPI_DRS_GetSetting(session,base,VRR_MODE_ID,&setting));
       if(q==NVAPI_SETTING_NOT_FOUND)out.base=v9fixed::Base::missing;
       if(q==NVAPI_OK&&setting.settingType==NVDRS_DWORD_TYPE)
         switch(setting.u32CurrentValue){case VRR_MODE_DISABLED:out.base=v9fixed::Base::disabled;break;
           case VRR_MODE_FULLSCREEN_ONLY:case VRR_MODE_FULLSCREEN_AND_WINDOWED:out.base=v9fixed::Base::enabled;break;default:break;}
     }
   }
   out.cleanSession=trace("DestroySession",NvAPI_DRS_DestroySession(session))==NVAPI_OK;
 }
 if(trace("Unload",NvAPI_Unload())!=NVAPI_OK)out.cleanSession=false;
 return out;
}
bool eligibleDrs(const DrsProbe& p,bool temp) {return !temp&&p.admissible();}
bool cleanupDrs(bool temp){
 // Read-only confirmation; a foreign profile appearing mid-run is NOT ours.
 const bool stable=eligibleDrs(drsProbe(true),temp);
 fixedhost::note(std::format("YU DRS exit readback={} driver_profile_writes=0",stable));
 return stable;
}
'''
if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path);parser.add_argument('output',type=Path)
    a=parser.parse_args();src=a.source.resolve(strict=True);dst=a.output.resolve()
    if src==dst or dst.name!='realowner-stream-fixed-drs.inc':
        parser.error("use a separate realowner-stream-fixed-drs.inc")
    generated=adapt(src.read_text(encoding='utf8')).encode('utf8')
    if dst.exists():
        if dst.read_bytes()!=generated: raise SystemExit("existing output differs; use a fresh build location")
    else:
        with dst.open('xb') as f:f.write(generated)
