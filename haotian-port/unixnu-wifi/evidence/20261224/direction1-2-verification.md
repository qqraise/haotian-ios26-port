# UniXNU 棧：方向 1／方向 2 查證與 run5 無效輪更正（2026-12-24）

狀態：方向 1（板級位址／lowdma）**排除**；方向 2 原候選（PCIe0 視窗並發）**不成立**，
run5 的 `UEFI EXCEPTION` 是「同一 loader 會話在舊內核跑過後再次 `stage`／`oem run`」觸發的
loader 前置 cache-clean fault，不是 UniXNU 板級或驅動程式。B4 仍「未通過」。

## 1. run5 的異常其實在 loader 進入內核之前

`b4-unixnu-run5/latest.log`：
```
UEFI EXCEPTION type=0 elr=cea39f50 esr=96000010 far=ccc00000 lr=cea39eb4 sp=a764b2a0 spsr=80000205
loader image base cea31000 (elr offset 8f50)
```

反組譯 `loader-phone.efi`（`loader-dsu-batt-ab-03-...`，連結基底 `0xa1000000`，`.text` 在
`0xa1001000`）：
- 執行時 base `0xcea31000`、ELR `0xcea39f50` ⇒ offset `0x8f50` ⇒ 連結位址 `0xa1008f50`。
  `a1008f50: dc cvac, x13`——`clean_dcache()` 的 cache-line 迴圈。
- LR `0xcea39eb4` ⇒ `a1008eb4`，正好在 `a1008eb0: blr x8`（呼叫 `BS->get_memory_map`）之後。
- 原始碼對應 `haotian-port/persist-var/loader/loader_05_layout_run_kernel.inc:1039-1050`：
  `kernel_resources_held = 1` 之後、`jump_to_kernel()` 之前，逐一清理 UEFI 記憶體描述符的
  `clean_dcache(d->phys_start, d->phys_start + (d->pages << 12))`。
- `esr=0x96000010`：EC=0x25（同 EL 資料中止），DFSC=0x10（synchronous external abort，**不是**
  translation fault level 0；舊記錄寫錯）。`far=0xccc00000` 落在 lowdma
  `0xc6831000..0xce831000`（offset `0x63cf000`）內，但存取者是 loader 自己的 `dc cvac`，
  不是內核、不是 PCIe、不是板級程式。

⇒ 這輪內核**根本還沒被跳轉進入**（`jump_to_kernel` 在 clean loop 之後）；`unixnu_wifi_board_start()`、
`nw_wifi_start()`、PCIe step 10 不可能執行。

## 2. run5 的啟動方式（無效輪）

- run4（`payload-b4-unixnu2.bin`，內核 `dee2c199`，step 10 舊入口）由 monitor 從 Android 全新開機，
  正常跑到 iOS 桌面，15:43:04 仍在 `result: running 0 0`。
- 上一輪會話手動發 `oem stop`，run4 內核返回（`result: returned 1441956 0`），**沒有重開 loader**。
- 15:43:26 在同一 loader 會話直接跑 `oem dsu demand`（因 `dsu_demand_on` 已是 1 而失敗）、
  `stage payload-b4-unixnu3.bin`、`oem run`（`b4-unixnu-run5/commands.jsonl`）。
- `b4-unixnu-run5/latest.log` 沒有 `largest free block`、`phys window`、`low DMA memory` 這幾行，
  且 `dsu: demand view 141` 累計 `77477 reads`（run4 為 `0 reads`）⇒ 確認是同一個已跑過內核的
  loader 會話（`win_size`、`low_dma` 靜態值沿用）。
- 這個「舊內核跑過後的同一 loader 再跑第二個 payload」路徑不是正常啟動流程；loader 自己的
  `kernel_resources_held`／UEFI 記憶體狀態已不是乾淨啟動前的狀態，第二輪的 `run_kernel()`
  在跳轉前的 `dc cvac` 清理就 fault。正常流程（`boot_autolock_monitor.py`）每次都是
  Android → bootloader → `fastboot boot loader` 的全新 loader。

## 3. 方向 1 查證（板級／lowdma）：排除

