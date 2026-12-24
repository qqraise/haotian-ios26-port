# 對照 soundmidsummer-cloud/haotian-hakios（2026-12-24 檢視）

來源：`https://github.com/soundmidsummer-cloud/haotian-hakios`，本機唯讀 clone 於 `.tmp/local-inputs/haotian-hakios-ref`，HEAD `4a961bac`（2026-12-15）。`PORT_STATUS.md` 最後更新 2026-12-07（H-145）；12-15 另有未寫入驗收表的 `patches/kernel-0067-sm8750-scmi-fastchannel-and-adreno8-1100mhz.patch` 與 `tools/mkxpc.c`。

**性質提醒**：以下「他們已驗收」均為該倉庫自述的實機日誌／照片，本次沒有獨立重跑；只能當作對照與可重現的硬體依據。該專案是 **OpenDuet/OpenCore + `hakios-xnu-kernel@d07af09`（common）的內核／Shell bring-up**，**尚無 iOS 26 SpringBoard、無 Wi-Fi、無實際揚聲器播放**；與本倉庫 K90/HackiOS + iOS 26.6.2 使用者態的路線不同，不能直接 cherry-pick 補丁。

對照基準：`haotian-port/ANDROID-DRIVERS-20261217.md`、`haotian-port/DRIVERS-20261217.md`、`haotian-port/bluetooth/README.md`、`haotian-port/audio/*`、`haotian-port/synaptics/*` 與現有 K90 內核碼。

## 1. 可借用／不可照搬總表

| 部件 | 對方真機依據 | 對我們的價值 | 判定 |
|---|---|---|---|
| **藍牙 WCN7861（B5）** | `patches/kernel-0031..0036`、H-138..H-141：8 Mbps、PERI 協議、`brh*`/`tmel_peach_20.elf` 韌體、AOSS `wlan_pdc s5f`、`PMK8550 GPIO3 0x0ba` 睡眠時鐘、`wcn_sw gpio18/19 func1`、8 路 HPM mode=7 | 補齊我們 B5 目前缺的硬體前置與 WCN7861 冷啟動流程；解釋為何只改 `gngbt*` 檔名可能不會成功 | **可借用**（依我們 K90 驅動 API 重寫；不可直接貼 patch） |
| **功放 CS35L43（B3）** | `patch 0028`、H-133：GPIO-I2C `gpio64/65`，B@`0x40`/T@`0x42`，reset `gpio107/108`，IRQ `84/66`，`DEVID=0x35a42 REVID=0xa1`，GPIO107/108 有 EGPIO bit11 要設 APPS bit12 | 提供 T/B 分開確認與硬體讀值旁證；提醒 reset 腳 EGPIO ownership | **可借用（僅診斷／旁證）**；對方只有 ID，無播放，不可取代我們的 ADSP/TDM |
| **振動 CS40L26A（未來 C）** | `patches/kernel-0029..0030`、H-134..H-137：I2C `0x43`，PM8550 GPIO1 `SPMI 0x188 ch608`，`0x13020` mailbox，130 Hz / 200 ms ROM buzz，軟關斷 HIBERNATION | 我們目前只有關掉 K90 PMIH 升壓、沒有 CS40L26 驅動；對方寄存器與流程可作移植參考 | **可借用設計**，需移植到 `annibale` API；不可直接套用 |
| **觸控 S3910** | `patch 0008`、H-115..H-117：`S3910VA0A0-15.20`、`build 4432581`、GPIO32–35（EGPIO bit12）、reset161/irq162/AVDD114、IOVDD、3 指 559 幀 0 錯 | 交叉確認我們的腳位／EGPIO 做法；我們的觸控已在 iOS 26 實機可用 | **只作旁證、不替換** |
| **Wi-Fi / B4** | `DRIVER_AUDIT`：Wi-Fi「未實現」；只有 `pcie@1c00000`、`0000:01:00.0`、`0x110e`、`wlan_en=gpio16` | 確認晶片命名 WCN7861/Peach v2 與 `0x0ba`/AOSS 等供電背景；沒有任何 ath12k/MHI 代碼可借 | **無可用代碼**；不影響我們完整 UniXNU Ath12kWifi 計畫 |
| **TZ / GPIO / 記憶體安全** | `DRIVER_AUDIT`、`HARDWARE_MATRIX`、`board.dts`：保留腳位 `36..39,48..51,74`；`trust_ui_vm_region` 0xF3800000；主 TLMM `0x0f100000`；`lpi_pinctrl 0x07760000` | 保留腳位與我們文件完全一致；EGPIO_APPS bit12 規則值得加入檢查；記憶體佈局是他們 OpenCore loader 特有 | **安全規則可借用**；**記憶體／loader 設定不可照搬** |
| **整體基底** | `upstream.lock`：`hakios-xnu-kernel@d07af09`、`xnu-opencore@4a434f8`；OpenLaunchd Shell；無 iOS 26 使用者態 | 硬體實證與寄存器參考價值高；無 Apple80211／ath12k／Wi-Fi | **不可當成我們 B4 的解法** |

