# haotian iOS 26 移植：AI 工作指南

給在這個倉庫裡工作的 AI（Claude Code、Codex 等）。目標：把下面的任務依序做完，讓小米 15 Pro（haotian，SM8750）上的 iOS 26.6.2（23G90）穩定運行，聲音、Wi-Fi、音樂、相簿可用。

整理日期：2026-12-24（原版 2026-12-17）。和其他文件衝突時，先看倉庫實際內容，再看日期較新的文件。

## 1. 現在的狀態

能用：桌面、GPU、觸控點擊與滑動、120 Hz、亮度與鎖屏、`/private/var` 持久保存、電量讀取、按鍵、音樂、相簿、電話、圖示拖曳、備忘錄繪圖、截圖、喇叭 T/B 兩聲道（測試音已由用戶確認）。身份 `v57` 已通過 180 s 實機日誌驗證（UI 外觀尚未另拍截圖）。感測器（ADSP SSC：加速度計／環境光／接近）已通過 60 s 實機日誌（`c2-sensor-run3`，見下）。

| 問題 | 原因 | 修復狀態 |
|---|---|---|
| 2～7 分鐘後自動重啟（B1） | loader K90 保護失效＋`oem stop` 後 `ResetSystem` 卡死 | **已通過**：直接 PSCI reboot（`dsu-batt-ab-03`），連續 2 × 900 s 不掉線（實機日誌） |
| 音樂、相簿打不開／白屏（B2） | RAM 盤只登記約 30 個按需服務；補回 560 個後 sb26 只校驗 V57AP 地址，D27AP 激活 hook 未安裝而拉起 Setup | **已通過**：`libannibale-sb26.dylib` `8e13a2d6` 雙地址回退＋560 服務，用戶確認音樂／相簿／電話／拖曳／繪圖／截圖全正常（實機日誌＋用戶確認） |
| 喇叭無聲（B3） | TDM 資料送到 lane 0，功放接在 lane 1（GPIO124） | **已通過**：本地 CI 內核 `a7ffe6e4…`＋`payload-b3-inputpoll-fixed.bin`（`6f357758…`）的 `b3-inputpoll-run2` 捕獲 T 峰值 18397、B 峰值 17555，序列 T→B→both、無保護停止；重播 `b3-tone-listen2` 後用戶確認「可以了」（實機日誌＋用戶確認）。見 `haotian-port/audio/evidence/20261224/input-poll.md`。註：iOS 設定試聽系統鈴聲仍因另一個 `AVAudioSession` route 0 outputs／`QueueStart -66680` 系統音頻路由缺口而無聲，不影響 B3 的 TDM/功放驗收 |
| Wi-Fi（B4） | 硬件／固件／板級檔已確認正確；固件在 MHI step 8 固定點斷言進 RDDM（EE=3，`ERRDBG2/3=0xcafecace`），`channel 20: no answer`；K90 附帶的手寫 MHI＋臨時 ath12k 相容層有架構缺陷 | **未通過**：開關點不動；輪次 A／B（`pcie_ipcr64=1`）逐字相同；候選 1（無 `firmware-2.bin`）與候選 2（原廠 MHI 欄位已等價）已排除；方案 A 第一步（單獨移植 UniXNU QMI MLO／按需 DDR TLV）兩次上機均卡 Apple logo／75% 無日誌，補丁已回退（`aa67d0d`），基線 `b24f07fc`（`f1ede8bd`）180 s 全存活、step 8 仍 SYS_ERR。另並行開發完整 UniXNU 棧（`haotian-port/unixnu-wifi/` 階段 0–3c 已本地 CI 編譯＋主機測試；`wifi-mainline/` M0 僅 host 編譯），**均未完成 B4 實機驗收** |
| 藍牙（B5） | 內核只找 K90 的韌體名；haotian 實際為 WCN7861/Peach v2（0x110e），`_a` 的 `bluetooth_a` 為 `brh*` 套件 | **已通過（實機日誌）**：本地 CI 內核 `a7ffe6e4…`＋`ramdisk-wifi-peri.apfs`（`682aab77…`）＋`payload-b5-final.bin`（`6dd1620f…`）完成 PERI `GET_VERSION`→8 Mbps ACK→`brhperifw20.tlv`/`brhperinv20.bin`→PERI reset→`tmel_peach_20.elf`→ACTIVATE BT→`brhbtfw20.tlv`/`brhbtnv20.bin`→HCI reset→LE scan，日誌出現 `bt: done: … 29 LE devices in 10 s`，`android_restored: true`。見 `haotian-port/bluetooth/evidence/20261224/b5-device-run.md`；iOS `bluetoothd`（`bt=4`）用戶態仍未做 |
| 身份 `v57`（C1） | 系統盤是 iPhone 17（V57AP），loader 預設身份為 iPhone X（D22） | **實機日誌驗證（2026-12-24）**：`build_payload.py --identity v57` 新增明確選項（預設仍 forbids identity），`TestBuildPayloadIdentity` 3 項通過；`c1-v57-run2` 完整 180 s，日誌出現 `identity v57`／`V57AP`／`Darwin 25.6.0 iPhone18,3`、`Misconfigured` 0 次、無 panic/hang、B3 兩聲道測試音正常、Android `_a` 恢復。UI 目視外觀可另行補拍。見 `haotian-port/persist-var/evidence/20261224/c1-v57-run2.md` |
| 感測器（C2） | 缺 4 GB 以下記憶體與本機設定檔；ADSP 在線但 `sensors-ssc` SUID count=0 | **實機日誌通過（2026-12-24）**：`build_ramdisk.py --sensors-dir` 把本機 508 檔感測器樹以 `/fw/<Android 相對路徑>` 放入 RAM 盤（TFTP fallback），並在 `etc/var.skel` 建立可寫 `/private/var/annibale/persist/...`、symlink `/private/var/annibale/{vendor,odm}`→`/annibale/fw/...`、以 `f` 行複製 14 個 persist 頂層校準檔（未改內核）；`ramdisk-sensors-fw3.apfs` `5dc5d059…`＋`payload-c2-sensors3.bin` `10193f0b…`（`pcie=10`）`c2-sensor-run3` 60 s：SUID `registry`/`accel`/`ambient_light`/`proximity` 均 `count=1`、三者訂閱 err=0，收到 `accel #1..#1800`（`z=-9777 mm/s²`）、`ambient_light lux=0`、`proximity near=0`，`input26` 註冊 ALS 並 dispatch proximity/ALS；`android_restored: true`。殘留 `apps_std` ext 33 (ftrunc/frename) ENOSYS 未阻塞。見 `haotian-port/sensors/README.md`／`haotian-port/sensors/evidence/20261224/c2-sensor-success.md` |
| 振動、相機、行動網路 | 沒有對應驅動 | 未做 |

