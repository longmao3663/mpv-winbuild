// SPDX-License-Identifier: GPL-2.0-or-later
// Compile and link this translation unit into a disarmed audit executable until
// the original owner/helper authentication, runtime provenance and first
// physical trial have received explicit review. No reference wmain is generated.
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-clip.h"
#if KODI_EXACT_SAMPLE_LIVE
#error V9 real movie owner remains compile-only
#endif
#include "realowner-exact.inc"

// The standalone audit linker verifies ALL original realOwner dependencies.
// The provider only prepares pictures; a missing admitted sink must fail.
// Offline controller belongs to the separate QA program, never this binary.
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}
// Deliberately no call path to realOwner, realSupervisor or RunExitHelper.
// Adding an authenticated operator-reviewed dispatcher is a separate change.
int wmain(int argc,wchar_t** argv){
    if(argc==2&&!wcscmp(argv[1],L"--v9-realowner-audit-status")){
        puts(R"({"schema":1,"linked_original_movie_owner":true,"physical_output_enabled":false,"helper_dispatch_enabled":false})");
        return 0;
    }
    return 64;
}
