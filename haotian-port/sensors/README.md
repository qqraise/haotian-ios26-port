# C2：感測器（ADSP SSC）host 準備

## 目前盤點（本機 `.tmp/local-inputs/`，不提交）
- 來源：Android `_a` 的 `/vendor/etc/sensors`、`/odm/etc/sensors`、`/mnt/vendor/persist/sensors`
  （先前以唯讀方式打包為 `.tmp/local-inputs/sensors/sensors-config.tar` / `tree/`）。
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
    `annibale_tftp.inc::tftp_try_adsp_readonly()` 已優先查 `/fw/<Android 相對路徑>`，不需改內核；
  - 在 `etc/var.skel` 加入 `/private/var/annibale/{vendor,odm,persist}/...` 目錄（13 行），
    讓 FastRPC sensors session 的 `adsp_fastrpc_sns_start()` 能開始，不覆蓋既有 `/private/var`；
  - report JSON 記錄 `sensors` 相對路徑到 SHA256（只在本機 `.tmp` 產生，勿提交）。
- 已使用本機實際 508 檔樹建出 `ramdisk-sensors-host-test.apfs`（10,555,392 B，
  SHA256 `398bd67d17c222f53fcc1c40e17ffc475c38b26afc7c78829b5dfe3e79003909`）：
  508 檔全部讀回一致，`etc/var.skel` 10,269 B（<16 KiB），`/fw/vendor/etc/sensors/sns_reg_config`
  與 `/fw/odm/etc/sensors/config/json.lst` 均存在；本檔案含本機校準，只留 `.tmp`。

## 測試
- `python3.14 haotian-port/launchd-jobs/test_restore_jobs.py <mkapfs.py>`：7 tests OK
  （新增 sensor tree validation 與 whole-ramdisk-with-sensors）。
- `python3.14 haotian-port/launchd-jobs/test_restore_jobs.py`（無 mkapfs 路徑）：4 OK / 2 skipped。

## 尚未做（實機前）
- 尚未重新從手機唯讀核對 `.tmp/local-inputs/sensors` 是否為最新 active slot 檔案；
- 尚未把 `--sensors-dir` 與 Wi-Fi firmware (`--fw-dir`) 合併打包感測器實機載荷；
- 尚未上機觀察 `fastrpc: sensors session` 是否 attach、`sensors-ssc` SUID count 是否 > 0。
- 實機第一輪單變因：使用已驗證本地核心 `a7ffe6e4…` + 含 `--sensors-dir` 的
  `ramdisk-services + fw + sensors`，payload 保持 `pcie=10 pcie_power=1`，另記錄
  `fastrpc` / `sensors-ssc` / `annibale-tftp` 日誌；**不開** `sensors_hw_i2c=`、`sensors_probe=`、
  `sensors_scan=`，不動 GPIO36–39/48–51/74。