## 2. 藍牙（B5）：最值得借用，且暴露我們現有路徑缺口

### 2.1 對方真機結論（H-138..H-141）

- 硬體：Qualcomm FastConnect 7900 / **WCN7861 / Peach v2**，`soc_id=0x40210200`、`product=0x21`、`rom=0x200`、`patch 0x6d50→0x80ab`、`hci=14/lmp=14`、`mfr=0x1d`，PCI ID `0x110e`。
- 供電與時鐘前提：
  - `BT_EN = PM8550VE_F GPIO3`（SPMI `0x58a`），需切 `VIN-1`（`DIG_VIN_CTL 0x41=1`）、`DIG_PULL_CTL 0x42=5`。
  - `PMK8550 GPIO3`（SPMI `0x0ba`, ch 601, owner=0）提供 **32.768 kHz `alt_sleep_clk`**；不打開它，WCN7861 AON 第一次 idle 就卡死。
  - `wcn_sw_ctrl/wcn_sw`：TLMM GPIO18/19 切 `func 1`。
  - AOSS QMP（`0x0c300000`）+ IPCC（`0x00406000`）送 4 條 `wlan_pdc s5f`（`s5f.m`/`s5f.v` enable、`upval/dwnval 876`），8 路 RPMh 供電設 `HPM mode=7`。
  - 時序：`WLAN_EN(gpio16)=0` 時 `BT_EN low 150 ms`，`WLAN_EN=1` 時 `low 55 ms`；拉高後等待 `sw-ctrl` 再 settle 150 ms（對照他們 patch 0033/0034）。
- 冷啟動協議：WCN7861 冷復位後 UART 在 **PERI（Peripheral Controller）**，不是標準 H4：
  1. `0xFD` → 等 `0xFC`；
  2. PERI 命令（TX `0x31` / RX `0x34`）`GET_VERSION`、`ARBITRATE`；
  3. 切 8 Mbps（`128 MHz GPLL0_MAIN * 16/75`, div 1；`SE_UART_MANUAL_RFR = SE(0x2ac) = 0x80000002` 再切速、之後歸 0）；
  4. 下載 `brhperifw20.tlv`（19,884 B）、`brhperinv20.bin`（741 B）→ PERI reset → `tmel_peach_20.elf`（56,752 B）→ `ACTIVATE BT`；
  5. 標準 EDL/H4：`brhbtfw20.tlv`（227,932 B）、`brhbtnv20.bin`（13,439 B，動態 patch tag 2/17/27）→ `HCI_Reset` → 讀版本／BD_ADDR。
- 最後只是在他們自己的 `hakios` 核心註冊 `BoardBluetooth`，**沒有驗證 iOS 26 `bluetoothd` 實際掃描／音訊**。

### 2.2 對照我們目前的 B5

已具備且與對方一致：

- `mhi_pcie_power.c` 已有 `sleep_clock_pin`（`0x0ba`，`0x41=0,0x42=5,0x45=1,0x40=1,0x44=2,0x46=0x80`）、`bt_en_pin`（`0x58a`, `0x41=1`, `0x42=5`, `0x44=0x80`）與 `bt_en_pin_low`；PDC `s5f 876` 4 條訊息也已按 haotian 加入；`pcie_smps_hpm` 控制切換型 HPM。
- `annibale_bt_uart.c` 的 `SE_UART_MANUAL_RFR` 已是 `0x2ac`；`packing()` 算出的 `TX_PACK0 = 0x0004380e`、`TX_PACK1 = 0x000c3e0e` 與對方修正值一致。
- `bluetooth/apply_kernel.py` 目前只改：`gngbtfw`/`gngbtnv` 檔名、ELF rampatch、切速前給 peripheral 一封 `0xfd + 0x31...` 包；**只是 WCN7860/既有 K90 H4 流程的小改，沒有 PERI 啟動、沒有 8 Mbps、沒有 `brhperifw/inv`、沒有 `tmel_peach_20.elf`、沒有 `ACTIVATE BT`**。

