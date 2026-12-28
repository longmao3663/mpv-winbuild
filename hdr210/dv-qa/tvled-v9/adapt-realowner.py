# SPDX-License-Identifier: GPL-2.0-or-later
"""Compile the frozen sample's realOwner against the movie provider, without live dispatch.
Only three exact host call sites and the owner parameter/result contract change.
The reference and generated Kodi/Windows/NVAPI bodies are not edited.
"""
from pathlib import Path
import sys
src=Path(sys.argv[1])
entry=(src/'hdr-wcg-enhanced-main.cpp').read_bytes()
def once(old,new):
    global entry
    old=old.encode('utf8');new=new.encode('utf8')
    if entry.count(old)!=1:raise SystemExit('frozen sample owner anchor changed')
    entry=entry.replace(old,new)
# Real caller will supply a verified source request within the original
# retained-parent/stop/lease path. No argument parser or runner in this TU.
once("int realOwner(HANDLE stop,HANDLE parent,const Lease& lease){",
     "int realOwner(HANDLE stop,HANDLE parent,const Lease& lease,const char* moviePath){")
once(" auto packed=syntheticCarrier(res);if(packed.size()!=16)return 67;",
""" // Real FEL movie pictures on the actual owner device, before any display write.
 v9movie::PreparedClip clip;
 auto prepareGate=[&](){return alive()&&WaitForSingleObject(stop,0)==WAIT_TIMEOUT&&
                        lease.deadline>12000&&GetTickCount64()<lease.deadline-12000;};
 // Initial physical candidate is deliberately silent and software-decoded.
 // Native GPU is validated separately; original host OpenDevice uses its own flags.
 if(!moviePath||!clip.prepare(res.GetD3DDevice(),moviePath,"software",
                              v9movie::PreparedClip::maximum,prepareGate))return 67;
 if(!prepareGate())return 67;""")
once(" int result=71;bool entered=false,attempted=false;unsigned presented=0;uint64_t firstVisible=0,lastVisible=0;",
     " int result=71;bool entered=false,attempted=false,movieComplete=false;unsigned presented=0;uint64_t firstVisible=0,lastVisible=0;")
once("""       for(unsigned i=0;i<fixedhost::frameLimit;i++){
         pump();auto ts=GetTickCount64();if(!active()||(firstVisible&&ts-firstVisible>=8000)||fixedhost::paused)break;
         exact.SetFrame(packed[i&15].Get(),{});auto hr=res.PresentHost(exact);if(hr!=S_OK||!exact.IsActive())break;
         entered=true;++presented;lastVisible=GetTickCount64();if(!firstVisible)firstVisible=lastVisible;
       }""",
"""       const auto playStart=GetTickCount64();
       auto movieGate=[&](){pump();return active()&&!fixedhost::paused&&
                          GetTickCount64()-playStart<8000;};
       v9movie::OriginalOwnerMovie movieOutput{exact,res,movieGate};
       const auto delivery=clip.play(movieOutput.bind(),movieGate);
       presented=delivery.submitted;entered=presented!=0;movieComplete=delivery.complete;
       if(entered){
         // Receipt from successful PresentHost calls; not a viewer/TV receipt.
         lastVisible=GetTickCount64();
         firstVisible=lastVisible-uint64_t(delivery.lastWall-delivery.firstWall)/1000;
         // Only elapsed interval is reported by the original evidence line.
       }""")
once("   if(restored&&entered&&presented)result=0;else if(!restored)result=72;",
     "   if(restored&&entered&&presented&&movieComplete)result=0;else if(!restored)result=72;")
