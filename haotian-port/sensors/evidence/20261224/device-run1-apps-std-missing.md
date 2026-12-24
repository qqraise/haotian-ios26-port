# C2 sensor first single-variable device run (2026-12-24, 45 s): session attaches, apps_std reads miss `/fw`

## Inputs
- Image: `Mu-haotian-dsu-batt-ab-03.img` `30ee1db2f413c4319ee816b3abfa9836435dd5a1b749b3f9a2f3a3e43c48eecd`
- Loader: `dsu-batt-ab-03`, DSU fingerprint `f61fa44841707782`, Android slot `_a`.
- Kernel: local-CI packed `a7ffe6e4428357e50c45ba80d7403f9582b493bd29803dfc5965398666131ca8` (source `7041f81b…`).
- RAM disk: `ramdisk-sensors-fw.apfs` `675da001bf130909c354321c3470dfd44e262387ff3af41bcb62b8fcbbc734b6` (560 jobs, 21 firmware files, 508 sensor files; old staging: files only under `/fw`, empty `/private/var/annibale/...` dirs).
- Payload: `payload-c2-sensors1.bin` `f6b8b5da3e789aa58f279f778bbc00c1c8f69176140a955bd32cd9ada0a3020b` (`--wifi --wifi-mac-file … --return-after 0`; cmdline contains `pcie=10 pcie_power=1 wifi_mlo=1 wifi_station=1` and `wifi_mac=@factory`; no `sensors_hw_i2c`, `sensors_probe`, `sensors_scan`, no `modem`, `battery_readonly=1`).

## Result (host readback of `oem log`)
- `survived_seconds: 45`, `result_after_stop: result: returned 1441823 0`, `android_restored: true`.
- Data volume mode was transient RAM this boot (`DATA-VOLUME-MODE: TRANSIENT RAM`); `/private/var/annibale` data-volume dirs were created.
- The sensors FastRPC session **attached** (`sensors PD up`, `INIT_ATTACH(sensors)`, `sensors remotectl_open`, `sensors adsp_default_listener_register`, `sensors adsp_listener_init2` all retval=0) and `adsp_mem_heap pa=0xccc00000 sz=0xc00000` succeeded under `pcie=10`.
- But `apps_std` reads returned ENOENT for every sensor path, because files were only under `/fw` while `annibale_adsp_apps_std.inc` maps Android `/vendor/`→`/private/var/annibale/vendor/`, `/odm/`→`/private/var/annibale/odm/`, `/mnt/vendor/persist/`→`/private/var/annibale/persist/`:
  - `aadsp: fastrpc: apps_std ADSP_LIBRARY_PATH '/vendor/etc/sensors/sns_reg_config' -> 2`
  - `aadsp: fastrpc: apps_std stat '/odm/etc/sensors/config/json.lst' -> 2`
  - `aadsp: fastrpc: apps_std ADSP_LIBRARY_PATH 'oemconfig.so' -> 2`
  - `sensors-ssc: SUID event ... count=0` for all four types.
- Conclusion: single-variable failure is host staging, not ADSP/FastRPC (`store_ready` now passes). Next fix: expose `/fw/vendor` and `/fw/odm` to apps_std with data-volume symlinks in `etc/var.skel`, keep persist real/writable, and seed persist top-level calibration files from `/fw` with `f` lines (no kernel change).

## Evidence
- `.tmp/local-inputs/work/c2-sensor-run1/final.log` (local, not committed)
- log lines quoted above; exact command run:
  `HAOTIAN_SERIAL=d9d6087f boot_autolock_monitor.py --image … --payload payload-c2-sensors1.bin --loader-version dsu-batt-ab-03 --fingerprint f61fa44841707782 --seconds 45 --initial-delay 30 --step 10 --keep-every 15 --out …/c2-sensor-run1`