工作分支 `work/ios26-stabilize`（已推送至 origin 與 CI 臨時倉庫 `qqraise/haotian-ios26-ci-tmp`；舊的 `haotian-fix-20261217` 是初始修復分支）。各驅動細節見 `haotian-port/DRIVERS-20261217.md`，最新進度見 `STATUS.md` 第一段。
內核來自 Redmi K90，很多硬體值不適用這台手機。**改任何驅動前必讀 `haotian-port/ANDROID-DRIVERS-20261217.md`**：原廠值去哪查、哪些已確認不同、哪些不能碰。

## 2. 不可違反

**手機**
- 只用 `fastboot boot` 暫時啟動。不執行 `fastboot flash`、`erase`、`set_active`、分區修改，也不執行 loader 的 `oem flash_boot`、`oem logwrite`、`oem android`、`oem dsu patch`。
- `oem dsu varzero`、`oem dsu varpatch`（以及 `provision_var.py`、`run_boot.py --provision-dir`）會清掉 iOS 資料卷，用戶明確同意後才能執行。
- Android 的 userdata 沒有備份。任何可能動到它的步驟都停下來問用戶。
- 同一時間只有一個 AI 操作手機。
- 保留 `battery_readonly=1`，不開 `touchscreen=`、`sensors_hw_i2c=`、`sensors_probe=`、`sensors_scan=`、`modem=`。原因見 `ANDROID-DRIVERS-20261217.md` 第 3 節。
- 不繞過功放保護，不調高增益。第一次出聲前請用戶把音量調到最低並在場；有爆音、異響或發熱立即 `oem stop`。

**倉庫（公開）**
- 不提交：Apple 的檔案（系統映像、`launchd.plist`、FeatureFlags、dyld cache）、廠商韌體、本機校準、手機序號、MAC、token、密碼、載荷。日誌先脫敏。
- 不推送 `main`，不強制推送。從 `work/ios26-stabilize` 開分支，用 PR 合併。
- 不在對話裡索取或接收 token、密碼；需要登入時請用戶自己登入。

**結論**
- 沒在手機上驗證過的，不寫「已修好」。用這四級：`主機測試` → `已編譯` → `實機日誌` → `用戶確認`。
- 「DMA 完成」不等於有聲音，「驅動就緒」不等於能上網。

## 3. 做事方式

1. 開工先讀：本檔 → `STATUS.md` 第一段 → 該任務對應的 README。動到驅動時，先走完 `ANDROID-DRIVERS-20261217.md` 第 8 節的檢查表；查不到原廠依據就不改。
2. 每次上機只改一個變因；載荷、映像、RAM 盤都記錄 SHA256。
3. 內核改動寫在 `haotian-port/*/apply_kernel.py`（對固定的上游提交做錨點替換），不要提交改過的內核原始碼。新改動要有能在主機上跑、而且改回舊值會失敗的測試，並加進 `.github/workflows/kernel.yml`。
4. 同一個測試失敗兩次又沒有新證據，就停下來，把日誌和兩個候選原因交給用戶，不要繼續猜。
5. 缺檔案時先查第 5 節；查不到就問用戶，不要用別的機型的檔案代替。
6. 做完一項：證據放 `haotian-port/<主題>/evidence/<日期>/`，更新 `STATUS.md` 開頭和 `haotian-port/DRIVERS-20261217.md` 的表格，再提交。
7. 用繁體中文回覆用戶，先說結果，再說用戶要做什麼。

## 4. 任務順序

前一項的完成標準沒達到，不要宣稱後一項完成。標「可並行」的不用等。

