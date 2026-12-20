"""Single release configuration policy for standalone Windows and Linux mpv."""
import hashlib
import json
import re
from pathlib import Path

POLICY_FILE = Path(__file__).with_name("standalone-player.profile.json")
_PROFILES = {"windows-d3d11", "windows-vulkan", "linux-vulkan"}
_OPTION = re.compile(r"[a-z][a-z0-9-]*")
_REPEATABLE = {"watch-later-options-remove"}
_UNSAFE_OPTIONS = {"include", "profile", "script", "scripts", "input-conf", "config-dir",
                   "script-opts", "input-ipc-server"}


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"Duplicate standalone profile key: {key}")
        result[key] = value
    return result


def _validate_options(options):
    if not isinstance(options, dict):
        raise ValueError("Standalone profile options must be an object")
    for key, value in options.items():
        if not _OPTION.fullmatch(key) or key in _UNSAFE_OPTIONS:
            raise ValueError(f"Unsafe standalone profile option: {key}")
        if isinstance(value, list):
            if key not in _REPEATABLE or not value or not all(isinstance(v, str) for v in value):
                raise ValueError(f"Unexpected repeated option: {key}")
            if len(value) != len(set(value)):
                raise ValueError(f"Duplicate repeated option value: {key}")
            values = value
        else:
            values = [value]
        if not all(isinstance(v, str) and v.strip() == v and not re.search(r'[\r\n\x00"]', v)
                   for v in values):
            raise ValueError(f"Unsafe standalone profile value: {key}")


def load_policy():
    policy = json.loads(POLICY_FILE.read_text(encoding="utf-8"), object_pairs_hook=_unique)
    if (not isinstance(policy, dict) or policy.keys() != {"schema", "defaults", "windows", "profiles"}
            or type(policy["schema"]) is not int or policy["schema"] != 1
            or not isinstance(policy["profiles"], dict) or policy["profiles"].keys() != _PROFILES):
        raise ValueError("Unknown standalone profile schema or platform set")
    for options in [policy["defaults"], policy["windows"], *policy["profiles"].values()]:
        _validate_options(options)
    for name in _PROFILES:
        _entries(policy, name)
    return policy


def _entries(policy, name):
    if name not in _PROFILES:
        raise ValueError(f"Unknown standalone profile: {name}")
    layers = [policy["defaults"]]
    if name.startswith("windows-"):
        layers.append(policy["windows"])
    layers.append(policy["profiles"][name])
    effective = {}
    for options in layers:
        repeated = effective.keys() & options.keys()
        if repeated:
            raise ValueError(f"Repeated standalone option in {name}: {sorted(repeated)}")
        effective.update(options)
    return effective


def _render(policy, name):
    result = [f"# Generated from standalone-player.profile.json: {name}"]
    for key, value in _entries(policy, name).items():
        values = value if isinstance(value, list) else [value]
        for option_value in values:
            if "#" in option_value:
                option_value = f'"{option_value}"'
            result.append(f"{key}={option_value}")
    return "\n".join(result) + "\n"


def render_config(name):
    return _render(load_policy(), name)


def profile_signature(name):
    policy = load_policy()
    canonical = json.dumps(policy, ensure_ascii=False, sort_keys=True,
                           separators=(",", ":")).encode("utf-8")
    return {"schema": policy["schema"], "name": name,
            "configuration_sha256": hashlib.sha256(_render(policy, name).encode("utf-8")).hexdigest(),
            "policy_sha256": hashlib.sha256(canonical).hexdigest()}
