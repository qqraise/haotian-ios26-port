# B4 Wi-Fi 完整棧實機通過（UniXNU Ath12kWifi，2026-12-24）

**結果：使用者確認在 iOS 26 設定連上 WPA2-PSK 網路後，Safari 可正常開啟網頁。**
手機已返回 Android `_a`；無 panic。本文件只記長度、頻率、狀態與計數，不記 SSID、BSSID、密碼或區網 IP。

## 最終產物

| 項目 | SHA256 前 8 碼 |
|---|---|
| loader `Mu-haotian-dsu-batt-ab-03.img` | `30ee1db2` |
| DSU fingerprint | `f61fa44841707782` |
| RAM disk `ramdisk-wifi-sb26.apfs` | `f30ea68c` |
| kernel packed `kernel-packed-unixnu33` | `95da499c` |
| 最終使用者 payload `payload-b4-unixnu-user2.bin` | `131f94ee` |

最終 payload 內核為本地內核樹（`xnu26/build-macos.sh`）以 `wifi_debug=0x60 net_trace=80 net_names=1` 打包；未改預設的 `wifi_mac` 注入方式。

## 關鍵修正（依上機順序）

1. **Host DDR 對齊與連續 pool（run24/run25）**：SMMU IOVA base 設 `0x97fff000`，讓 MHI sink 後第一個 4 KiB 留在 lowdma 起點，`HOST_DDR` pool 從 IOVA `0x98000000`（128 MiB 對齊）開始；預留 `0x710000 + 0x3f4000 + 0x1000 = 0xb05000` 連續 pool 依序回覆 QMI types 1/4/11。固件接受 QMI RESPOND_MEM，載入 `tmel_peach_20.elf`、BDF、board、PHY、QDSS，`qmi firmware ready`。
2. **內核控制客戶端／精簡 WPA2-PSK supplicant（`board/unixnu_wifi_sta.c`）**：attach 一條內部 control session，將 mainline 的 SCAN/JOIN 請求翻成 cfg80211 control request，實作 scan、open/WPA2 auth+assoc、四向握手、`SET_KEY`、`SET_PORT`；加密使用元件 `nw_crypto.c`（`build_component.py` 加入建置來源，共 129 個 objects），公開符號以 `nwk_nw_*` 前綴供 board 呼叫。
3. **en0 link up（run33）**：mainline 的 `link_update` 只在 signal 變更時觸發，改在 `connect_done(0)` 直接 `annibale_net_link_state(true)`，失敗／leave／link lost 放下。
4. **TX buffer free 修正（run31 panic → run32 起無 panic）**：`u_buf_release` 原本把 `frame`（`base+16`）交給 `kfree_data`，link up 後第一個 IPv6 TX 即 `zalloc.c:1166` panic；改 free `base = context - 16`。
5. **MAC 一致化（run32 → run33）**：board 解析 boot arg `wifi_mac`，同步透過 `u_fw_get("wlan_mac.bin")` 餵給 `nw_board_mac()`，並在 attach 前設定 en0/station address；之前 en0 用零/預設 MAC 而 wlan0 用隨機 MAC，DHCP offer 被濾掉。
6. **SET_KEY 空 attr 修正（user run1 轉圈 → user run2 成功）**：`SET_KEY` 原本附帶長度 0 的 `KEY_SEQUENCE` attr；`nw_control_get()` 回傳非 NULL，`cfg80211_validate_key_settings()` 對 CCMP 要求 `seq_len == 6`，兩把 key 皆回 `INVALID`，所以 link 雖起來但無法收發加密資料、設定頁一直轉圈。移除該 attr 後金鑰安裝成功。此修正也加了反向 regression 測試。

## 實機驗證摘要

- **連續 host pool run**：固件 `firmware memory ready`、`qmi firmware ready`、HTC/WMI 起來、en0 attach。
- **scan run**：`supp scan done`、`ops scan done (bss 9)`。
- **開放網路 run**：DHCP 取得 IPv4、DNS 往返、`net: 123 frames sent / 77 received / dropped 0`、iOS `NWPath satisfied (en0[802.11], ipv4, dns)`。
- **頻道掃描／WPA2 dummy run**：指定 37 頻道掃描成功（BSS 9）；WPA2 dummy 密碼流程完成 auth/assoc、M2 送出 3 次且 `supp EAPOL status acked=1`（因 MIC 不正確 AP 重送 M1 後 timeout，符合預期）。
- **使用者 run1**（`payload-b4-unixnu-user.bin` `2d38e8c1`，kernel `5ec51d92`）：使用者在設定頁選 WPA2-PSK 網路連線；日誌見 auth/assoc、M2、M4、EAPOL ACK=1、`supp installing keys (gtk 16)`，但兩個 `SET_KEY` 回 `status=1 (INVALID)`，link 起來後拿不到可用加密資料，設定頁轉圈。
- **使用者 run2**（`payload-b4-unixnu-user2.bin` `131f94ee`，kernel `95da499c`）：使用者確認瀏覽器可開網頁；日誌統計 `22,112 frames sent (3.0 MB), 41,338 received (52.6 MB), dropped: 0 out, 0 in`，有大量 DNS、Apple/網頁 HTTPS 流量（例：`www.apple.com`、`sina.cn`、`www-cdn.icloud.com` 等），`android_restored: true`，無 panic。

## 測試

```sh
python3 haotian-port/unixnu-wifi/test_build_component.py
python3 haotian-port/unixnu-wifi/test_apply_board.py
python3 haotian-port/unixnu-wifi/test_apply_link.py
python3 haotian-port/unixnu-wifi/test_apply_peach.py
python3 haotian-port/unixnu-wifi/test_payload_radio.py
```

全部 PASS（2026-12-24）。`test_apply_link.py` 檢查 supplicant 符號、link-up 呼叫、TX free 基底與禁止空的 `KEY_SEQUENCE` attr；`test_build_component.py` 檢查 `src/nw_crypto.c` 注入與唯一錨點；`test_apply_board.py` 檢查 `wifi_mac`/`wlan_mac.bin` handoff 與 host pool。

## 備註

- 目前 WPA2-PSK 支援 CCMP + PSK、非 MFP-required；SAE/WPA3、TKIP group key 未實作。此機使用者網路為 WPA2-PSK，已通過。
- 最終有效 kernel/payload 只在本地 `.tmp/local-inputs/work`，未提交任何映像或韌體；提交物只有原始碼、腳本、測試與本證據。