| # | 任務 | 需要手機 | 完成標準 | 現況（2026-12-24） |
|---|---|---|---|---|
| A1 | 推送修復分支 | 否 | GitHub 上有分支 | 已推送 `work/ios26-stabilize` |
| A2 | 盤點輸入檔（可並行） | 否 | 第 5 節每一項都有「路徑＋SHA256」或「缺，來源是…」 | 已盤點（見第 5 節） |
| A3 | 讓上機腳本能在 Mac 執行（可並行） | 否 | `--help` 能跑，沒有寫死的 Windows 路徑 | 已完成 |
| A4 | 寫唯讀提取工具（可並行） | 測試時要 | 能從手機取出指定檔案，雜湊可重複 | `read_dsu_apfs.py`、`read_firmware_fat.py` 可用 |
| A5 | 修正已確認的 K90 差異 | 否 | 亮度上限與啟動參數改好，測試通過 | 已完成 |
| A6 | 雲端編譯內核並打包 | 否 | Actions 全綠，`pack_kernel.py` 成功 | 已通過（CI 現行 `f1ede8bd`；B3/B5/C1 用本地 CI 源 `7041f81b…` → packed `a7ffe6e4…`，本地工作樹需補 `mc_ce_arm64.c` clobber、未提交；方案 A `0ec1c635` 已回退） |
| B1 | 穩定性 | 是 | 連續兩次運行 900 秒不掉線 | **已通過**（2 × 900 s，`dsu-batt-ab-03`） |
| B2 | 系統服務 → 音樂、相簿 | 是 | 兩個 App 能打開；或取得 `.ips` 崩潰報告 | **已通過**（含電話／拖曳／繪圖／截圖） |
| B3 | 喇叭 | 是 | 用戶確認兩個喇叭都有聲 | **已通過**（實機日誌＋用戶確認）：`input poll` T 18397／B 17555、T→B→both、無保護停止；用戶確認「可以了」 |
| B4 | Wi-Fi | 是 | 能在設定裡連上網路並開網頁 | **未通過**：基線 `f1ede8bd`／`b24f07fc` step 8 RDDM；方案 A 第一步已回退；完整 UniXNU 棧階段 0–3c 已編譯/主機測試、`wifi-mainline` M0 host 編譯，未完成實機驗收 |
| B5 | 藍牙掃描 | 是 | 日誌出現 `bt: done: … LE devices in 10 s` | **已通過（實機日誌）**：`b5-final-run1` PERI 全流程成功、29 LE devices in 10 s、Android 已恢復；iOS `bluetoothd`（`bt=4`）未做 |
| C1 | 身份 `v57` | 是 | 見第 7 節 | **實機日誌通過（180 s）**：`v57`／`V57AP`／`iPhone18,3`、`Misconfigured` 0 次、B3 音訊正常；UI 外觀可另補目視截圖 |
| C2 | 感測器 | 是 | 見第 7 節 | **實機日誌通過（60 s）**：`ramdisk-sensors-fw3.apfs` `5dc5d059…`＋`payload-c2-sensors3.bin` `10193f0b…`；SUID 四類均 `count=1`、accel/ambient_light/proximity 訂閱 err=0，收到 accel 樣本與 ALS/prox 事件，`input26` dispatch；Android `_a` 恢復 |
| C（觸控拖曳等） | 觸控拖曳、繪圖、截圖 | 是 | 見第 7 節 | 已在 B2 由用戶確認正常；若回歸再開 `haotian_input_trace=1` |

B1、B2、B3、B5 已先後達成；B4 仍「未通過」；C1、C2 已達實機日誌級驗收（C2 的 UI 自動旋轉/亮度外觀可再人工目視）。同一時間只有一個 AI 操作手機：目前有其他 session 在跑 B4 UniXNU 實驗（`b4-unixnu-*`），操作手機前先確認手機空閒，且不要動其他 session 的未提交 B4 檔案。

### A1 推送
現已推送 `work/ios26-stabilize` 到 origin；內核 CI 另推送到 `qqraise/haotian-ios26-ci-tmp` 的同名分支（不推 `main`、不強制推）。完成後用 `git ls-remote` 核對。

### A2 盤點
第 5 節之外，再用 `ANDROID-DRIVERS-20261217.md` 第 6 節的唯讀指令，在 Android 上確認 Wi-Fi 實際使用的板級檔。已確認活動槽 `_a` ⇒ 讀 `modem_a`（不是 `modem_b`），原廠 `bd_o2.elf` 125288 B、`regdb_xiaomi.bin` 24278 B、`amss20.bin` 6930496 B、`qdss_trace_config_v2.cfg` 6241 B，`/image/peach` 無 `firmware-2.bin`。

### A3 上機腳本
`run_boot.py`、`provision_var.py`、`read_firmware_fat.py` 直接可用（從 PATH 找 `adb`、`fastboot`）；其餘上機／監控腳本已改為環境變數＋PATH／倉庫根目錄預設。所有進行的上機輪次都用 `boot_autolock_monitor.py`：手機中途掉線時，`run_boot.py` 會因 fastboot 逾時直接退出，留不下記錄。
**必須傳正確的 DSU 指紋**：監控腳本預設 `aefd51cae6dc43a4` 已過時，本機實際是 `--fingerprint f61fa44841707782`，漏傳會在 `oem dsu demand` 直接報 `pinned, aligned DSU metadata not found`。

