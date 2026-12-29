# Separate explicit Windows release gate (P5)

Development builds remain green directories, without ZIP, installer, signing or
publication. Only the separate `windows_release.py check` or explicit
`windows_release.py create` can enter the formal portable path. Example
argument structure (local values supplied by the release reviewer):

```
python -B windows_release.py check --app-source <clean-source> --bundle <full-runner> --sdk <formal-pinned-sdk> --receipt <trusted-full-receipt.json> --receipt-sha256 <independently-trusted-sha256> --evidence-root <reviewed-evidence-directory>
```

For a qualified release, replace `check` with `create` and add
`--output <existing-separate-staging-directory>`. No upload or signing is
performed. The explicit SHA must originate independently from the trusted
release reviewer, not from hashing an arbitrary candidate receipt and marking
it approved. This is an integrity gate, not an authenticity or attestation
issuer; it never manufactures qualification evidence.

The schema `yu-windows-full-release-qualification` version 1 requires full
profile, windows-x64, passed state, publishable=true, all eight exact source
revisions, exact bundle and SDK inventories, SDK manifest hash, and seven
independently reviewed proof files (named by the `EVIDENCE` constants in the
module): clean-PC cold start, manual upgrade/rollback, offline baseline,
license review, signed TV-led helper cohort, physical TV-led recovery, and
source-build receipt. Their file hashes, identity, passing result, source
revisions and bundle/SDK identities must match. Real hardware or clean-PC
evidence must originate from the appropriate tests; synthetic tests cannot
substitute for them. The ordinary QA marker, QA SDK, unpassed or untrusted
receipt, mutation or absent evidence are rejected before packaging.

The module delegates to the existing app's actual `manual_portable.py`
formal SDK verifier and inventory, then (only for explicit create) its
formal package generator and extractor, verifying real sidecar and archive
contents and expected refusal to overlay an existing version. This does not
replace the separate installer identity validation, code-signing requirements
or real cold-start/rollback execution. No private key access.

## Current qualification status

Blocked. The present checked-in formal Windows lock retains a historical mpv
and libplacebo revision, has no libbluray source pin, and explicitly marks
TV-led false. The ordinary current-job SDK/app marker is QA-only; the full
source receipt and signed/helper/physical/clean-PC acceptance evidence do not
exist. The old formal release allowlist also requires independent review for
new TV-led helper paths. No valid release can be inferred from the new
development build or a local successful dry run. Future formal qualification
must update/review its genuine pins and allowlist and pass the actual gate.

Nine synthetic qualification tests exercised receipt, SDK notice, bundle
mutation, QA refusal, missing/failed evidence and cross-version rollback
evidence mismatch. The pre-existing actual Windows portable fixture tests
(11 passed) cover checksum, safe extraction and version/overlay handling.
Tests do not authorize packaging the current runner or establish fresh-PC
physical playback. Raw evidence and generated fixture assets remain local.
