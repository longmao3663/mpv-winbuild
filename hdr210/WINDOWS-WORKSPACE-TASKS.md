# Windows task isolation and bounded QA builds

The Windows commands use the same workspace root and `build.py` facade as Linux.
Windows remains **QA/development-only**. Neither a task nor a successful QA build
is a FULL/release-qualified product. The release gate stays closed until the
independent native+SDK+app closure, platform tests, dependency provenance and
release-signing/packaging process are qualified.

## Development tasks

Run from PowerShell with the initialized root and a synchronized baseline.
Only make worktrees for repositories actually being changed:

```powershell
$root = (Resolve-Path .).Path
$entry = "$root\src\mpv-winbuild\build.py"
python -B $entry --root $root task create dv-seek --repos mpv,yuplayer --profile qa
python -B $entry --root $root task list
python -B $entry --root $root plan --task dv-seek --profile qa
```

Task changes must be committed before a build. The task records all eight
baseline revisions, repository overrides, branch, nested revisions and
non-publishable status. Unchanged repos must remain at the exact recorded
baseline; when those repos advance, create a fresh task. Changed repo commits
must descend from their recorded baseline. Git registered worktree identity,
repository common-dir, absolute path, canonical layout, nested checkout and
hidden index flags are inspected. Symlinks and reparse points in managed paths
are refused. Outputs are isolated under
`out/windows-x64/qa/tasks/<name>/`; task receipts do not overwrite baseline
latest pointers. Native and app inputs must use selected repo paths and the
same selected revision map; app builds use a separate checkout.

Existing clean, locally registered worktrees in direct `worktrees/` children
can be grouped without changing branches or merging/pushing anything:

```powershell
python -B $entry --root $root task adopt my-task --repos mpv-winbuild=existing-builder,yuplayer=existing-app --branch build/my-task
```

The exact registered sources must be clean, use the stated branch, descend
from baseline and match pinned nested input identities. This is an explicit
local adoption, not authorization to treat local HEADs as remote revisions.

After the task changes are integrated, task cleanup preflights all source
worktrees; it refuses dirty, hidden-index, unmerged and unknown files. It
preserves task build outputs/receipts. Use the optional branch deletion only
when it is no longer needed:

```powershell
python -B $entry --root $root task clean dv-seek --delete-branch
```

The first Windows implementation does not automatically force-remove nested
source worktrees (libplacebo/libbluray/mpv CivetWeb). They are retained pending
explicit preservation-aware nested cleanup. Source creation clones known
pinned nested objects locally, never silently fetches arbitrary source. A
failed partial task setup is retained for inspection rather than recursively
removed. Direct task directories that were never registered with a manifest
are not managed or deleted.

## Low-resource policy

`--jobs 0` selects the conservative global job limit from CPUs, total RAM and
currently available RAM, leaving 1 GiB for Windows/driver processes and
allowing an estimated 1.5 GiB per compilation job. The cap also applies to
explicit values to avoid accidental simultaneous memory saturation. A 2-core,
8-GiB machine with sufficient available RAM therefore selects 2 jobs; a heavily
loaded machine may select 1. Major native modules and Flutter remain serial
stages, not independent competing high-memory builds. This policy bounds jobs;
it cannot guarantee the peak RAM of arbitrary third-party linker/compiler
commands. Failed jobs retain logs and receipts and do not advance the latest
successful pointer. Do not reuse incomplete object trees or exchange artifacts
between task/profile baselines without an explicit verified cache contract.

## Old workspace retirement

Never remove the old workspace merely because an executable runs. First stop
old-directory consumers; inventory every Git common-dir and linked worktree,
including local refs, shallow repository boundaries, worktree-only commits,
dirty changes, hidden-index files and nested source. Preserve unique local
history with an independently verified `git bundle --all` and SHA-256 in a
private offline archive. A shallow repository requires its original `shallow`
boundary and an independently tested import with that boundary; bundle verify
alone does not prove restoration. Other unique source/test artifacts and
physical-validation evidence require separate archival, including reparse
point targets actually needed. Keep credentials, private source, generated
binaries and raw local evidence out of the public repository. Do not alter
historical receipts to refer to a newer build.

Only after the approved new root alone completes current-source native, SDK,
Flutter and baseline tests, and unique old data passes restore checks, may
legacy removal be considered. Physical HDMI/Dolby success is not inferred
from synthetic tests. Recoverable old output/duplicate dependencies can be
removed after independently verifying no references or unique data; the whole
old root is not automatically deleted by the builder.
