#!/usr/bin/env python3
"""Verify the shareable report never turns capability declarations into test results."""
import argparse
import json
from pathlib import Path


def verify(j, leanback, vulkan, jni_abi):
    assert j["schema"]=="hdr210-tv-readiness-v1" and j["scope"]=="capability_query_only"
    env=j["environment"]
    assert env["android_sdk"]>=24 and isinstance(env["supported_abis"],list)
    abi=env["jni"]
    assert abi["abi"] in env["supported_abis"] and abi["abi"]==jni_abi
    assert abi["pointer_bits"]==(64 if env["process_is_64_bit"] else 32)
    assert env["android_tv_leanback_declared"] is leanback
    for k in ("decode","p010_output","ahb_import","present","hdr_output","4k60"):
        assert j["actual"][k]=="not_tested",k
    assert not j["actual"]["logical_device_created"] and not j["actual"]["codec_created"]
    assert j["display"]["status"] in ("advertised","unknown")
    assert j["app_probe_surface"]["presentation"]=="not_tested"
    for s in j["route_assessment"].values():
        assert s in ("advertised","unsupported","unknown"),s
    def private(o):
        if isinstance(o,dict):
            for k,v in o.items():
                assert k.lower() not in (
                    "serial","serial_number","android_id","advertising_id","imei","imsi","mac",
                    "mac_address","wifi_ssid","ssid","ip","ip_address","hostname","account",
                    "android_fingerprint","build_fingerprint","device_uuid","driver_uuid",
                    "file_path","absolute_path","user_name"),k
                private(v)
        elif isinstance(o,list):
            for v in o: private(v)
        elif isinstance(o,str):
            assert not o.startswith(("/data/","/sdcard/","/storage/","/home/")),o
    private(j)
    codec=j["mediacodec"]
    if "hevc_decoders" in codec:
        assert codec["decoder_started"]=="not_tested"
        for d in codec["hevc_decoders"]:
            if d["status"]!="advertised": continue
            assert "profiles_levels" in d and len(d["requested_sizes_and_rates"])==10
            assert d["performance_points"]["status"] in ("advertised","unsupported","unknown")
            for req in d["requested_sizes_and_rates"]:
                if req["main10_explicit_p010_candidate"]=="advertised":
                    assert env["android_sdk"]>=33 and d["color_format_54_listed"] and d["main10_family_profiles"]
                    assert req["size_rate"]==req["exact_main10_color_54_query"]=="advertised"
    vk=j["vulkan"]
    devices=vk.get("devices",[])
    assert vk["status"] in ("advertised","unsupported","unknown")
    if vulkan=="positive":
        assert vk["status"]=="advertised" and devices
        assert vk["instance_vk_result"]==vk["physical_devices_vk_result"]==vk["surface_vk_result"]==0
        assert j["app_probe_surface"]["actual_width"]==384 and j["app_probe_surface"]["actual_height"]==128
        for d in devices:
            assert d["limits"]["shared_bytes"]>=0 and d["queues"]
            roles={f["role"]:f for f in d["formats"]}
            assert roles["tv2_histogram"]["image_type"]==0 and roles["tv2_histogram"]["required_extent"]==[293,1]
            assert all(r in roles for r in ("y_upload","uv_upload","lut_linear","motion","rgb_linear","rgb_output","history","rg_coefficients_0","rgba_coefficients_x"))
            assert all(v=="not_tested" for v in d["actual"].values())
            if d["sdr_wsi_candidate"]=="advertised":
                w=d["wsi"]
                assert d["offscreen_candidate"]=="advertised" and w["same_graphics_compute_present_family"]
                assert w["EXT_surface_maintenance1"] and w["EXT_swapchain_maintenance1"] and w["maintenance1_feature"]
                assert w["sdr_pair"]
    if vulkan=="negative":
        assert vk["status"] in ("unsupported","unknown") and not devices, "expected no Vulkan physical device"
        assert j["route_assessment"]["fixed_g5_offscreen"] in ("unsupported","unknown")
        assert j["route_assessment"]["fixed_g5_sdr_wsi"] in ("unsupported","unknown")
        assert codec["status"] in ("advertised","unsupported"), "non-Vulkan codec section must still finish"
    print(f"PASS scope-only report; API={env['android_sdk']}, ABI={abi}, leanback={leanback}, "
          f"Vulkan status={vk['status']}, physical devices={len(devices)}, routes={j['route_assessment']}")


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("report",type=Path)
    p.add_argument("--leanback",type=int,choices=(0,1),required=True)
    p.add_argument("--vulkan",choices=("positive","negative","any"),default="any")
    p.add_argument("--jni-abi",default="x86_64")
    a=p.parse_args()
    verify(json.loads(a.report.read_text()),bool(a.leanback),a.vulkan,a.jni_abi)


if __name__=="__main__":
    main()
