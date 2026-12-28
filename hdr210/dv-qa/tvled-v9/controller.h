// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <d3d11.h>
enum class Fault { none, app, profile, unknown, timing, stale, drift, readback, foreign, policy, color };
struct Snapshot { alignas(16) unsigned char data[4096]; };
int exact_check();
bool begin_exact(Snapshot&,bool hdr,bool wcg,Fault);
bool submit_exact(ID3D11Device*,ID3D11Texture2D*,void*,int(*)(void*));
bool stop_exact(Snapshot&,Fault);
bool observed_exact(const Snapshot&,const Snapshot&);
bool wcg_claimed(const Snapshot&);