明確缺口／待驗證（不可直接說 B5 已萬事俱備）：

1. **韌體檔名可能拿錯槽**：我們的 `bluetooth/README.md` 寫從 `bluetooth_b` 取 `gngbtfw20.mbn`／`gngbtnv20.*`；但 AGENTS §6 說手機目前活動槽是 `_a`，對方 Android 實機看到的是 `brhbtfw20.{tlv,mbn}`／`brhbtnv20.*` + `brhperifw20.tlv`／`brhperinv20.bin` + `tmel_peach_20.elf`。**下一次接手機先只讀列出 `bluetooth_a` 與 `bluetooth_b` 的 `/image` 實際檔名**，確認我們手上是哪一套；不要沿用舊文件的 `_b` 假設。
2. **PERI 冷啟動路徑**：若實機是 `brh*`/PERI，目前的 `gng*` + H4 路徑幾乎肯定不會成功；需要把 PERI wake/GET_VERSION/ARBITRATE/8 Mbps/PERI fw/TME-L/ACTIVATE BT 流程移植進 `annibale_bt_hci.c`/`annibale_bt_uart.c`（可借對方流程與封包，但由我們重寫，並加主機模擬測試），或先確認 `gng*` 是否真的是 `_a` 的另一套可用韌體。
3. **開機參數沒打開前置**：`build_payload.py --wifi --bt 3` 目前只加 `pcie=10 pcie_power=1 ... pcie_bt_en=1 bt=3`，**沒有 `pcie_sleep_clock=board`、`pcie_smps_hpm=1`、`pcie_aop_pdc=1`**。所以現有 `mhi_pcie_power.c` 的睡眠時鐘、HPM、haotian PDC 在 B5 輪次都不會啟用。建議在 B5 輪次的 cmdline 加上這三個（且把它們列入 `preflight` 的 haotian BT 必備檢查／主機測試），先單一變因上機；不要一次同時改驅動與時序。
4. **BT_EN 時序與 WLAN_EN 關係**：我們的 `mhi_pcie_power.c` 是 `BT_EN low 20 ms → high`，之後才把 `WLAN_EN` 拉高；對方實機是依 `WLAN_EN` 狀態 `low 150/55 ms` → high → 等 `sw-ctrl` → settle 150 ms。兩者可能因 K90 流程不同，但 haotian WCN7861 的 AON 時序應以對方 log 為準，先核對再改；不要把我們的 `pcie=10` 共用流程直接當無條件等價。
5. **GPIO18/19 功能**：我們 `mhi_pcie_power.c` 只在結尾讀 `PIN_IO(18/19)`，**沒有像對方在 PERI 前把 GPIO18/19 切 `func 1`**；若 B5 開啟後 `sw-ctrl` 不起來，這是下一個明確候選。
6. **8 Mbps 能力**：我們 `annibale_bt_uart_set_baud` 只支援 `115200`/`3000000`；對方 WCN7861 路徑固定用 8 Mbps（`128 MHz GPLL0_MAIN*16/75`, div 1）。若要跟對方一致，需要擴充時鐘與 divider 設定與 `rx_depth`/watermark（對方 0036 把 PERI `RFR watermark gap=4`, `STALE=220`，且手動 RFR 用 `0x2ac` 不是 `0x254`）。
7. **抽取方式**：對方有 `bt_host`/IBS/Skywalk 的 IOKit 註冊；我們已有 `annibale_bt_ios.c` + iOS `bluetoothd` 路徑，不能把對方 `BoardBluetooth` 搬過來，只需借硬體／韌體／協議層。

## 3. 功放 CS35L43（B3）

- 對方硬體探測（H-133）：
  - I2C `i2c@980000`，GPIO64 SDA / GPIO65 SCL，100 kHz GPIO bit-bang open-drain。
  - Bottom `0x40`（reset GPIO107，IRQ GPIO84）；Top `0x42`（reset GPIO108，IRQ GPIO66）；haptic `0x43`（IRQ GPIO197）。
  - GPIO107/108 有 `EGPIO_PRESENT BIT(11)`，要設 `EGPIO_APPS BIT(12)` 才由 APSS 控制；讀出兩顆 `DEVID=0x35a42`、`REVID=0xa1`、`FABID=0x69`（他們的註釋寫 `0x35a43`，實際 log 是 `0x35a42`）。
  - 他們的 driver 只做到功放 ID 探測與乾淨 restore；**沒有 ADSP/TDM/實際播放**，也沒有證實 T/B 有聲。
