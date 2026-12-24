# M0 標準 Linux MHI host 對齊（主機編譯通過，未鏈入／未上機）

日期：2026-12-24
狀態：**M0 完成（主機測試＋主機編譯）**；M1 實機未做，B4 維持「未通過」。
依據：`haotian-port/wifi-mainline/EXPLORATION-20261224.md`；Linux MHI host 鎖定版本同既有 `Ath12kWifi` 的 Linux `7.0.14`（`VERSION=7.0.14`，tarball SHA256 `de9999b784d2293f00d39c62d8f92a08ab8a54bc4e80ffd250a0c09cb07a0f98`）。

## 做了什麼（全部由 `apply_kernel.py` 錨點替換／複製，不提交內核原始碼）

| 檔案 | 變更 |
|---|---|
| `haotian-port/wifi-mainline/lx_mhi.c` | 新增 `wifi/lx` 平台層：PEACH (`0x110e`) 以 Linux 標準 MHI host API 做 `mhi_register_controller` → `mhi_prepare_for_power_up` → `mhi_sync_power_up`；用 Mainline 同一個 `ath12k_wifi7_mhi_config_wcn7850`（IPCR 20/21、64 elements、event ring 32/256、`buf_len=8192`、`timeout_ms=2000`）；poll IRQ/tasklet 驅動 MHI 狀態機；註冊 `IPCR` MHI driver，`mhi_prepare_for_transfer` 後 queue 64 個 8 KiB DMA RX buffers，接到既有 `annibale_qrtr`（`lx_os_qrtr_attach/input`）。 |
| `haotian-port/wifi-mainline/lx_mhi.h` | `lx_mhi_power_up/power_down` 宣告。 |
| `haotian-port/wifi-mainline/lx_mhi_compat.h` | MHI 需要的 LinuxKPI 小介面（`struct bus_type`、`mhi_device_id`、`IRQF_NO_SUSPEND`、`read_lock_bh` 等）。 |
| `haotian-port/wifi-mainline/patches/include-linux-mhi-host.patch` | 對 FreeBSD 15.1 LinuxKPI 的 Wi-Fi overlay 補丁：無 class 裝置的最小 device/driver 支援、log 改 `printf`、`kobject_uevent_env`/sysfs no-op、`__vmalloc` 走 `lkpi_kvmalloc`。 |
| `haotian-port/wifi-mainline/apply_kernel.py` | 套用上述檔案並修改 kernel tree：`tools/mk-ath12k.sh` 從已鎖 Linux tar 解出 `drivers/bus/mhi/host/{init,main,pm,boot}.c`＋`include/linux/mhi.h` 並編進 `ath12k.o`（trace.h 換成空 trace stub）；`wifi/lx/ath12k/lx_pci.c` 只在 PEACH 分支走 `lx_mhi_power_up/down`（K90 保留 `lx_os_rproc_boot()`）；`annibale_lx.c/.h` 加 QRTR bridge；`mhi_pcie.c` 的 `mhi_pcie_radio_file()` 加 `amss.bin`→`amss20.bin`/`amss.bin` 映射。 |
| `haotian-port/wifi-mainline/test_apply_kernel.py` | 主機測試：冪等性、完整套用結果、缺錨點／改回舊值拒絕、MHI 使用 `ath12k_wifi7_mhi_config_wcn7850` 且無舊手寫 channel 設定。 |

## 主機驗證（2026-12-24）

- `/opt/homebrew/bin/python3 haotian-port/wifi-mainline/test_apply_kernel.py`：3 tests OK。
- 以乾淨的 `hackios-xnu-kernel-local` 實際檔案（含 sensor-wifi 狀態，暫存目錄 `.tmp/local-inputs/work/wifi-mainline-apply-test`）套用 `apply_kernel.py` 後，從 **全新解壓** 的 Linux 7.0.14／FreeBSD 15.1 源碼執行 `bash tools/mk-ath12k.sh` 成功：
  - `mk-ath12k.sh: out/ath12k.o: 643666 bytes of code and data from 33 of the driver's files; 1 functions of the others are stubs (out/stubs.txt); asks the kernel for 50 names`
  - stub 僅既有 `ath12k_wifi7_pci_init`；`nm` 確認 `_mhi_register_controller`、`_mhi_prepare_for_power_up`、`_mhi_sync_power_up`、`_mhi_prepare_for_transfer`、`_mhi_queue_buf`、`_lx_mhi_power_up`、`_lx_mhi_power_down`、`_lkpi_request_irq`、`_tasklet_schedule` 均在 object 中；字串含 `lx-mhi:`／`mhi_register_controller failed` 等。
  - 本機暫存 object：`xnu-deps/build/ath12k/out/ath12k.o` SHA256 `4bf7a9c4af63ab52f5218635486f626edc9eb74965f0074975a971d0bd44bb4b`（測試樹路徑不同，CI hash 會不同）。
- overlay SHA256：`lx_mhi.c` `d57ec19b7d9b2bd94b6f726fac94422672b67bf237f75f44f8895ead130c2a2c`；`lx_mhi.h` `728fbfde9456991666c9698eebd29e6fbf1c129a7a35ddf80a60a7c3fb9c390e`；`lx_mhi_compat.h` `310bed52754994682ca12de1c0a1f833fcfd881f7edc08d8f2297e74e1f84c8f`；patch `959b1ffffa644ed6b4046bbcc2464afcb1050901a2d5d181200521a3353b3a0b`。
- 舊棧回歸檢查（主機）：`test_boot_split.py`、`test_mhi_layout.py` 針對舊 `mhi_pcie_fw.c` 的測試仍保留；本次未改其內容。

## 限制／下一步

- 本次沒有把新 object 鏈進最終內核映像，也沒有上機；**M1 尚未執行**。
- 目前分支的 CI `kernel.yml` 在階段 3a 會把 `build-macos.sh` 的 Wi-Fi object 換成 `unixnu-ath12k.o`（另一條完整棧路線）；本 M0 新增的 CI 步驟只做本 object 的主機編譯驗證，不會改變該最終映像。要做 M1 單一變因上機，需另外產出「套用本 overlay、仍鏈舊 `ath12k.o`」的 kernel／payload（或由用戶決定是否切回此路線）。
