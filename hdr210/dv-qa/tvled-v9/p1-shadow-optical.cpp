// SPDX-License-Identifier: GPL-2.0-or-later
#include "p1-shadow-optical.h"
int wmain(int argc,wchar_t**v){
 if(argc==2&&!wcscmp(v[1],L"--p1-describe-json")){puts(R"({"schema":"yu.tvled.p1.shadow","physical_enabled":false,"sink":"offscreen-null","playlist":"00800"})");return 0;}
 if(argc!=4||wcscmp(v[1],L"--p1-shadow-optical")||wcscmp(v[2],L"E:\\")||wcscmp(v[3],L"00800"))return 64;
 // Direct shadow is QA-only; no physical receipts or grant claims. A real native
 // supervised shadow must pass an actual per-session revocation predicate.
 return p1shadow::play(GetStdHandle(STD_INPUT_HANDLE),[]{return true;});
}
