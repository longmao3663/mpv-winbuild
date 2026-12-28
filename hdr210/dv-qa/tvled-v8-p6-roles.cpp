// SPDX-License-Identifier: GPL-2.0-or-later
// Helper PE contains only observer/monitor implementation, no owner backend.
#include "tvled-v8-p6-owner-session.h"
#include "tvled-v8-p6-session-observer.h"
#include <cwchar>
int wmain(int argc,wchar_t**argv){
    if(argc>1&&!std::wcscmp(argv[1],L"--p6-session-child"))
        return tvled_v8::p6_session_observer::child_entry(argc,argv);
    return tvled_v8::p6_owner_session::sentinel_entry(argc,argv);
}