### A4 唯讀提取工具
`read_dsu_apfs.py`（支援 `--fingerprint`、`--android-slot`）與 `read_firmware_fat.py` 已可用。`tools/apfs_reader.py` 的 `Container(path, image=物件)` 接受任何有 `read(offset, length)` 的物件：
- 系統盤：`oem dsu read OFFSET LENGTH`，取原廠 `launchd.plist` 和 FeatureFlags，不用重新下載 IPSW。
- 資料卷：`oem dsu varread OFFSET LENGTH`，取崩潰報告。

參數是十六進位、4 KiB 對齊、每次最多 4 MiB，接著用 `get_staged` 取回。要先 `oem dsu demand f61fa44841707782`，而且 loader 剛啟動、沒有跑過內核。

### A5 已確認的差異
`ANDROID-DRIVERS-20261217.md` 第 2 節第 3 項（亮度上限）改內核，只在 `fb_haotian=1` 時生效；第 4、6 項在 `build_payload.py` 加 `torch_ma=100 cam=0`。改之前把方案給用戶看。其餘項目先不動。

### A6 編譯與打包
內核只在 GitHub Actions 的 macOS runner 編譯（本機缺 `gmake`、`nproc`、`xnu-deps/26` 快取，冷啟動比 CI 慢且哈希會與已驗證產物不一致）：
```sh
gh api -X POST "repos/qqraise/haotian-ios26-ci-tmp/actions/workflows/466146937/dispatches" \
  -f ref="work/ios26-stabilize" -f 'inputs[wifi]=yes'
gh run watch RUN_ID --repo qqraise/haotian-ios26-ci-tmp && \
  gh run download RUN_ID --repo qqraise/haotian-ios26-ci-tmp -D WORK/ci-kernel
# 內核在 downloaded/<artifact>/xnu-src/xnu-12377.121.6/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837
# 核對 kernel.sha256 後：
python3 haotian-port/audio/pack_kernel.py MACH_KERNEL .tmp/local-inputs/audio-fw \
  --output WORK/kernel-packed --manifest WORK/kernel-packed.json
```
本倉庫也有 `gh workflow run kernel.yml --ref 分支名 -f wifi=yes`；沒有 `gh` 就請用戶在網頁 Actions → `kernel-xnu12377` 執行。編譯失敗先看是哪個 `apply_kernel.py` 步驟。改完必須更新測試，不要放寬錨點檢查。

### B1 穩定性（已通過，保留做法）
映像 `Mu-haotian-dsu-batt-ab-03.img`（`30ee1db2`），先不加 Wi-Fi 和聲音：
```sh
python3 haotian-port/persist-var/scripts/build_payload.py --workdir WORK --no-verify-inputs \
  --mkpayload haotian-port/persist-var/loader/mkpayload.py --loader-version dsu-batt-ab-03 \
  --kernel kernel-packed --ramdisk ramdisk-combined.apfs --return-after 0 --output WORK/payload-b1.bin
```
`WORK` 裡要有 `bootstrap.apfs`。`--return-after` 預設 600 秒會自己返回，B1 一定要設 `0`。
```sh
HAOTIAN_SERIAL=adb看到的序號 python3 haotian-port/autoreboot-fix-20261215/scripts/boot_autolock_monitor.py \
  --image Mu-haotian-dsu-batt-ab-03.img --payload WORK/payload-b1.bin --loader-version dsu-batt-ab-03 \
  --fingerprint f61fa44841707782 --seconds 900 --out WORK/b1-run1
```
掉線後**先取 PMIC 復位紀錄**（`ANDROID-DRIVERS-20261217.md` 第 5 節），它能分辨是電壓、過流、過熱還是 SoC 端復位。再按 `haotian-port/autoreboot-fix-20261215/ROOTCAUSE-20261217.md` 第 4 節的表判斷，找 `UEFI EXCEPTION … elr/esr/far`。

### B2 音樂、相簿（已通過，保留做法）
按 `haotian-port/launchd-jobs/README.md` 用 `build_ramdisk.py` 做出 `ramdisk-services.apfs`，其餘和 B1 相同。補回 560 個按需服務後若出現 Setup 白屏，是 sb26 只校驗 V57AP 地址；用 `haotian-port/sb26-activation/apply_sb26.py` 換入 D27AP 雙地址回退的 `libannibale-sb26.dylib`（`8e13a2d6`），**不要**靠 DENY 排除 `mobileactivationd`。開機等兩分鐘，依序開音樂、相簿、電話，再試圖示拖曳、備忘錄繪圖、截圖。
還是崩潰就用 A4 的工具取 `/private/var/mobile/Library/Logs/CrashReporter/` 的 `Music-*.ips`、`MobileSlideShow-*.ips`，按報告修，不要再加服務碰運氣。

### B3 喇叭（已通過，保留做法）
`build_payload.py` 已有 `--audio-tone`（`haotian_audio_tone=1`）與 `--audio-diag`（`haotian_audio_diag=1`）。第一輪 `--audio --audio-tone` 載荷 `54425c5c` 已確認有聲、無 HALO 保護停止；診斷輪 `--audio --audio-tone --audio-diag` 載荷 `payload-b3-inputpoll-fixed.bin`（`6f357758…`，本地 CI 內核 packed `a7ffe6e4…`、RAM 盤 `ramdisk-services-sb26.apfs` `bccf8b32…`）的 `b3-inputpoll-run2` 捕獲 `AUDIO_IN_MAX` T 峰值 18397、B 峰值 17555，時間序列 T→B→both、無保護停止。重播 `b3-tone-listen2`（T 18407／B 17515）後用戶確認「可以了」，B3 完成標準達標。判讀表見 `haotian-port/audio/ROOTCAUSE-LANE-20261217.md:49-54`，證據見 `haotian-port/audio/evidence/20261224/input-poll.md`。音量仍應在 iOS 內調低並在場，有爆音／異響／發熱立即 `oem stop`。系統鈴聲試聽仍屬另一個 `AVAudioSession` route 0 outputs／`QueueStart -66680` 路由缺口，不在 B3 驗收範圍。

