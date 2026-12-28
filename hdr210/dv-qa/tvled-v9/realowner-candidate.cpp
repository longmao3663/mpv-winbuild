// SPDX-License-Identifier: GPL-2.0-or-later
// Separate one-shot experiment, never linked or packaged with the application.
#include "../tvled-v8-p6-owner-session.h"
#include "controller.h"
namespace ow=tvled_v8::p6_owner_session;
#include "prepared-clip.h"
#include "candidate-pin.h"
#if !defined(YU_EXPLICIT_ONESHOT_CANDIDATE) || YU_EXPLICIT_ONESHOT_CANDIDATE != 1
#error Only the separate reviewed candidate build may contain the sample dispatcher
#endif
#if KODI_EXACT_SAMPLE_LIVE != 1 || KODI_TEST_RATE_2997 || KODI_TEST_HDR_WCG_EXPECT != 0
#error Candidate is restricted to original HDR42212, 4K23.976, WCG OFF
#endif
#include "realowner-candidate-exact.inc"
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*)){return false;}