- 我們的現狀：`ROOTCAUSE-LANE-20261217.md` 已指出 TDM 應走 lane 1 / GPIO124，且 B3 已有測試音可聞；我們在聲音路徑上遠比對方完整。
- 可借用：
  1. 把 GPIO64/65、107/108、84/66 的 **EGPIO_APPS ownership** 列入我們音訊驅動的檢查；如果目前 reset/GPIO 只寫一般 CFG，可能在某些狀態被 TZ/其他 owner 擋下。我們的 `ANDROID-DRIVERS` 第 3、4 節只記錄 reset 107/108、lane1 122/124，沒有 EGPIO_APPS 提醒，值得補入安全注意事項。
  2. 對方唯讀 I2C probe 可作為「T/B 分開確認」前的硬體診斷：若某一顆讀不到或 reset 不生效，就不要先懷疑 TDM 路徑。
  3. 不可照搬：對方 bit-bang I2C 與 `cs35l43.c` 只做 ID；不可把他們的 GPIO I2C 換進我們已驗證的 ADSP/HALO/TDM 播放鏈。

## 4. 觸控 S3910

- 對方（H-115..H-117）：`S3910VA0A0-15.20`、`build 4432581`、`1439×3199`、GPIO32–35 需 `EGPIO_APPS BIT(12)`、reset 161 / irq 162 / AVDD 114、3 指並發 559 幀 0 錯；quiesce 完整恢復供電、投票與腳位。
- 我們：`synaptics/README.md` 與 `PROGRESS.md` 已用相同 GPIO32–35、EGPIO_APPS、RESET161/IRQ162/AVDD114，且 B2 已由用戶確認 iOS 26 上拖曳／繪圖正常。
- 兩點差異：
  - IOVDD：我們用 `ldob12 = 0x40b00`（設備已工作）；對方 patch 測試寫 `LDOB12_ADDR 0x00040c00`（cmd-db 對照）。**保留我們實機驗證過的 `0x40b00`，不要照抄 `0x40c00`**；若未來要查，先只讀 `/sys/.../cmd_db` 對照。
  - 對方有 Mode-0 GPIO SPI fallback（GENI FIFO 被停用時）；我們的 loader/driver 已用自己方式解掉；不需要換。
- 結論：只借「多人驗證同一組腳位/時鐘與 EGPIO 規則」；不搬 `drivers/board/synaptics.c`。

## 5. 振動 CS40L26A（後續 C 任務）

對方是目前所見唯一在 haotian 真機打通的 CS40L26A 參考：

- I2C `0x43`（與功放同 bus `gpio64/65`），`irq=gpio197`，reset `PM8550 GPIO1`（SPMI `0x188`, ch 608, owner=0）；`f0-default=0x208000`（130 Hz）。
- 流程：SPMI v7 寫通道拉高 PM8550 GPIO1 → `0x40a260/0xa1` 應答 → `HALO_STATE 0x02800fa8`、`F0_OTP 0x02802128` 寫 `0x00208000`、`BUZZ_FREQ 0x02807008=130`、`BUZZ_LEVEL 0x0280700c=0x48`、`BUZZ_DUR 0x02807010=50`（×4 ms=200 ms）、ROM mailbox `0x13020`：`PREVENT_HIBERNATION 0x02000003`、`BUZZ_PLAY 0x01800080`、`PAUSE 0x05000000`、`ALLOW_HIBERNATION 0x02000004`；結束前 `delay 20 ms` 軟關斷避免啪聲；最後 restore PM8550 GPIO1。
- 可借用：寄存器／流程／電氣前置；**不可照搬**：對方 `cs35l43.c` 依賴他們 `hakios` 的 `spmi.h`、`tlmm.h`、GPIO-I2C 與單一 `drivers/board` 框架。要在我們 `annibale` 驅動模型另寫（先做方案再上機，先只讀探測 owner/type 與 DEVID，再短振動）。
- 安全：寫 SPMI 前檢查 owner/slave/type；結束 restore 原 GPIO1/供電；我們的 `haptics/apply_kernel.py` 目前只負責 haotian 不啟用 K90 PMIH boost，不能把此參考當成已移植。

## 6. Wi-Fi（B4）與其他硬體對照

