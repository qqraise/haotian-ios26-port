# UniXNU 完整棧：全新 loader 除錯輪（run6–run12，2026-12-24）

狀態：B4 仍「未通過」。方向 1／2 查證見 `direction1-2-verification.md`（run5 是同一 loader
會話重用造成的無效輪）。之後全部用標準流程從 Android 全新 boot loader，逐層修掉板級／組件
整合問題；目前進度已到標準 Linux MHI host 成功註冊 PEACH、`Wi-Fi 7 Hardware name: wcn7860 hw2.0`、
MHI `Power on setup success`、實際嘗試下載 `amss.bin`。

## 各輪與修復

| 輪次 | 載荷／內核 | 結果（實機日誌） | 原因／修復 |
|---|---|---|---|
| run6／run7 | `68710f90`／`585fd19d` | 全新 loader 正常進內核；run7 在 `mhi_pcie_power_up +0xac` panic，`far=0x100000`（gcc 物理位址） | 板級把**物理位址**當已映射視窗傳給舊 `mhi_pcie_power_up()`；step 10 之前的 survey 已上電，且 UniXNU 自己用標準 MHI host 啟動。修 `board/unixnu_wifi_board.c`：移除舊 power-up／firmware 呼叫，只用已映射 BAR0/config/MSI |
| run8 | `3ef8f899`／`761baf3c` | `unixnu-wifi: board ready device=0x110e bar=0x40400000+0x200000 msi=0x50 msi_pa=0xc6832000`；`wifi: driver start failed: -16` | `nl80211_init()` → `nw_wifi_control_bind()` 需要 control transport（UniXNU-sheng 的 `WifiProbe.cpp` 會先 `nw_wifi_control_transport_set`）。板級先安裝 stub transport（送 closed；控制面現走 annibale_sta 直接 API） |
| run9 | `1ef7c87f`／`996219e7` | `pci: device control 0000 -> 2000`；`Failed to register ath12k Wi-Fi 7 driver: -19` | 組件缺 PEACH `0x110e`／WCN7860。新增 `apply_peach.py`：在 prepare 後對 `out/ath12k-src` 套用已審閱的 `0004-wcn7860-peach.patch`，並補 `wifi7/pci.c` 的 WCN7860 PCI id 與 probe case；`build_component.py` 以 `ATH12K_PEACH_HOOK` 接入每次 prepare；`test_apply_peach.py`／`test_build_component.py` PASS |
| run10 | `8de89669`／`a7867e4d` | `Wi-Fi 7 Hardware name: wcn7860 hw2.0`、`MSI vectors: 16`、`Power on setup success`；隨後 `Invalid kernel stack pointer (probable overflow)` | 棧回溯 `nw_wifi_step +0x158` ↔ `lx_pump +0x120` 無限互呼：板級 `u_poll()` 呼叫 `nw_wifi_step()`，而 `nw_wifi_step()` 內部呼叫 `lx_pump()` 再回呼 `poll`。依 UniXNU-sheng `pPoll` 改 `u_poll()` 只呼叫 `nw_wifi_poll()` |
| run11 | `c34f6996`／`9bd2bc4a`（+`amss.bin` 映射） | 點 `oem run` 後約 1 秒 loader USB 無回應，約 30 秒後由 hypervisor watchdog 重啟回 Android；無日誌 | 先做單一變因診斷（見 run12）；未能取得日誌，不猜測，作為後續觀察 |
| run12 | `6d6ebde2`／`25679c01`（暫移 `amss.bin` 映射） | MHI `Initializing MHI registers`、`mhi: contexts programmed before the image: 0`、`pcie: the driver asks for amss.bin: not there`、`Error loading firmware: -2`、`failed to start mhi: -110`；清理路徑 `kfree: addr ... size 0 not found in any zone` panic @`ath12k_ce_free_pipes` | 板級 `u_dma_free()` 把 `mhi_pcie_radio_memory()` 的 lowdma 映射 VA 當 `u_alloc` 物件呼叫 `u_free()`（再 `kfree_data`），在 CE ring 清理時爆炸。修為 no-op（lowdma 是 loader 共享 bump arena，不能 kfree）並恢復 `amss.bin`→`amss20.bin` 映射 |

## 主機測試