### B4 Wi-Fi（未通過；基線已回退 `b24f07fc`）
RAM 盤用 `build_ramdisk.py --fw-dir` 加入本機 PEACH 固件（已是 `ramdisk-wifi-sb26.apfs` `f30ea68c`，含 560 服務與 sb26 修復），載荷用 `build_payload.py --wifi --wifi-mac-file WORK/wifi-mac.txt`（`wifi_mac=@factory`）；系統服務不能省，缺 `configd` 時驅動正常也不會有網路。韌體分區按 Android 活動槽選擇：目前 `_a` ⇒ `read_firmware_fat.py --partition modem_a --serial xnuloader --loader-version dsu-batt-ab-03`，先 `--list /image/peach` 看實際檔名。板級檔用 `bd_o2.elf`（改名 `bdwlan.elf`），監管檔用 `regdb_xiaomi.bin`（改名 `regdb.bin`），不要用原本就叫 `bdwlan.elf` 的那個。步驟與各階段成功日誌見 `haotian-port/wifi-peach-20261215/README.md`。

**已知失敗點（輪次 A `b24f07fc`／輪次 B `9ef1d52c`）**：step 7 BHIe 573–574 ms 進 AMSS（EE=2）正常；step 8 固定點 `SYS_ERR: MHI status 0xff05, EE=3 (RDDM), ERRDBG2/3=0xcafecace`、`channel 20: no answer`、`ath12k failed to power up :-5`，用戶態 `wifid: No matching driver found` ⇒ 開關點不動。`pcie_ipcr64=1` 無效；`/image/peach` 無 `firmware-2.bin`（僅為 Linux 相容層雜訊）；原廠 `buf_len=0x8000`／`event_ring=1`／`ee_mask` 均已等價，無可改項。

**方案 A 第一步已嘗試並回退（`aa67d0d`）**：對齊 UniXNU Ath12kWifi，先只移植 QMI MLO 欄位＋按需 DDR TLV（提交 `53ca821`，CI Run `51503025263` 全綠，內核 `29dc6fca` → 打包 `0ec1c635`）。載荷 `9f0714f7`（`loader_return_after=0`）與 `e197d7df`（`loader_return_after=60`）兩次均卡在 Apple logo／75%，`oem log`、`getvar result`、`oem stop`、`get_staged` 全部逾時，連 60 s 自動返回也未觸發；PMIC PON 無 UVLO／OCP／過熱／看門狗，屬早期 CPU／中斷停擺。原因是 QMI 補丁不可獨立移植：`prepare.sh` 還改了 `wmi.c`、`mac.c`、`dp_rx.c`、`boot.c` 並編譯完整 Linux `mac80211`／`cfg80211`，而本樹用手寫 MHI＋`lx_80211.c`。已移除 `apply_unixnu_qmi.py`／`test_unixnu_qmi.py` 與 `kernel.yml` 對應步驟，載荷／loader 回到 `b24f07fc`（`f1ede8bd`，`b4-rollback-run1` 180 s 全存活、`android_restored: true`），證據見 `haotian-port/wifi-peach-20261215/evidence/20261224/unixnu-qmi-patch-failure.md`。開源對照：小米 15（dada）HackiOS 同路線也卡固件崩潰；UniXNU 完整 ath12k＋mac80211＋cfg80211 與 haotian 主線 Linux `XiaoMi15pro-Mainline`（Linux 7.2 `ATH12K`＋`MAC80211`＋`CFG80211`＋`MHI_BUS_PCI_GENERIC`＋`QRTR_MHI`）在同一台機跑通 ⇒ 硬件無問題，差距在 XNU 側驅動棧。

**目前並行的完整棧路線（均未完成 B4 實機驗收）**：`haotian-port/unixnu-wifi/` 已走到階段 3c（en0 數據路徑 `annibale_net` ↔ `nw_wifi_tx_packet_ex`），階段 0–3c 皆本地 CI 編譯＋主機測試、未鏈入最終雲端內核亦未通過 B4 實機驗收（先前 `68710f90` 上機 10 秒內 loader `firmware-fault`，兩個候選原因待判）；`haotian-port/wifi-mainline/` M0 只做主機編譯標準 Linux MHI host（尚未鏈入最終內核、未上機），見 `STATUS.md` 頂端各節。**不要**把 QMI MLO／按需 DDR TLV 補丁再單獨移植，操作手機前先確認無其他並行 session。

