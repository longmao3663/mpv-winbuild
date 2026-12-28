"""GET-only HDMI sampling and state changes. No player or display writes."""
import argparse
import datetime
import json
import pathlib
import subprocess
import time

QA = pathlib.Path(__file__).resolve().parents[3] / "qa"
FIELDS = "identity os_timing windows color hdr timing vrr avi output".split()


def trace(rows):
    last = None
    for index, row in enumerate(rows):
        try:
            if not row.get("stable_target") or any(row[k]["status"] != 0 for k in FIELDS):
                raise ValueError("unknown")
            values = {k: row[k]["value"] for k in FIELDS}
            if values == last:
                continue
            t, a = values["timing"], values["avi"]
            print(index, row["local"], row["end_ms"] - row["begin_ms"],
                  values["windows"]["active_mode"], values["hdr"]["mode"],
                  hex(t["status_bits"]), t["name"], values["color"]["colorimetry"],
                  a["colorimetry"], a["extended_colorimetry"], flush=True)
            last = values
        except (ValueError, KeyError, TypeError):
            last = None
            print(index, "UNKNOWN", row.get("local"), flush=True)


def sample(seconds):
    folder = QA / datetime.datetime.now().strftime("yu-v8-sony-%Y%m%d-%H%M%S")
    folder.mkdir()
    print(folder, flush=True)
    end = time.monotonic() + seconds
    with (folder / "samples.jsonl").open("x", encoding="utf8", buffering=1) as log:
        while time.monotonic() < end:
            start = time.monotonic()
            try:
                data = subprocess.check_output([str(QA / "tvled-link-observer-v8.exe"),
                                                "--observe"], timeout=5)
                row = json.loads(data)
            except (subprocess.SubprocessError, OSError, ValueError) as error:
                row = {"error": str(error)}
            row["local"] = datetime.datetime.now().astimezone().isoformat(timespec="milliseconds")
            log.write(json.dumps(row) + "\n")
            yield row
            time.sleep(max(.02, .15 - (time.monotonic() - start)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--read", type=pathlib.Path)
    source.add_argument("--seconds", type=int, choices=range(1, 3601), metavar="1..3600")
    args = parser.parse_args()
    if args.read:
        with args.read.open(encoding="utf8") as log:
            trace(json.loads(line) for line in log if line.endswith("\n"))
    else:
        trace(sample(args.seconds))
