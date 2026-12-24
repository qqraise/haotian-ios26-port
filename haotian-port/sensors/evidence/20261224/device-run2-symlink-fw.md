# C2 sensor second single-variable device run (2026-12-24, 60 s): persist seeds copied; `/fw` symlink target was not a VFS path

## Inputs
- Same image/loader/fingerprint as run 1 (`Mu-haotian-dsu-batt-ab-03.img` `30ee1db2…`, `f61fa44841707782`).
- Kernel: local-CI packed `a7ffe6e4428357e50c45ba80d7403f9582b493bd29803dfc5965398666131ca8`.
- RAM disk: `ramdisk-sensors-fw2.apfs` `8df2b22431879a4e39711778cdfd20025d89b8661aec2e4aed452bfa1754703d`
  - sensor files `/fw/<rel>` (508) + 21 firmware files;
  - `/etc/var.skel` 11,811 B, 198 lines: symlinks `/private/var/annibale/vendor`→`/fw/vendor`,
    `/private/var/annibale/odm`→`/fw/odm`; 14 top-level persist calibration files seeded by `f` lines.
- Payload: `payload-c2-sensors2.bin` `5cf454d910e5533e56f0bcb93257f2c6f6d0b2bf47c69873b0dd4dfec62c924c`.

## Result (host readback of `oem log`)
- `survived_seconds: 60`, `result: returned 1441823 0`, `android_restored: true`; transient RAM data volume.
- Skeleton processed `152 directories, 28 files` → the 14 `f` seed copies succeeded (`files` rose from 14 to 28).
- FastRPC sensors session still attached normally (`INIT_ATTACH(sensors)` retval=0, `apps_std` requests appear).
- `apps_std` still returned ENOENT for `/vendor/etc/sensors/sns_reg_config`, `/odm/etc/sensors/config/json.lst`,
  `oemconfig.so`, `.//lowi//lowi_lp.conf`; SUID events all count=0.
- Cause: the symlink target `/fw/vendor` is not a VFS path in this boot mode. The boot log has no
  `[ ok ] the firmware on /fw` line; the RAM image is mounted at `/annibale` after
  `vfs_switch_root` (`[ ok ] this image back on /annibale`), while firmware reads use kernel
  `annibale_image_file("fw", …)` directly. Next change: symlink to `/annibale/fw/vendor` and
  `/annibale/fw/odm` (and keep the persist `f` seeds).

## Evidence
- `.tmp/local-inputs/work/c2-sensor-run2/final.log` (local, not committed)
- log lines: `152 directories, 28 files`; `apps_std ADSP_LIBRARY_PATH '/vendor/etc/sensors/sns_reg_config' -> 2`;
  `SUID event ... count=0`.