### B5 藍牙（已通過，實機日誌）
活動槽 `_a` 的 `bluetooth_a` 實際為 `brh*`（WCN7861 Peach v2），先用 `read_firmware_fat.py --partition bluetooth_a --serial xnuloader --loader-version dsu-batt-ab-03 --list /image` 核對，**不要**沿用舊文件 `bluetooth_b` 假設。取 `brhperifw20.tlv`（19,884 B）、`brhperinv20.bin`（741 B）、`brhbtfw20.tlv`（227,932 B）、`brhbtnv20.bin`（13,439 B）並與共用 `tmel_peach_20.elf` 放入 fw 目錄（舊 `gng*` fallback 保留）；以 `build_ramdisk.py --fw-dir` 打包出 `ramdisk-wifi-peri.apfs`（`682aab77…`，21 固件檔）。`build_payload.py --wifi --bt 3 --wifi-mac-file ...` 會自動附加 `pcie_bt_en=1 bt=3 pcie_sleep_clock=board pcie_smps_hpm=1 pcie_aop_pdc=1`。最終通過輪：本地 CI 內核 packed `a7ffe6e4…`＋`ramdisk-wifi-peri.apfs`＋`payload-b5-final.bin`（`6dd1620f…`），`b5-final-run1` 40 s 內完成 `PERI GET_VERSION`→`8 Mbps ACK`→`brhperifw20.tlv`/`brhperinv20.bin`→`PERI RESET`→`tmel_peach_20.elf`→`ACTIVATE BT`→`brhbtfw20.tlv`/`brhbtnv20.bin`→`post-FW HCI_Reset`→LE scan，日誌 **`bt: done: … 29 LE devices in 10 s`**、`android_restored: true`。證據見 `haotian-port/bluetooth/evidence/20261224/b5-device-run.md`。iOS `bluetoothd` 實際掃描/配對（`bt=4`，需用戶態 `BLUETOOTH=1` 部件）尚未驗證。本地 CI 建出的核心若未在本地工作樹補 `mc_ce_arm64.c` 的 `v0..v4` clobber 會 `minicrypto sha384 self-test` panic；此補丁僅本地、不提交。

## 5. 不在倉庫裡的輸入檔

| 檔案 | SHA256 | 來源 |
|---|---|---|
| `Mu-haotian-dsu-batt-ab-02.img` | `350ce7db9ddc32cc06f03f0665fd13006655c97337c1c555a24c8e9d647ab4b7` | 修復包 zip |
| `Mu-haotian-dsu-batt-ab-03.img` | `30ee1db2`（完整值見 `STATUS.md`） | 本機重建 loader（直接 PSCI reboot，提交 `b097525`） |
| `ramdisk-combined.apfs` | `b82c4d1b4f4f863f8744c1990a078b0e925abfec1836a3b81d0cd7fa32ab6a7b` | 舊構建機 `~/haotian-tests/20261215-combined/` |
| `ramdisk-services-sb26.apfs` | `bccf8b32` | B2/B3/C1 本機生成（560 服務＋sb26 D27AP 修復 dylib `8e13a2d6`） |
| `ramdisk-wifi-sb26.apfs` | `f30ea68c` | B4 本機生成（同上＋PEACH 固件 17 項） |
| `ramdisk-wifi-peri.apfs` | `682aab77` | B5 本機生成（560 服務＋sb26 dylib＋`brh*`/`tmel_peach_20.elf` 等 21 固件檔） |
| `kernel-packed`（B1/B2/B4 輪次 A、B） | `f1ede8bd`（源 `babbc81b`） | CI `3a77e8eb`＋`audio/pack_kernel.py` |
| `kernel-packed`（B3/B5/C1 本地 CI） | `a7ffe6e4`（源 `7041f81b`） | 本地 CI（本地工作樹補 `mc_ce_arm64.c` clobber）＋`audio/pack_kernel.py` |
| `kernel-packed-qmi`（方案 A，已回退不再用） | `0ec1c635`（源 `29dc6fca`） | CI Run `51503025263`／`53ca821`；載荷上機卡 75% 後於 `aa67d0d` 回退 |
| `payload-b3-inputpoll-fixed.bin` | `6f357758` | B3 診斷輪（`--audio --audio-tone --audio-diag`） |
| `payload-b5-final.bin` | `6dd1620f` | B5 最終輪（`--wifi --bt 3`） |
| `payload-c1-v57.bin` | `2f034c88` | C1 `--identity v57`（`payload entry 'identity' size 4`） |
| `bootstrap.apfs` | `4bf011b5fea3ab60775960379f8d9d026321640fc00fa2d8d852166c91bc981e` | 同上 |
| CS35L43 韌體 5 個 | 寫在 `audio/pack_kernel.py` | 手機 `odm` 分區 `/firmware` |
| `crus_calr.bin`（校準） | `c800d365`（本機專有） | 手機 `persist` 分區 `/audio/`，放在 `.tmp/local-inputs/audio-fw/` |
| 感測器設定／校準樹 `.tmp/local-inputs/sensors/tree` | 508 檔，含本機校準（本機專有） | Android `_a` 唯讀取出（`vendor/etc/sensors` 5、`odm/etc/sensors` 77、`mnt/vendor/persist/sensors` 426）；**不可提交** |
| `ramdisk-sensors-host-test.apfs` | `398bd67d`（本機專有，含校準） | C2 host 測試產物，只留 `.tmp`，不可提交 |
| `ramdisk-sensors-fw3.apfs` | `5dc5d059`（本機專有，含校準） | C2 實機驗證 RAM 盤（508 sensor＋21 firmware；含 14 個 persist 種子）；只留 `.tmp`，不可提交 |
| `payload-c2-sensors3.bin` | `10193f0b` | C2 實機驗證載荷（`--wifi --wifi-mac-file`，`pcie=10`、`--return-after 0`） |
| 原廠 `launchd.plist`、`FeatureFlags/Domain/` | — | 手機上的 23G90 系統盤（A4）或用戶自己的 IPSW |
| `mkapfs.py` | — | `iola1999/hackios-xnu-userland` 的 `tools/apfs/` |
| PEACH Wi-Fi、藍牙韌體 | 取出時記錄 | 手機 `modem_a`（目前 `_a` 槽）、`bluetooth_a` |
| iOS 系統盤 | demand 指紋 `f61fa44841707782` | 已作為 DSU 裝在手機上；指紋只適用這台 |

