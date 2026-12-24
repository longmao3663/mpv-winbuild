#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the canonical standalone Lua policy against its real menu schema."""
import argparse
import json
from pathlib import Path
import subprocess
from package_mpv_hdr210 import menu_schema

def lua(v):
    if v is None: return "nil"
    if v is True: return "true"
    if v is False: return "false"
    if isinstance(v, (int,float)): return str(v)
    if isinstance(v,str):
        return '"' + ''.join('\\' if c=='\\' else '\\"' if c=='"' else '\\%03d'%ord(c) if ord(c)<32 else c for c in v) + '"'
    if isinstance(v,list): return '{'+','.join(lua(x) for x in v)+'}'
    return '{'+','.join('['+lua(k)+']='+lua(x) for k,x in v.items())+'}'

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--lua",required=True,type=Path)
    p.add_argument("--work-dir",required=True,type=Path)
    p.add_argument("--mpv-script",type=Path)
    p.add_argument("--mpv-menu",type=Path)
    a=p.parse_args()
    here=Path(__file__).resolve().parent
    assert a.work_dir.is_dir(), "Use an approved existing test directory"
    assert bool(a.mpv_script)==bool(a.mpv_menu)
    menu=a.work_dir/"layered-dv-builder-menu.json"
    menu.write_text(json.dumps(menu_schema(),ensure_ascii=False),encoding="utf-8")
    variants=[(here/"hdr210_portable.lua",menu)]
    if a.mpv_script: variants.append((a.mpv_script,a.mpv_menu))
    for i,(script,menu) in enumerate(variants):
        schema=a.work_dir/f"layered-dv-schema-{i}.lua"
        schema.write_text("return "+lua(json.loads(menu.read_text(encoding="utf-8")))+"\n",encoding="utf-8")
        for mode in ("madvr","split","mpv"):
            for policy in ("tone map HDR using pixel shaders","let madVR decide","passthrough HDR to display"):
                subprocess.run([str(a.lua),str(here/"test_layered_dv_policy.lua"),str(script),str(menu),str(schema),mode,policy],check=True)
    print(f"PASS {len(variants)*9} runs; each includes 9 source/seek/mode transition checks")
if __name__=="__main__":main()
