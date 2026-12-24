# C2：感測器（ADSP SSC）host 準備

## 目前盤點（本機 `.tmp/local-inputs/`，不提交）
- 來源：Android `_a` 的 `/vendor/etc/sensors`、`/odm/etc/sensors`、`/mnt/vendor/persist/sensors`
  （先前以唯讀方式打包為 `.tmp/local-inputs/sensors/sensors-config.tar` / `tree/`）。
- 2026-12-24 已用 `adb exec-out su -c 'tar -C / -cf - vendor/etc/sensors odm/etc/sensors mnt/vendor/persist/sensors'`
  唯讀重新提取活動槽 `_a` 並與 `.tmp/local-inputs/sensors/tree` 比對：508 檔、僅 runtime 狀態檔
  `mnt/vendor/persist/sensors/collisionData.txt` 因此前使用更新一行（其餘位元相同），已更新本地 tree；
  手機端未寫入任何檔案。
- 數量與大小（2026-12-24 盤點）：
  - `vendor/etc/sensors/`：5 檔，約 545 KiB
  - `odm/etc/sensors/`：77 檔，約 504 KiB（其中 `odm/etc/sensors/config/json.lst` 列出 90 項，
    實際目錄有 77 檔；其餘由其他 root/尚未抓取項目參照）
  - `mnt/vendor/persist/sensors/`：426 檔，約 516 KiB（含本機校準與 registry cache，**不可提交**）
  - 合計 508 檔，約 1.6 MiB 檔案內容（APFS 映像增加約 3.6 MiB）
- 內核已有 `annibale_sensors_ssc.inc` + `annibale_adsp_fastrpc.inc`；先前的限制是
  1. `pcie=10` 才有 `lowdma`（`aadsp: fastrpc: adsp_mem_heap` 需要）；
  2. `/private/var/annibale` 在資料卷不存在時，`fastrpc: sensors session waits for /private/var/annibale`；
  3. 沒有感測器設定檔，`sensors-ssc: SUID event ... count=0`。

## Host 實作（不碰手機）
- `haotian-port/launchd-jobs/build_ramdisk.py` 新增 `--sensors-dir DIR`：
  - 驗證只含三個 Android 根目錄、拒絕 symlink/路徑逃逸、單檔 ≤16 MiB、總量 ≤64 MiB，
    必須有非空 `vendor/etc/sensors/sns_reg_config` 與 `odm/etc/sensors/config/json.lst`；
  - 將全部檔案以 `/fw/<relative>` 放進 RAM 盤（`/fw/vendor/etc/sensors/...`、
    `/fw/odm/etc/sensors/...`、`/fw/mnt/vendor/persist/sensors/...`）；kernel 既有的
    `annibale_tftp.inc::tftp_try_adsp_readonly()` 可直接服務 `/fw/<relative>`，不需改內核；
  - 在 `etc/var.skel` 建立 `/private/var/annibale` 與可寫的 `/private/var/annibale/persist/sensors/registry/registry`
    目錄，並以 symlink 把 `/private/var/annibale/vendor`、`/private/var/annibale/odm`
    指向 `/annibale/fw/vendor`、`/annibale/fw/odm`（RAM 映像在 flash-root 模式掛在 `/annibale`；
    VFS 沒有 `/fw` 目錄，kernel 的 `annibale_image_file("fw", …)` 則直接讀該映像），
    讓 FastRPC `apps_std` 的 `/vendor/`、`/odm/` 映射可讀取實際設定檔
    （第一次 45 s 上機只建空目錄時，`apps_std` 對 `sns_reg_config`/`json.lst` 全回 ENOENT，見
    [run1 證據](evidence/20261224/device-run1-apps-std-missing.md)；第二次用 `/fw/...` symlink 仍 ENOENT，
    因 `/fw` 不是 VFS 路徑，改用 `/annibale/fw/...`）；
  - 以 `etc/var.skel` 的 `f` 行把 `mnt/vendor/persist/sensors/` 頂層校準檔（`acc_caldata.txt`、
    `lightSensorCali.json`、`gyro_caldata.txt` 等 15 檔）從 `/fw` 複製到可寫資料卷；`registry/`
    由感測器 registry 首次啟動自行解析產生；
  - report JSON 記錄 `sensors` 相對路徑到 SHA256（只在本機 `.tmp` 產生，勿提交）。