12-16 的工作留下過較新的 RAM 盤和韌體，路徑在文件裡寫作 `device-test-20261216/`、`next/`。先問用戶這些檔案在哪台電腦上。

## 6. 環境與指令

- Mac（Apple Silicon）：`adb`、`fastboot` 37.0.3 在 PATH（`/opt/homebrew/bin` 或 `~/Library/Android/sdk/platform-tools`）。腳本需要 Python 3.10 以上（`Path.write_text(newline=...)`、`X | None`）；本機用 Homebrew `/opt/homebrew/bin/python3`（3.14），系統 `/usr/bin/python3` 是 3.9.6，跑測試前先把 `/opt/homebrew/bin` 放到 PATH 前面。本機沒有 `gmake`、`nproc`、`xnu-deps/26` 快取，正式內核仍以雲端 Actions 為準；依使用者要求 B3/B5/C1 已改用本地 CI 建置，**本地工作樹**另補 `xnu/files/osfmk/minicrypto/mc_ce_arm64.c` 的 `v0..v4` clobber（未提交本倉庫），否則會 panic `minicrypto: sha384 self-test failed`。
- 內核 CI 跑在 `qqraise/haotian-ios26-ci-tmp` 的 `kernel-xnu12377`（`macos-26-intel` 交叉編 ARM64，`wifi=yes` 約 23 分鐘；見 A6）。`SETUP.md`、`REPRODUCE.md` 是按 Windows 主機加虛擬機寫的；編用戶態的 `userland.yml` 在另一個倉庫 `to-mid/haotian-kernel-ci`（本倉庫的副本在 `github-kernel-repo/`），`build.yml` 的 userland 部分只是範本。
- 手機目前 Android 活動槽 `_a`、已開 USB 偵錯（舊文件的 B 槽是 12-16 的狀態）。進 iOS 後 adb 不通是正常的，改用 `fastboot -s xnuloader`。`boot_autolock_monitor.py` 必須帶 `--fingerprint f61fa44841707782`。
- 內核運行中可用 `oem log`、`getvar result`、`oem screenshot`、`oem stop`，不能 `stage`。`oem sh` 曾經只被接受、沒有輸出，不要依賴它。

主機測試（不需要手機和韌體，改動前後都要跑）：
```sh
for t in launchd-jobs/test_restore_jobs wifi-peach-20261215/test_preflight \
         wifi-peach-20261215/test_read_firmware_fat sensor-wifi/test_apply_kernel \
         persist-var/loader/test_battery_policy persist-var/loader/test_fault_state \
         persist-var/loader/test_boot_safety persist-var/scripts/test_scripts \
         audio/test_audio_mount display-lock/test_preferences; do
  python3 haotian-port/$t.py || echo "失敗：$t"
done
```
需要內核樹的測試由 `kernel.yml` 執行；`test_restore_jobs.py <mkapfs.py>` 另跑 7 項含感測器樹驗證與整盤打包測試，`bluetooth/test_peri.py`/`test_apply_kernel.py` 需要內核樹。

## 7. 之後的任務