| 項目 | 依據 | 結論 |
|---|---|---|
| `mhi_pcie_radio_memory()` 與 `mhi_pcie_fw.c` 的 DMA 池 | `mhi_pcie_fw.c:219`：`return dma_alloc_aligned(bytes, 4096, pa)`；`dma_alloc_aligned()` 使用同一個 `static dma` 與單調 `dma.used` 游標（`mhi_pcie_fw.c:163-196`），`dma_open()` 只映射一次 `lowdma=`／`lowdma_mb=`；超出 `dma.size` 回 NULL、不越界 | 同一個池，不是兩個重疊池；無越界 |
| `u_dma_alloc`／`u_msi_target` | `board/unixnu_wifi_board.c:131-137` 走 `mhi_pcie_radio_memory`；`:343` 的 `u_msi_pa` 也是同池 4 KiB；`:255-263` 回傳 `u_msi_pa` 的 lo/hi | 位址在 128 MiB lowdma 內（< 4 GB），非 `0xccc00000` 的來源 |
| `u_cfg_read/write` | `:222-251` 走 `mhi_pcie_ep_conf_read/write`；`mhi_pcie.c:441-450` 是 `rd/wr(conf + (where & ~3u))`；`conf = ml_io_map(CONF_PHYS 0x40100000, CONF_SIZE 0x1000)`（`mhi_pcie.c:145-146,311`）；offset 只來自 PCI header／capability 鏈（< 0x1000） | 限於 4 KiB 配置窗口，無法碰 `0xccc00000` |
| 時序 | `unixnu_wifi_board_start()` 只在內核 step 10 執行；run5 在 `jump_to_kernel` 之前就 fault，無內核日誌 | 板級程式未執行 |

⇒ 方向 1 排除，不需要修改 `board/unixnu_wifi_board.c`。

## 4. 方向 2 查證（loader／內核所有權）：不是 PCIe0 視窗

方向 2 原本候選（loader `config_window()` 與內核 step 10 `iATU` remap 並發）也不成立：
run5 根本沒進內核，loader 在跑自己的 `clean_dcache`。真正命中的是所有權問題的另一種：
**loader 只能在全新啟動的會話中跑一次 payload**；舊內核返回後（即使 `oem stop` 回
`returned ... 0`、畫面已清空）不能原地 `stage`／`oem run` 第二個 payload。

修正做法：所有 UniXNU 上機輪次一律走 `boot_autolock_monitor.py`（Android → `reboot bootloader`
→ `fastboot boot loader` → demand → stage → oem run），不使用「同一 loader 會話第二輪」流程。
（loader 的 `oem run` 並未像 `oem hang` 一樣以 `live`／已跑過狀態擋下第二輪，列為可選加固，不在本輪改動。）

## 5. 更正後的首個有效輪（run6）

- 載荷 `payload-b4-unixnu3.bin` `68710f90`（打包 `fa4c2a0a`、本地內核 `585fd19d`；RAM 盤
  `ramdisk-wifi-sb26.apfs` `f30ea68c`、bootstrap `4bf011b5`、loader `dsu-batt-ab-03` 不變）。
- 以標準 monitor 從 Android 全新啟動（`.tmp/local-inputs/work/b4-unixnu-run6`）：
  - 不再有 `UEFI EXCEPTION`／`firmware-fault`；載荷正常進入內核。
  - 內核日誌可見 `minicrypto: registered`、PCIe0 供電／PHY／各 regulator 正常、`pcie: power: ...`。
  - 內核在 30 秒內即返回 loader：`result: returned 138884 0`（日誌 138,884 B，屬提早返回／
    需看完整內核日誌判定；不是 loader fault）。monitor 先發 `oem log` 會把 loader 返回時
    `compose_logs(klog, len)` 的完整 `out_buf` 覆蓋成 32 KiB loader log，故 run6 只留下 32,767 B；
    下一輪（run7）改為輪詢 `result`、一返回立即 `get_staged`，不先發 `oem log`，以取得完整
    138,884 B 日誌定位提早返回原因。

## 6. 產物 SHA256

- `payload-b4-unixnu3.bin`：`68710f90bc80c45ee8ad2d00d7e480b54d437d428508a09ffe09b780d26b0954`
- `kernel-packed-unixnu3`：`fa4c2a0a971716d6699c399cd1a5cf38fbea0c0ebc064cba98206826b39f88cb`
- run4 payload `b537ac20b896e3a8e4957d6e71796a586e0d0ddee518bd544a47200d2c6144e4`（對照）
