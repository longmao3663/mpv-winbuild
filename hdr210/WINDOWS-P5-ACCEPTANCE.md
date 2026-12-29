# Windows build optimization: baseline acceptance split (P5)

Use `windows_acceptance.py --help` from the build repository to rerun the
applicable offline subset against a **successful current native QA receipt**.
Pass the actual selected mpv/CB1/YU Player source checkouts, current job,
corresponding app job for W01/W02, and an independent local synthetic fixture
directory. The script checks revisions, SDK hashes and fixture provenance, then
writes a new local machine receipt and raw test logs. It never enables HDMI
signal changes, asks for a movie, executes an installation helper or publishes
a release.

| Baseline | Applicable current QA subtest | Remaining outside offline QA |
|---|---|---|
| C32/W18 | Windows portable package fixture contracts, checksum/overlay/refusal tests; no real release package | Relocation of actual runner, new clean PC, Chinese assets, real updater-free behavior |
| W01 | Exact same-job SDK and installed app DLL/probe/notice SHA, x64 runner, actual DV ABI, static installer identity and real release validators' expected QA rejection | Authenticated TV-led helpers, formal InstallHelper, signing, full release lock and install test |
| W02 | Windows/TV-led/CB1/refresh targeted Flutter files and bundle/portable gates | Entire Flutter test library, physical refresh and GUI |
| W19 | Existing dual-layer native decoder regression, 13 exact-frame receipts, live preference/EL-off; null VO/AO | Actual film/full-session presentation and performance |
| W20 | Existing real D3D11 offscreen render API transfer proof for software/copyback/stage/native | Picture equivalence beyond exact hashes or explicit tolerance analysis, physical wire |
| W21 | Existing FEL scalar oracle: 3 positives and deliberate CbCr/phase faults; exact five-frame arithmetic/carrier/metadata | Physical Dolby Vision signaling, display restore, continuous video |

### Initial test record

- SDK contract 10/10 passed using temporary PE fixtures on Windows, including
  a stale ffprobe rejection when validating the installed bundle.
- For current YU Player QA SDK integration, Windows portable contract tests
  selected by the script passed 11/11. Running the *entire* existing
  manual_portable Python suite on Windows gave 21 passing, 1 failure, 1 error.
  The untouched baseline reproduced the same failure and error:
  `test_linux_full_receipt_rejects_mutation_mode_and_inventory` (POSIX mode
  mutation not represented by Windows) and `test_linux_dv_archive_round_trip`
  (missing POSIX executable permission). Neither is claimed as Linux success;
  repeat both in the Linux environment.
- W19/W20/W21 inputs are locally generated synthetic coded pictures with
  public test RPU. Use a copied source provenance manifest and verify the
  original SHA-256 and byte length, not filenames alone. The new workspace
  can use a local migrated fixture set without a legacy workspace dependency.
- W01/W02/W19/W20/W21 must still be run on a newly successful native job before
  claiming current candidate acceptance; the script and prior historical
  successes do not substitute for that execution.

Ordinary development output and formal release are different contracts:
`verify_identity_contract.dart` without a bundle verifies source identity,
while `verify_bundle_contract.dart` and `verify_identity_contract.dart` with
a bundle actually require exactly one native install helper at its root,
matching PE machine, x64 libmpv/libmadvr and no forbidden legacy helper/ANGLE
libraries. They are not bypassed. A normal updater-free QA runner is
intentionally ineligible as that installation bundle and as a publishable
manual portable release. If the real release validators refuse for another
reason, W01 cannot report even its expected-negative subset as passing.
Signed physical helper integration and its authenticated admission still
need independent verification (DV-18).

Raw logs, private source paths and fixture bytes stay local; do not commit
them. No exact test result is inferred from a historical job or file name.