- **B3（已通過）**：T/B 兩聲道測試音已由用戶確認「可以了」、`AUDIO_IN_MAX` 診斷已取得；保留證據 `haotian-port/audio/evidence/20261224/input-poll.md`。iOS 設定試聽系統鈴聲仍因另一個 `AVAudioSession` route 0 outputs／`QueueStart -66680` 系統音頻路由缺口而無聲，屬獨立後續工作。
- **B4 後續（未通過）**：不要再把 QMI MLO／按需 DDR TLV 補丁單獨移植；目前並行推進完整 UniXNU Ath12kWifi 棧（`haotian-port/unixnu-wifi/` 階段 0–3c 已本地 CI 編譯＋主機測試，尚未完成 B4 實機驗收；先前 `68710f90` 上機 10 秒內 loader `firmware-fault`，需先釐清板級 `nw_board` 空間越界或 loader/內核並發存取兩候選原因）或 `wifi-mainline/` M0（僅 host 編譯）。B4 維持「未通過、基線 `b24f07fc`」。操作手機前先確認無其他 AI 在使用。
- **C2 感測器（實機日誌已通過）**：`build_ramdisk.py --sensors-dir` 已就緒；以 `/fw/<rel>`＋`etc/var.skel` 的 `/private/var/annibale/vendor|odm`→`/annibale/fw/...` symlink 與 persist 頂層校準檔 `f` 複製，未改內核。`c2-sensor-run3` 60 s（`payload-c2-sensors3.bin`、`ramdisk-sensors-fw3.apfs`、本地核心 `a7ffe6e4…`）：FastRPC sensors session 與 `apps_std` 讀本機設定成功；SUID 四類 `count=1`；`accel`、`ambient_light`、`proximity` 訂閱 err=0 且收到事件，`input26` ALS/prox dispatch 成功；`android_restored: true`。證據見 `haotian-port/sensors/evidence/20261224/c2-sensor-success.md`。**不開** `sensors_hw_i2c=`、`sensors_probe=`、`sensors_scan=`，不動 GPIO36–39/48–51/74；`persist` 校準資料不提交。殘留 `apps_std` ext 33 (ftrunc/frename) ENOSYS 非阻塞，另案可補。UI 自動旋轉／亮度外觀可再人工目視確認。
- **C1 身份 `v57`（日誌級已通過）**：`c1-v57-run2` 180 s 存活、`identity v57`／`V57AP`／`Darwin 25.6.0 iPhone18,3`、`Misconfigured` 0 次、B3 音訊正常；設定頁/圖示/狀態列的人工目視外觀確認尚未另拍截圖，可在後續空檔補拍。
- **觸控拖曳、繪圖、截圖**：B2 已由用戶確認正常；若之後回歸，再開 `haotian_input_trace=1`，不要先改觸控解碼。
- **振動（CS40L26）、相機、行動網路**：各是獨立的移植工作，開工前先寫方案給用戶選。
- **真正的 `darwin_var` 分區**：不可逆，只有用戶決定並完成備份後才做。

## 8. 已經試過、不要重走

- USB CDC-ACM 序列埠、UniXNU 啟動鏈、「UFS 認不到 LUN」：見 `README.md`「明确作废的结论」。
- 「387 秒那次重啟是看門狗咬狗」：證據不足，那份記錄來自另一次啟動。
- `sleepd` 缺失、自動鎖屏、電量不足、loader 逾時：都已排除，不是重啟原因。
- 用常亮或防休眠來避免重啟：不是修復，不採用。
- 把 PEACH 當成 WCN7850、把 lane 0 當成喇叭輸出、Wi-Fi 板級檔用 `bd_p81.elf`：都是錯的。
- B2 白屏靠 DENY 排除 `mobileactivationd` 或削減按需服務：錯的，根因是 sb26 D27AP 激活 hook 地址未命中。
- Wi-Fi 開關點不動歸因 `configd` 缺失或 `firmware-2.bin` 缺失：都已排除（`configd` 在跑；本機 `/image/peach` 無 `firmware-2.bin`，step 7 已正常進 AMSS；是 step 8 固件 EE=3 RDDM）。
- `pcie_ipcr64=1`（輪次 B）或盲補 MHI `buf_len`／`m2_no_db`（候選 2）：無效／已等價，勿重試。
- 單獨移植 UniXNU QMI MLO／按需 DDR TLV 補丁（`53ca821`）：兩次上機卡 Apple logo／75%、無內核日誌、連 `loader_return_after=60` 都沒觸發（`9f0714f7`、`e197d7df`），已於 `aa67d0d` 回退；缺少完整 `mac80211`／`cfg80211` 與 `wmi.c`／`mac.c`／`dp_rx.c`／`boot.c` 時不可獨立套用，勿重試。
- 照抄小米 15 標準版（dada）的 BDF／regdb：dada 用 `bd_o1*.elf`，haotian 必須 `bd_o2.elf`＋`regdb_xiaomi.bin`。
- 本機交叉編譯內核：正式版仍用雲端 CI；若依要求用本地 CI，本地工作樹必須補 `mc_ce_arm64.c` 的 `v0..v4` clobber（未提交），否則 `minicrypto: sha384 self-test failed` panic，勿把未補的本地核心上機。
- 把系統鈴聲試聽無聲歸因 B3 功放：B3 兩聲道測試音已由用戶確認，系統鈴聲無聲是獨立的 `AVAudioSession` route 0 outputs／`QueueStart -66680` 系統音頻路由缺口。
- 把感測器設定／校準檔提交進倉庫或放進映像外的地方：本機 `persist` 含校準，只留在 `.tmp/local-inputs/`，以 `build_ramdisk.py --sensors-dir` 打入暫存 RAM 盤。
- 以為 FastRPC `apps_std` 可直接讀 `/fw` 或把 symlink 指向 `/fw`：flash-root 啟動時 VFS 沒有 `/fw`，必須指到 `/annibale/fw/vendor`、`/annibale/fw/odm`，persist 目錄保持可寫並以 `etc/var.skel` 的 `f` 行種子複製頂層校準檔；只建空目錄或指 `/fw` 會讓 `apps_std` 全回 ENOENT（見 `haotian-port/sensors/evidence/20261224/` 三輪證據）。
- 處理 B4 時不要碰其他並行 session 的 `haotian-port/unixnu-wifi/`、`haotian-port/wifi-mainline/`、`haotian-port/wifi-unixnu/` 等未提交檔案，也不要與其他 AI 同時操作手機。

## 9. 回報格式

```
任務：B2 音樂、相簿
結果：音樂能打開；相簿仍崩潰（證據：實機日誌）
改了什麼：…（檔案、提交）
用的檔案：映像／內核／RAM 盤／載荷的 SHA256 前 8 碼
下一步：…
需要你做：…
```