# The audit remains disarmed. A different generated translation unit retains
# the original sample's authenticated physical dispatch; no default entry.
if len(sys.argv)==3 and sys.argv[2] in ('--candidate','--stream','--stream15'):
    streaming=sys.argv[2] in ('--stream','--stream15')
    # A fixed approved optical source, and runtime fingerprints held by both
    # supervisor and owner. Cleanup helpers intentionally require only the
    # original authenticated recovery contract, never the movie/FFmpeg.
    once('int wmain(int argc,wchar_t** argv){',
         """// Diagnostic only: all probes repeat the frozen sample's read paths;
 // no gate is relaxed or inferred from a partially successful result.
 void candidateGetDiagnostic(){
    if(!fixedhost::bound&&!fixedhost::bind()){puts("diagnostic: display bind failed");return;}
    auto id=OpenDisplay(fixedhost::gdi,false);
    if(!id){puts("diagnostic: NV display id unavailable");return;}
    auto hdr=GetHdr(*id);auto color=GetColour(*id);
    auto timing=GetTiming(*id,NV_TIMING_OVERRIDE_CURRENT);
    auto actual=GetActiveDisplay(fixedhost::gdi);
    bool exactTiming=timing&&actual.format&&IsMovieTiming(*timing,*actual.format);
    printf("diagnostic: hdr=%d color=%d timing=%d hdmi=%d format=%d isMovieTiming=%d\\n",
           bool(hdr),bool(color),bool(timing),actual.hdmi,bool(actual.format),exactTiming);
    if(timing)printf("timing %ux%u total %ux%u pclk=%u status=0x%x rate=%u\\n",
           timing->HVisible,timing->VVisible,timing->HTotal,timing->VTotal,
           timing->pclk,timing->etc.status,timing->etc.rrx1k);
    NvAPI_Unload();
    DISPLAYCONFIG_PATH_INFO p{};DISPLAYCONFIG_MODE_INFO m{};
    if(fixedhost::ownedPath(p,m)){
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 ac{};
        ac.header={DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2,sizeof(ac),p.targetInfo.adapterId,p.targetInfo.id};
        auto status=DisplayConfigGetDeviceInfo(&ac.header);
        printf("advanced GET=%ld supported=%d mode=%d hdr=%d wcg=%d encoding=%d bpc=%u\\n",
               status,ac.highDynamicRangeSupported,ac.activeColorMode,ac.highDynamicRangeUserEnabled,
               ac.wideColorUserEnabled,ac.colorEncoding,ac.bitsPerColorChannel);
    }
    if(NvAPI_Initialize()==NVAPI_OK){
        NV_DISPLAY_OUTPUT_MODE out{};NV_GET_VRR_INFO vr{};vr.version=NV_GET_VRR_INFO_VER;
        const auto o=NvAPI_Disp_GetOutputMode(*id,&out),v=NvAPI_Disp_GetVRRInfo(*id,&vr);
        printf("nv output GET=%d mode=%d VRR GET=%d possible=%d active=%d\\n",
               int(o),int(out),int(v),vr.bIsVRRPossible,vr.bIsDisplayInVRRMode);
        NvAPI_Unload();
    }
 }
 int wmain(int argc,wchar_t** argv){""")
    once('if(argc==1){std::puts("Kodi exact sample default DISARMED; only --self-check is available in this build.");return 0;}',
         'if(argc==1){std::puts("Dedicated V9 movie experiment; default DISARMED. --preflight is GET-only. Do not attempt a physical trial without current approval and normal HDR baseline.");return 0;}')
    once('if(argc==2&&!wcscmp(argv[1],L"--self-check")){',
         """if(argc==2&&!wcscmp(argv[1],L"--runtime-check")){
        candidate_pin::Guard pins;
        return pins.verify(true)?0:65;
    }
    if(argc==2&&!wcscmp(argv[1],L"--self-check")){""")
    once('if(argc==2&&!wcscmp(argv[1],L"--preflight"))return preflightExact();',
         '''if(argc==2&&!wcscmp(argv[1],L"--preflight")){
        candidate_pin::Guard pins;
        if(!pins.verify(false))return 65;
        int status=preflightExact();if(status)candidateGetDiagnostic();return status;
    }''')
    once('if(argc==2&&!wcscmp(argv[1],L"--one-shot"))return realSupervisor(false);',
         'if(argc==2&&!wcscmp(argv[1],L"--one-shot"))return 64;')
    once('if(argc==2&&!wcscmp(argv[1],L"--one-shot-profile"))return realSupervisor(true);',
         '''if(argc==2&&!wcscmp(argv[1],L"--one-shot-profile")){
        candidate_pin::Guard pins;
        if(!pins.verify(false))return 65;
        // Original supervisor must still show its default-No consent dialog,
        // re-check physical baseline, reserve the journal and inherit handles.
        return realSupervisor(true);
    }''')
    once('   return realOwner(stop,parent,*a);',
         '''   if(parentPid(GetCurrentProcessId())!=a->supervisor||!sameImage(parent)||
      WaitForSingleObject(stop,0)!=WAIT_TIMEOUT)return 64;
   candidate_pin::Guard pins;
   if(!pins.verify(true)||GetTickCount64()>=a->deadline)return 65;
   return realOwner(stop,parent,*a,"X:/BDMV/STREAM/00294.m2ts");''')
    once('One build-pinned baseline -> original Kodi DV 8s -> exact original display restore. Original Kodi color/HDR plus explicit host WCG handling only as needed and temporary Kodi.exe DRS profile. Internal mode7/mode4; HDMI can lose signal or require reboot. Continue exactly once?',
         'One pinned E: movie sample: 24 motion frames (~1s), then up to 4s last-frame hold for TV OSD. No sound. Exact Kodi HDR & WCG restore, temporary Kodi.exe DRS profile. Internal mode7/mode4 may lose HDMI signal or require reboot. Continue one trial?')
    # A still hold is not reported as motion. It allows watching the TV OSD
    # without allocating an unbounded 8-second film spool. Original PresentHost
    # on the last retained candidate and the exact focus/deadline gate.
    once('       if(entered){\n         // Receipt from successful PresentHost calls; not a viewer/TV receipt.',
         '''       const auto holdStart=GetTickCount64();
       unsigned stillPresents=0;
       while(movieComplete&&movieGate()&&GetTickCount64()-holdStart<4000){
         auto hr=res.PresentHost(exact);
         if(hr!=S_OK||!exact.IsActive()){movieComplete=false;break;}
         ++stillPresents;
       }
       fixedhost::note(std::format("movie_motion_frames={} still_hold_presents={} physical_picture_confirmed=0",
                                   presented,stillPresents));
       if(entered){
         // Receipt from successful PresentHost calls; not a viewer/TV receipt.''')
    # Do not let the generic "8 seconds" sample receipt imply continuous motion.
    once('lastVisible=GetTickCount64();\n         firstVisible=lastVisible-uint64_t(delivery.lastWall-delivery.firstWall)/1000;',
         'lastVisible=GetTickCount64();\n         firstVisible=lastVisible-uint64_t(delivery.lastWall-delivery.firstWall)/1000; // motion only')
    if streaming:
        once("v9movie::PreparedClip clip;","v9movie::PreparedStream clip;")
        once("v9movie::PreparedClip::maximum,prepareGate)","v9movie::PreparedStream::motion_count,prepareGate)")
        once("const auto playStart=GetTickCount64();\n       auto movieGate=[&](){pump();return active()&&!fixedhost::paused&&\n                          GetTickCount64()-playStart<8000;};",
             "auto movieGate=[&](){pump();return active()&&!fixedhost::paused;};")
        once("""       const auto holdStart=GetTickCount64();
       unsigned stillPresents=0;
       while(movieComplete&&movieGate()&&GetTickCount64()-holdStart<4000){
         auto hr=res.PresentHost(exact);
         if(hr!=S_OK||!exact.IsActive()){movieComplete=false;break;}
         ++stillPresents;
       }
       fixedhost::note(std::format("movie_motion_frames={} still_hold_presents={} physical_picture_confirmed=0",
                                   presented,stillPresents));""",
             """       fixedhost::note(std::format("movie_motion_frames={} prefix={} cpu_queue_peak={} still_hold_presents=0 physical_picture_confirmed=0",
                                   presented,delivery.prepared_count,delivery.queued_peak));""")
        once("One pinned E: movie sample: 24 motion frames (~1s), then up to 4s last-frame hold for TV OSD. No sound.",
             "One pinned E: movie stream: 191 motion frames (~8s), no repeated still frame and no sound.")
        # Only an inherited stdout/STDIN pipe from the single application process
        # is used: bytes or closure request STOP, never grant access to a SET.
        # Original waiting/recovery resumes after this additional cancellation
        # path. Console manual driver remains governed by original modal/window.
        once("int realSupervisor(bool permitTemp){",
             """bool streamPipeRequestsStop(){
   HANDLE in=GetStdHandle(STD_INPUT_HANDLE);
   if(!in||in==INVALID_HANDLE_VALUE||GetFileType(in)!=FILE_TYPE_PIPE)return false;
   DWORD bytes=0;
   // Dedicated pipe; any input (normally STOP\\\\n) or EOF is cancellation.
   return !PeekNamedPipe(in,nullptr,0,nullptr,&bytes,nullptr)||bytes!=0;
 }
 DWORD streamWaitOwner(HANDLE process,uint64_t deadline){
   while(GetTickCount64()<deadline){
     if(streamPipeRequestsStop())return WAIT_TIMEOUT;
     DWORD remaining=DWORD(std::max<int64_t>(0,int64_t(deadline)-int64_t(GetTickCount64())));
     DWORD wait=WaitForSingleObject(process,std::min<DWORD>(remaining,50));
     if(wait!=WAIT_TIMEOUT)return wait;
   }
   return WAIT_TIMEOUT;
 }
 int realSupervisor(bool permitTemp){""".replace(r"STOP\\n",r"STOP"))
        once(' auto again=readComplete();if(!again||!sameComplete(*before,*again)||!eligibleDrs(drsProbe(true),temporary))return 67;',
             ' if(streamPipeRequestsStop())return 64;\n auto again=readComplete();if(!again||!sameComplete(*before,*again)||!eligibleDrs(drsProbe(true),temporary))return 67;')
        once('DWORD wait=WaitForSingleObject(proc.h,DWORD(std::max<int64_t>(0,int64_t(a.deadline)-int64_t(GetTickCount64()))));',
             'DWORD wait=streamWaitOwner(proc.h,a.deadline);')
        once(' return rc==0&&equal?0:75;',
             r""" std::printf("{\"schema\":1,\"event\":\"v9-stream-exit\",\"owner_rc\":%lu,\"exact_snapshot\":%s,\"physical_picture_confirmed\":false,\"pending_journal_retained\":true}\n",rc,equal?"true":"false");
 std::fflush(stdout);
 return rc==0&&equal?0:75;""")
        once(' fixedhost::dataPath=executable().parent_path();',
             r""" if(_wcsicmp(executable().c_str(),LR"(D:\tvled-workspace\br_dev_dv\qa\v9-core\yu-tvled-v9-hdr42212-p7-stream-once.exe)"))return 64;
 fixedhost::dataPath=executable().parent_path();
 if(argc==2&&!wcscmp(argv[1],L"--v9-stream-pipe-check"))return streamPipeRequestsStop()?0:65;
 if(argc==2&&!wcscmp(argv[1],L"--v9-stream-status-json")){
    puts(R"({"schema":1,"backend":"kodi-exact","physical_test_candidate":true,"production_output_enabled":false,"fixed_source":"E-disc-P7","motion_frames":191,"audio":false})");
    return 0;
 }""")
        if sys.argv[2]=='--stream15':
            once('lease.deadline>12000&&GetTickCount64()<lease.deadline-12000;', 'lease.deadline>30000&&GetTickCount64()<lease.deadline-30000;')
            once('GetTickCount64()+30000,randomToken(),temporary','GetTickCount64()+55000,randomToken(),temporary')
            once('191 motion frames (~8s)','360 motion frames (~15s)')
            once('"motion_frames":191','"motion_frames":360')
            once(r'D:\tvled-workspace\br_dev_dv\qa\v9-core\yu-tvled-v9-hdr42212-p7-stream-once.exe',r'D:\tvled-workspace\br_dev_dv\qa\v9-core15\yu-tvled-v9-hdr42212-p7-stream15-once.exe')
        Path('realowner-stream-entry.inc').write_bytes(entry)
    else:
        Path('realowner-candidate-entry.inc').write_bytes(entry)
elif len(sys.argv)==2:
    entry=entry[:entry.index(b'int wmain(')]
    Path('realowner-entry.inc').write_bytes(entry)
else:
    raise SystemExit('bad adapter arguments')
