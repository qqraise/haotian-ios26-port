# C2 sensor RAM disk host staging（2026-12-24）

- Source tree: `.tmp/local-inputs/sensors/tree` (local only; 508 files: vendor 5, odm 77, persist 426).
- Build command (actual executed):
  `python3.14 haotian-port/launchd-jobs/build_ramdisk.py --ramdisk .tmp/local-inputs/work/ramdisk-services-sb26.apfs --stock-cache .tmp/local-inputs/stock-ios26/launchd.plist --features .tmp/local-inputs/stock-ios26/Domain --mkapfs .tmp/local-inputs/hackios-xnu-userland/tools/apfs/mkapfs.py --sensors-dir .tmp/local-inputs/sensors/tree --output .tmp/local-inputs/work/ramdisk-sensors-host-test.apfs`
- Result: 10,555,392 bytes; sha256 `398bd67d17c222f53fcc1c40e17ffc475c38b26afc7c78829b5dfe3e79003909`;
  560 jobs registered, 0 added, 0 firmware files, **508 sensor files**; all read back equal;
  `etc/var.skel` = 10,269 bytes / 188 lines (13 new sensor directory lines).
- Mechanism: sensor files are placed in RAM disk `/fw/<android-relative-path>`; the existing
  `annibale_tftp.inc::tftp_try_adsp_readonly()` fallback serves them; 13 directory lines are added
  under `/private/var/annibale/...` in `etc/var.skel`. No kernel change.
- Host tests: `python3.14 haotian-port/launchd-jobs/test_restore_jobs.py <mkapfs.py>` -> 7 tests OK.
- Not yet done: no phone run; no UI/sensor reading verification; do not commit sensor files.
