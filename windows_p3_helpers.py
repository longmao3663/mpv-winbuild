"""Run only disarmed, same-job Windows P3 helper validation."""
import json, re
from pathlib import Path
from windows_sdk_contract import digest

def prefixes(job, receipt):
    root=Path(job).resolve(strict=True)
    seeds=receipt.get("source_prefixes") or {}
    result={}
    for name in ("ffmpeg","libbluray","libplacebo","cb1","hdr210-gpu","mpv"):
        rel=Path(seeds.get(name,""))
        path=root/rel
        if not rel.parts or rel.is_absolute() or ".." in rel.parts or path.resolve(strict=True)!=path or not path.is_dir():
            raise ValueError("Missing/untrusted same-job helper prefix: "+name)
        result[name]=path
    if receipt.get("state")!="passed" or not {"libmpv-p1-audio.dll","libbluray-4.dll"}<=set(receipt.get("source_products",{})):
        raise ValueError("Native job lacks genuine unique-audio/Blu-ray source receipt")
    return result

def execute(native,paths,nvapi,spot,fixture=None):
    from windows_tvled_helpers import compile_contracts, compile_video_offscreen, compile_disarmed_hosts, build_p1_trial
    n=json.loads((native/"receipt.json").read_text(encoding="utf-8")); pref=prefixes(native,n)
    spot.mkdir(parents=True,exist_ok=False)
    b,m,c=(paths[k] for k in ("mpv-winbuild","mpv","cb1"))
    contracts=spot/"contracts"; video=spot/"video"; hosts=spot/"hosts"; trial=spot/"trial"
    compile_contracts(b,m,contracts)
    compile_video_offscreen(b,m,c,native,video)
    compile_disarmed_hosts(b,m,c,native,video,nvapi,hosts)
    proof=build_p1_trial(b,m,c,native,video,hosts,nvapi,trial,ff_prefix=pref["ffmpeg"],
            bluray_prefix=pref["libbluray"],lp_prefix=pref["libplacebo"],cb_prefix=pref["cb1"],fel_fixture=fixture)
    if proof.get("integrated_native_job") is not True or proof.get("offscreen_audio_eof") is not True or proof.get("physical_output_tested") is not False or proof.get("helper_release_eligible") is not False:
        raise ValueError("Invalid same-job/offscreen-only trial outcome")
    if fixture is not None and proof.get("offscreen_master_tested") is not True:
        raise ValueError("The requested FEL offscreen fixture was not processed")
    rec={"schema":1,"mode":"same-job-windows-helpers-qa-offscreen","sources":n["sources"],"native_receipt_sha256":digest(native/"receipt.json"),
        "physical_output_tested":False,"publishable":False,
        "stages":{p.relative_to(spot).as_posix():digest(p) for p in (contracts/"contracts-receipt.json",video/"video-receipt.json",hosts/"host-receipt.json",trial/"trial-receipt.json")}}
    (spot/"receipt.json").write_text(json.dumps(rec,indent=2)+"\n",encoding="utf-8")
    return rec