- 已使用本機實際 508 檔樹建出 `ramdisk-sensors-host-test.apfs`（10,555,392 B，
  SHA256 `398bd67d17c222f53fcc1c40e17ffc475c38b26afc7c78829b5dfe3e79003909`）：
  508 檔全部讀回一致，`etc/var.skel` 10,269 B（<16 KiB），`/fw/vendor/etc/sensors/sns_reg_config`
  與 `/fw/odm/etc/sensors/config/json.lst` 均存在；本檔案含本機校準，只留 `.tmp`。
- 加入 firmware 的修訂版 `ramdisk-sensors-fw3.apfs`（續用 B5 的 `b5-fw`，508 sensor files＋21 firmware files）：
  18,489,344 B，SHA256 `5dc5d0595744d3714fa125a1133671c63dc1cc62cdc7bcced2850435fcf78c0d`；
  `etc/var.skel` 11,811 B（198 行，仍 <16 KiB）。

## 測試
- `python3.14 haotian-port/launchd-jobs/test_restore_jobs.py <mkapfs.py>`：7 tests OK
  （新增 sensor tree validation 與 whole-ramdisk-with-sensors）。
- `python3.14 haotian-port/launchd-jobs/test_restore_jobs.py`（無 mkapfs 路徑）：4 OK / 2 skipped。

## 實機進度
- **第一輪（2026-12-24，`c2-sensor-run1`，45 s）**：`pcie=10 pcie_power=1`＋`ramdisk-sensors-fw.apfs`
  （`675da001…`）＋`payload-c2-sensors1.bin`（`f6b8b5da…`）成功讓 FastRPC sensors session attach
  （`sensors PD up`、`INIT_ATTACH(sensors)`、`remotectl_open`、`accept` 全部 retval=0），
  `adsp_mem_heap pa=0xccc00000 sz=0xc00000` 成功；但 `apps_std` 對 `/vendor/etc/sensors/sns_reg_config`、
  `/odm/etc/sensors/config/json.lst` 全回 ENOENT（檔案只在 `/fw`，apps_std 只讀 `/private/var/annibale`），
  因此 SUID count=0、Android 正常恢復。證據：[device-run1-apps-std-missing.md](evidence/20261224/device-run1-apps-std-missing.md)。
- **第二輪（`c2-sensor-run2`，60 s）**：把 vendor/odm 以 symlink 指向 `/fw`（VFS 無此目錄）仍 ENOENT；
  persist 14 個頂層校準檔的 `f` 複製已生效。證據：[device-run2-symlink-fw.md](evidence/20261224/device-run2-symlink-fw.md)。
- **第三輪（`c2-sensor-run3`，60 s）：`實機日誌` 通過**。改用 `/annibale/fw/vendor`、`/annibale/fw/odm`
  symlink 後，`apps_std` 成功讀取 `sns_reg_config`、`json.lst` 與各感測器 JSON；SUID 事件
  `registry`/`accel`/`ambient_light`/`proximity` 均 `count=1`，三者訂閱 err=0；收到
  `accel #1..#1800`（`z=-9777 mm/s²`）、`ambient_light lux=0`、`proximity near=0`，且
  `input26` 出現 `ALS service registered (source_flags=0x15)`、`dispatched initial ALS lux=0`、
  `dispatched proximity near=0`。存活 60 s、`android_restored: true`、無 panic。證據：
  [c2-sensor-success.md](evidence/20261224/c2-sensor-success.md)。
- **已知非阻塞殘留**：registry 仍呼叫 `apps_std` ext 33（ftrunc/frename extension）回 ENOSYS，
  未阻擋本次三個感測器資料流；若要持久化完整 registry 輸出，可另立後續。