- 對方 `DRIVER_AUDIT.md` 明寫 Wi‑Fi 未實現，只有 `pcie@1c00000`、`0000:01:00.0`、PCI ID `0x110e`、`wlan_en=gpio16`。
- 有幫助的旁證：
  - 他們把同一顆晶片叫 **WCN7861 / Peach v2 / FastConnect 7900**；我們叫 WCN7860/PEACH；PCI ID 都是 `0x110e`，且共享 `tmel_peach_20.elf`。文件與新 `Ath12kWifi` 測試可同時寫兩個名字避免混淆。
  - 他們 BT 側使用的 AOSS QMP/IPCC `wlan_pdc s5f` 4 條訊息、`s5f` 876 mV、`PMK8550 GPIO3 0x0ba` 32 kHz、`wcn_sw gpio18/19 func1` 與我們 `mhi_pcie_power.c` / `sensor-wifi` 的 haotian 電源表一致；可視為第二次獨立確認，不是新解法。
- 他們沒有 MHI/QRTR/QMI/ath12k 實作；因此 **B4 仍照 `haotian-port/wifi-unixnu/PLAN-20261224.md` 走完整 UniXNU Ath12kWifi**，不需要因這個 repo 改變方案。

## 7. TZ / GPIO / 記憶體安全

- 雙方一致：`gpios-reserved = <36..39, 48..51, 74>` 不可由 AP 触碰；我們 `ANDROID-DRIVERS` 第 3 節已列。任何新驅動（包括從對方概念移植的觸控／藍牙／音訊／振動）都要先避開。
- 對方新增且我們文件缺乏的規則：**SM8750 部分腳位有 `EGPIO_PRESENT BIT(11)`，需要 `EGPIO_APPS BIT(12)` 才會由 APSS TLMM 接管**（他們已驗證 GPIO32–35、107/108）。我們觸控已實作，音訊 reset 107/108 及未來震動 PM8550 GPIO 需比照；若不確定，先只讀 pinmux 並保留高位，不要清掉。
- 主 TLMM `0x0f100000`、GCC `0x00100000`、`lpi_pinctrl 0x07760000` 是音訊島不是主 TLMM：我們已有 `ANDROID-DRIVERS`/`synaptics` 實機依據；可交叉引用，不要因此改已工作的 loader 位址。
- `trust_ui_vm_region` 0xF3800000／payload 移到 `0xB9000000` 是他們 **OpenDuet/OpenCore loader** 的配置；我們 DSU loader 的内存圖已由 `MemoryMapLib.c` 與 B1 2×900 s 實機驗證，**不可照搬位址**。
- 效能/相容：對方沒有 iOS 26 使用者態，不能借用其 `BoardBluetooth`/`BoardGPU`/`OpenLaunchd` 設計來改我們的 RAM 盤；我們的 B1/B2 已通過，保持不動。

## 8. 建議下一步（不先改手機）

1. **B5 上機前先做只讀盤點**（需手機接線，唯讀）：
   - `read_firmware_fat.py --partition bluetooth_a --serial xnuloader --loader-version dsu-batt-ab-03 --list /image` 與 `bluetooth_b` 對照，確認 `gng*` vs `brh*/peri*` 實際存在哪一套。
   - 目前 `build_payload.py --wifi --bt` 的 cmdline 先加 `pcie_sleep_clock=board pcie_smps_hpm=1 pcie_aop_pdc=1`（並補 `preflight`／主機測試的 haotian BT 必備旗標），再跑一輪 `bt=3`；不要和驅動改動綁在同一輪。
2. **B5 驅動計畫修正**：
   - 若盤點確認是 `brh*`/PERI：把 PERI 啟動、8 Mbps、`brhperifw/inv`、`tmel_peach_20.elf`、`ACTIVATE BT`、`brhbtfw/NVM` 移植列入 `bluetooth/README.md` 與補丁/主機模擬測試，取代目前只有 `gng*`+H4 的假設。
   - 若確認 `gng*` 可用：仍應先開睡眠時鐘／HPM／PDC、`wcn_sw gpio18/19 func1`、BT_EN 時序（25→150/55 ms 等）逐項驗證，不要一次全改。
3. **B3 收尾**：把 EGPIO_APPS bit12 是否已在音訊 reset 107/108 路徑保留列入檢查；用對方 GPIO64/65→0x40/0x42 probe 作 T/B 分開確認的旁證；不改已出聲的播放入口。
4. **C 震動**：先寫 CS40L26A 移植方案（SPMI owner/type 檢查、唯讀 probe、短振動、restore、安全停止），採對方寄存器與流程，不直接貼 `cs35l34.c`。
5. **B4**：此倉庫不提供 Wi‑Fi 解法，維持 `PLAN-20261224.md`（UniXNU Ath12kWifi），不引入 OpenCore/loader 變更。