- `test_apply_board.py`：PASS（板級 anchor；禁止舊 power-up／firmware 呼叫、禁止 `u_poll` 回呼
  `nw_wifi_step`、禁止 `u_dma_free` 呼叫 `u_free`、control transport 在 `nw_wifi_start` 前）
- `test_apply_link.py`：PASS（stage 3a link anchors、板級 `nw_wifi_poll()` 呼叫）
- `test_apply_peach.py`：PASS（PEACH patch anchor、scratch apply、已套用拒絕、反轉 anchor 拒絕）
- `test_build_component.py`：PASS（固定提交／鏡像／`ATH12K_PEACH_HOOK` prepare hook，缺 anchor 拒絕）
- `test_apply_minicrypto.py`：PASS

## 產物 SHA256（前 8 碼）

| 載荷 | 內核（本地） | packed 內核 | 說明 |
|---|---|---|---|
| `68710f90` | `585fd19d` | `fa4c2a0a` | step 10 剛接上 |
| `3ef8f899` | `761baf3c` | `9a27668f` | 板級 mapped BAR/card 修復 |
| `1ef7c87f` | `996219e7` | `efefb2d4` | control transport stub |
| `8de89669` | `a7867e4d` | `0a42307d` | WCN7860／PEACH 組件 |
| `c34f6996` | `9bd2bc4a` | `9ce0d207` | `u_poll` 遞迴修復 + amss 映射 |
| `6d6ebde2` | `25679c01` | `bc0f1c56` | 診斷：暫移 amss 映射 |
| `b079fe16` | `807fc8d5` | `5a479ff2` | `u_dma_free` 修復 + 恢復 amss（run13；首次被並行 audio monitor 搶手機，未完成） |

`ramdisk-wifi-sb26.apfs` `f30ea68c`、`bootstrap.apfs` `4bf011b5`、loader `dsu-batt-ab-03` 全程不變。

## 後續輪次（run13–run17）

| 輪次 | 載荷／內核 | 結果 |
|---|---|---|
| run13 | 首次上機 `payload-b4-unixnu10`（`807fc8d5`／`b079fe16`） | 被並行 audio monitor 搶手機，`fastboot boot` 失敗，未進內核 |
| run14 | `b079fe16`／`807fc8d5`（`u_dma_free` 修復 + 恢復 amss） | `oem run` 後約 1 秒 loader USB 無應答、watchdog 重啟回 Android；無日誌。與 run11 相同，定位為實際 MHI 韌體下載後 SoC 停擺 |
| run15 | `e2768ac4`／`14a191ee`（補上 PEACH prelude：PARF BDF-to-SID、apps SMMU streams 0x1400/0x1401 pass-through） | **通過**：`pcie: step 10: apps SMMU streams 0x1400/0x1401 pass-through: ready`；BHI SBL→READY→BHIe AMSS→`MISSION MODE`；`pcie: step 10: the driver starts (UniXNU Ath12kWifi): 0`；`en0 attached on UniXNU Ath12kWifi (PEACH) (a radio), link down`；系統跑到桌面無 panic。但 MHI mission 後沒有 QRTR/QMI 進展（`wifi: attach` 後無 pump） |
| run16 | `d0b51429`／`84cc8bd0`（加入常駐 `u_pump_thread`，移除 sta ops 內 `nw_wifi_step`） | QRTR/QMI 起來：韌體 node 7 port 1 向 QMI socket 0x4000 送了 4 個封包（18/25/14/38 B），隨後韌體進 `MHI SYS_ERR`（`unixnu-wifi: System error detected` 風暴、`ath12k: ignore reset dev flags 0x12`）；系統仍正常跑到桌面 |
| run17 | `dfde4dad`／`74297b68`（`wifi_debug=0x60` 打開 `nwk_ath12k_debug_mask` QMI+BOOT debug） | 待上機結果 |

### 已定位的架構修正
- SID/SMMU prelude（`mhi_pcie_radio_prepare`）是 PEACH 必要前置；缺它時標準 MHI 下載會令 SoC 停擺（run11/14）。
- `nw_wifi_start()` 返回後仍須由一個 kernel pump thread 持續呼叫 `nw_wifi_step()`（`lx_pump` 內跑 MHI 事件、QRTR、QMI event workqueue）；否則進度停在 mission mode。
