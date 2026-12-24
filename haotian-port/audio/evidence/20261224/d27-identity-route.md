# iOS 26 syssound route: D27AP / iPhone14,7 identity and AID8008 (2026-12-24)

## Root cause
- The current 23G90 DSU system volume is `iPhone14,7` / `D27AP` (not the earlier
  D84AP image that shipped `AID8023`). It contains only
  `/Library/Audio/Tunings/AID8008/{VAD,AU,HAL,VPVX,Sidetone}`.
- `audio_identity.c` still identified audio processes as `iPhone16,2` / `D84AP` /
  `AcousticID 8023` / `MGGetProductType 0xaf4ede83`. VirtualAudio therefore opened
  `/Library/Audio/Tunings/AID8023/VAD/graph_configurations.plist`; the file is
  absent, the loader helper logged `Exception getting configuration data from
  /Library/Audio/Tunings/AID8023/VAD/graph_configurations.plist : Could not construct`
  and `VA Init Status: 1`.
- HALDeviceManager then kept only the non-Speaker allow-list devices
  (`Hawking`, `Actuator`, `Null_Device`), omitted `Speaker` and `Codec`, and
  `sound_test` reported `route: 0 outputs` and `queue-start status=-66680`.

## Fix
- Resolved the current 23G90 D27AP device tree (`DeviceTree.d27ap.im4p` from
  `iPhone14,7_26.6.2_23G90_Restore.ipsw`): model `iPhone14,7`, board `D27AP`,
  `/product/product-id` `c495d34c5d5b2b33e0e978ef0aeed9ef9654cb1f`,
  `/product/audio/acoustic-id` `0x1f48` (8008).
- Matched that product-id in the local 23G90 MobileGestalt product table → numeric
  product type `0x557f4651`.
- `haotian-port/audio/audio_identity.c` now returns `ProductType=iPhone14,7`,
  `HWModelStr=D27AP`, `marketing-name=iPhone 14`, `AcousticID=8008`, and
  `MGGetProductType=0x557f4651` for `audiomxd`/`mg_test`; the 23G90
  VirtualAudio product table maps `0x557f4651` to internal ProductID 17.
  The missing `IODeviceTree:/product/audio` bridge now returns
  `{0x48,0x1f,0,0}` (8008).
  `artwork_probe.c` and `ArtworkDeviceProductDescription` now expect `iPhone 14`.
- Host regression test: `python3 haotian-port/audio/test_identity.py` (2 tests).

## Artifacts (local; not committed)
| Input | SHA256 |
|---|---|
| loader image `Mu-haotian-dsu-batt-ab-03.img` | `30ee1db2…` |
| packed kernel `a7ffe6e4…` (local CI source `7041f81b…`) | `a7ffe6e4428357e50c45ba80d7403f9582b493bd29803dfc5965398666131ca8` |
| debug ramdisk `ramdisk-audio-d27-dbg.apfs` | `44ff93ece75d832b24a5330fa8c3cde12dae1c91ba5940aa4ddce3137cee1595` |
| debug payload `payload-audio-d27-dbg1.bin` | `543e222ba81d1d9f19cf5bacfa3c47d4bdb4a7381a76d378d5d3e77132e8316c` |
| clean ramdisk `ramdisk-audio-d27.apfs` | `bbaa09e39634d9f9e5fcd7667cd058887d54261d857ae21d30f385e726ba7dd7` |
| clean payload `payload-audio-d27-final.bin` | `0f43c130cc7e540f3cd10760078d928bbf1f7378352221be60a534d4ea88c31d` |

## Device evidence (`audio-d27-run1`, 95 s, monitor `android_restored: true`)
Identity and routing excerpts from `.tmp/local-inputs/work/audio-d27-run1/final.log`:

```
annibale: audio config: donor AcousticID 8008 enabled
annibale: audio identity: iPhone14,7 / D27AP / MG 0x557f4651 ready
mg_test: AcousticID = ... value = +8008
annibale: audio config: missing audio node bridged to product entry
VirtualAudio_PlugIn.mm:2135  VA Init Status: 0
HALDeviceManager.cpp:551  Newly connected device located. UID: "Speaker", AudioObjectID: 35
HALDeviceManager.cpp:551  Newly connected device located. UID: "Codec", AudioObjectID: 48
VirtualAudio_PortManager.cpp:279  Created and published port ... type: pspk; uid: Speaker ... conn: 1; rout: 1
sound_test: route: 1 output, volume 0.50
sound_test: route:   Speaker ... (Speaker)
sound_test: route: the system's output context is there, 1 device
sound_test: phase=queue-start event=end ... status=0
haudio: dual protected amplifiers playing
haudio: input poll #0 t_ms=81 T=6488/6488 B=6372/6372 ok=1
annibale-audio: 3.07 s written at 47999 frames a second, 0.89 s of it sound, peak 13% of full scale
daudio: PCM drained: sent 589 done 589 backlog 0 inflight 0 completion_error 0
haudio: dual protected amplifiers standby
```

`audio-d27-run1` used the debug shim with a transposed initial numeric literal
(`0x51467f55`, so PlatformUtilities logged `ProductID to int is: 0` / not handled);
VirtualAudio's 23G90 table maps the corrected `0x557f4651` to internal ProductID 17.
The production shim and clean payload use the corrected value.

## Clean production artifact device run (`audio-d27-final-run1`, 110 s)

Artifacts listed in the table above (`ramdisk-audio-d27.apfs` bbaa09e3…,
`payload-audio-d27-final.bin` 0f43c130…) were booted with monitor
(`survived_seconds: 110`, `result_after_stop: returned 1441823 0`,
`android_restored: true`), using the standard non-diagnostic RAM image (no
`OS_ACTIVITY_DT_MODE`). Selected lines from
`.tmp/local-inputs/work/audio-d27-final-run1/final.log`:

```
annibale: audio config: donor AcousticID 8008 enabled
annibale: audio identity: iPhone14,7 / D27AP / MG 0x557f4651 ready
mg_test: ProductType = ... {contents = "iPhone14,7"}
mg_test: AcousticID = ... {value = +8008, type = kCFNumberSInt32Type}
mg_test: MGGetProductType() = 0x557f4651
artwork_probe: direct/bulk/hashed direct/hashed bulk ArtworkDeviceProductDescription=iPhone 14 verified=1
annibale: audio config: missing audio node bridged to product entry
sound_test: route: 1 output, volume 0.50
sound_test: route:   Speaker ... (Speaker)
sound_test: route: the system's output context is there, 1 device
sound_test: phase=queue-start event=end ... status=0
haudio: dual protected amplifiers playing
annibale-audio: 5.24 s written at 46128 frames a second, 0.87 s of it sound, peak 16% of full scale
daudio: PCM drained: sent 957 done 957 backlog 0 inflight 0 completion_error 0
haudio: dual protected amplifiers standby
```

This confirms the production identity build, route 1 Speaker output, AudioQueue
start status 0, and protected system PCM delivery on the device. The remaining
acceptance level is the user listening to Settings > Sounds & Haptics ringtone
preview.

## Status
- `主機測試`: `test_identity.py` 2/2, `test_audio_mount.py`, build script signed.
- `已編譯`: local CI packed kernel `a7ffe6e4…`; identity library / probe rebuilt.
- `實機日誌`: VirtualAudio initialized, route 1 Speaker, AudioQueueStart 0,
  system PCM through protected T/B path.
- `用戶確認`: Settings ringtone preview audibility pending user listening test.
