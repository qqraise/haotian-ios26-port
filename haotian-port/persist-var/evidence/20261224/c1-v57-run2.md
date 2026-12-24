# C1 身份 v57 第二次單變因實機輪次（2026-12-24，180 s 完整）

## 檔案與單一變因
- 與第一輪相同載荷：`payload-c1-v57.bin`
  `2f034c885a3bdfe55feaae180ee58599bcd0d72247f5c4c64ae7f91fdbce4378`
  （entries 含 `identity=v57\0`；內核 packed `a7ffe6e4428357e50c45ba80d7403f9582b493bd29803dfc5965398666131ca8`
  源本地 CI `7041f81b…`；RAM 盤 `ramdisk-services-sb26.apfs` `bccf8b326366eb4b11dfe30d0b3549e1986d9445261bdd1bf3f3a6f9a6f31be0`；
  loader `Mu-haotian-dsu-batt-ab-03.img` `30ee1db2…`；指紋 `f61fa44841707782`）。
- 唯一變因仍是 loader `identity=v57`（本輪未改音訊 shim、未改感測器或其它 cmdline）。
- 輸出：`c1-v57-run2`（`boot_autolock_monitor.py --seconds 180 --initial-delay 30 --step 10 --keep-every 30`）。

## 結果
- **180 s 完整存活**：`survived_seconds: 180`、`result_after_stop: returned 1441823 0`、`android_restored: true`。
- 身份生效：
  - `payload entry 'identity' size 4`
  - `identity v57`
  - `GenericARMPE: platform "V57AP"`、`hardware target : v57ap`
  - `Darwin 25.6.0 iPhone18,3`（`uname` 同樣為 `iPhone18,3`）
- 安全/穩定：`Misconfigured` 0 次、`THE KERNEL HUNG` 0 次、`EXC_CORPSE` 0 次、無真正 panic（唯一含 `panic` 的字串是 `no darwin_nvram: NVRAM and panic logs are not kept`）。
- B3 測試音仍正常，保護輸入有兩聲道峰值：
  - `input poll #0 t_ms=50 T=18397/18397 B=0/0`
  - `input poll #2 t_ms=351 T=0/18397 B=17515/17515`
  - `input poll #4 t_ms=738 T=18397/18397 B=17515/17515`
  - `input poll #6..#11` 衰減後回 0；雙功放 play→standby，無保護停止。
- 音訊 shim 未改，仍注入 `iPhone16,2 / D84AP / MG 0xaf4ede83`；系統 `sound_test` 仍為
  `route: 0 outputs`、`QueueStart -66680`（既有系統鈴聲路由缺口，與本輪 v57 無關）。
- 第一輪 `c1-v57-run1` 的 140 s 中斷原因為外部並行 B4 輪次 `oem stop`；第二輪無並行干擾，完整跑滿 180 s。

## 備註
- 日誌級 C1 已完成；設定頁/圖示/狀態列的人工目視外觀確認尚未另拍截圖，若要逐項目視可在下一輪空檔補。
