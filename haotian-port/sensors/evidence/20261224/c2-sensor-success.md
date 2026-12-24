# C2 感測器實機成功（2026-12-24，60 s，`實機日誌`）

## 輸入與單一變因
- 映像：`Mu-haotian-dsu-batt-ab-03.img` `30ee1db2f413c4319ee816b3abfa9836435dd5a1b749b3f9a2f3a3e43c48eecd`
- Loader：`dsu-batt-ab-03`；DSU 指紋 `f61fa44841707782`；Android 活動槽 `_a`。
- 內核：本地 CI packed `a7ffe6e4428357e50c45ba80d7403f9582b493bd29803dfc5965398666131ca8`（源 `7041f81b…`；未改內核，沿用 B3/B5/C1 核心）。
- RAM 盤：`ramdisk-sensors-fw3.apfs` `5dc5d0595744d3714fa125a1133671c63dc1cc62cdc7bcced2850435fcf78c0d`
  （560 jobs、21 firmware files、508 sensor files；`etc/var.skel` 11,811 B / 198 行）。
  - `/fw/<Android 相對路徑>` 放全部 508 檔（TFTP fallback 可用）；
  - `/private/var/annibale/vendor`→`/annibale/fw/vendor`、`/private/var/annibale/odm`→`/annibale/fw/odm`
    （FastRPC `apps_std` 讀到本機設定；`/fw` 不是 VFS 路徑，故指向 `/annibale/fw`）；
  - 可寫 `/private/var/annibale/persist/sensors/registry/registry`；14 個 persist 頂層校準檔以 `etc/var.skel`
    的 `f` 行由 `/fw` 複製。
- 載荷：`payload-c2-sensors3.bin` `10193f0b225c448b984e3d3805d81ff48ebd506fb5d0e53d595dc37c36a47bdf`
  （`--wifi --wifi-mac-file … --return-after 0`；cmdline `pcie=10 pcie_power=1 wifi_mlo=1 wifi_station=1 …`；
  無 `sensors_hw_i2c=`、`sensors_probe=`、`sensors_scan=`、`modem=`；保留 `battery_readonly=1`）。
- 監控：`HAOTIAN_SERIAL=d9d6087f boot_autolock_monitor.py --image … --payload payload-c2-sensors3.bin
  --loader-version dsu-batt-ab-03 --fingerprint f61fa44841707782 --seconds 60 --initial-delay 30
  --step 10 --keep-every 15 --out …/c2-sensor-run3`。

## 結果（`t0050.log` / `t0030.log` 全文；`final.log` 只保留最後一段日誌）
- 存活 `survived_seconds: 60`、`result: returned 1441823 0`、`android_restored: true`，無 panic/hang。
- `pcie=10` 提供 `adsp_mem_heap pa=0xccc00000 sz=0xc00000`；FastRPC sensors session 完成
  `INIT_ATTACH(sensors)`、`sensors remotectl_open`、`sensors adsp_listener_init2` 全部 retval=0。
- `apps_std` 成功讀取本機設定（透過 `/annibale/fw` symlink）：`/vendor/etc/sensors/sns_reg_config`、
  `/odm/etc/sensors/config/json.lst`、`sm8750_default_sensors.json`、`sm8750_tcs3720_fb.json`、
  `sm8750_lsm6dsv_0.json` 等，並在 `/mnt/vendor/persist/sensors/registry/registry` 寫入暫存/解析檔。
- SUID 事件（第二次更新，全部非零）與訂閱：
  ```
  sensors-ssc: SUID event "registry" count=1 first=0xe12754a7007f2759:5e2541b4701e2275
  sensors-ssc: SUID event "accel" count=1 first=0xb63ac47c6205c896:62423255df21eb32
  sensors-ssc: SUID event "ambient_light" count=1 first=0xc2d1027d4ce4a28d:0f4f43fa1c39c89f
  sensors-ssc: SUID event "proximity" count=1 first=0xe0e3f71b5a4bfff2:a71635f1cc35dede
  sensors-ssc: subscribed ambient_light (on-change) err=0
  sensors-ssc: subscribed proximity (on-change) err=0
  sensors-ssc: subscribed accel (stream 5 Hz) err=0
  ```
- 實際資料事件與用戶態分派：
  ```
  sensors-ssc: accel #1 x=-124 y=-90 z=-8652 mm/s^2 status=0
  sensors-ssc: accel #2 x=-119 y=-110 z=-9777 mm/s^2 status=0
  sensors-ssc: accel #4 x=-114 y=-105 z=-9777 mm/s^2 status=3
  sensors-ssc: accel stream config: 30 Hz / 60 Hz
  sensors-ssc: proximity near=0 raw_adc=0 status=3
  sensors-ssc: ambient_light lux=0 raw=0 status=3 (n=4)
  sensors-ssc: accel #1200 x=-124 y=-110 z=-9777 mm/s^2 status=3
  input26: dispatched proximity near=0 (mode=0)
  input26: ALS service registered (source_flags=0x15)
  input26: dispatched initial ALS lux=0
  input26: dispatched proximity near=0 (mode=0x1)
  ```
- 殘留：日誌仍有 `apps_std handle 0x10 method 31 (ext 33) ... ENOSYS`（registry 的 ftrunc/ftruncate
  extension 路徑未實作；目前未阻擋感測器載入與資料流），可另列非阻塞後續；本次不改內核。
- 層級：`實機日誌`（三類感測器事件與 `input26` dispatch 已出現；UI 旋轉/亮度外觀未另做人工截圖）。

## 事前失敗輪（已封存）
- Run 1：`device-run1-apps-std-missing.md`（只建空目錄，`apps_std` ENOENT）。
- Run 2：`device-run2-symlink-fw.md`（symlink 指向不存在的 VFS `/fw`，仍 ENOENT）。
