#!/usr/bin/env python3
"""Fetch or verify the pinned libplacebo snapshot for the Windows 7.420 SDK."""
import argparse
import json
from pathlib import Path
import subprocess


LOCK = Path(__file__).with_name("libplacebo-420.lock.json")


def git(*args):
    return subprocess.check_output(["git", *map(str, args)], text=True).strip()


def checkout_revision(path):
    # Git otherwise searches a parent repository when a submodule is absent.
    root = Path(git("-C", path, "rev-parse", "--show-toplevel"))
    if root.resolve() != path.resolve():
        raise ValueError(f"Not a Git checkout root: {path}")
    return git("-C", path, "rev-parse", "HEAD")


def verify(dest, lock):
    if checkout_revision(dest) != lock["commit"]:
        raise ValueError(f"libplacebo HEAD differs from {lock['commit']}")
    for path, revision in lock["submodules"].items():
        entry = git("-C", dest, "ls-tree", "HEAD", "--", path)
        if entry != f"160000 commit {revision}\t{path}":
            raise ValueError(f"Unexpected gitlink for {path}")
        sub = dest / path
        if checkout_revision(sub) != revision:
            raise ValueError(f"{path} HEAD differs from {revision}")
        if git("-C", sub, "status", "--porcelain", "--untracked-files=no"):
            raise ValueError(f"Tracked changes in {path}")
    if git("-C", dest, "status", "--porcelain", "--untracked-files=no",
           "--ignore-submodules=untracked"):
        raise ValueError(f"Tracked changes in {dest}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--verify-only", action="store_true",
                        help="check an existing checkout without downloading")
    args = parser.parse_args()
    dest = args.destination.resolve()
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    try:
        if not args.verify_only:
            if dest.exists():
                raise ValueError("Destination already exists; use a new path or --verify-only")
            dest.parent.mkdir(parents=True, exist_ok=True)
            git("init", "--quiet", dest)
            git("-C", dest, "remote", "add", "origin", lock["repository"])
            git("-C", dest, "fetch", "--no-tags", "--depth=1", "origin", lock["commit"])
            git("-C", dest, "checkout", "--detach", lock["commit"])
            git("-C", dest, "submodule", "update", "--init", "--depth=1", "--",
                *lock["submodules"])
        verify(dest, lock)
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"libplacebo source not verified: {exc}\n")
    print(f"libplacebo {lock['version']} {lock['commit']}: verified "
          f"{len(lock['submodules'])} submodules in {dest}")


if __name__ == "__main__":
    main()
