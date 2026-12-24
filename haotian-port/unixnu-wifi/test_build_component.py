#!/usr/bin/env python3
"""Host test for the stage-1 UniXNU component build wiring (no phone, no kernel tree)."""
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_component  # noqa: E402
import kernel_target  # noqa: E402

ROOT = HERE.parents[1]


def main():
    assert build_component.ATH12KWIFI_REPO == "https://github.com/UniXNU/Ath12kWifi.git"
    assert build_component.ATH12KWIFI_COMMIT == "aa9a1b024ffb5ca782fda6a4f43c23e32f5383af"
    assert build_component.SHENG_REPO == "https://github.com/UniXNU/UniXNU-sheng.git"
    assert build_component.SHENG_COMMIT == "7ef60815836d540da312697b89712956094d2a77"
    assert build_component.MIRROR == "https://mirrors.tuna.tsinghua.edu.cn/git/linux-stable.git"
    assert build_component.KERNELORG.endswith("/stable/linux.git")
    assert build_component.BUILD_SCRIPT == "scripts/build-ath12k-wifi.py"
    assert build_component.APPLY_PEACH.is_file()
    assert "ATH12K_PEACH_HOOK" in build_component.PREPARE_HOOK
    assert "out/ath12k-src" in build_component.PREPARE_HOOK
    assert build_component.PREPARE_ANCHOR in build_component.PREPARE_HOOK
    assert build_component.CRYPTO_SOURCE == "src/nw_crypto.c"
    assert kernel_target.TRIPLE == "arm64-apple-ios17.0"

    # prepare.sh hook must refuse a missing or duplicated anchor.
    with tempfile.TemporaryDirectory() as temp:
        module = Path(temp)
        (module / "tools").mkdir()
        prep = module / "tools/prepare.sh"
        prep.write_text("echo before\n" + build_component.PREPARE_ANCHOR + "echo after\n")
        build_component.install_prepare_hook(module)
        text = prep.read_text()
        assert build_component.PREPARE_HOOK in text
        build_component.install_prepare_hook(module)
        assert prep.read_text() == text
        prep.write_text("nothing here\n")
        try:
            build_component.install_prepare_hook(module)
            raise AssertionError("missing prepare.sh anchor was accepted")
        except SystemExit:
            pass

    # The WPA2 crypto source is added to the pinned module's source list once.
    with tempfile.TemporaryDirectory() as temp:
        module = Path(temp)
        (module / "tools").mkdir()
        sources = module / "tools/sources.txt"
        sources.write_text("src/nw_control_wire.c\nsrc/nw_wifi.c\n")
        build_component.install_supplicant_crypto(module)
        text = sources.read_text()
        assert "src/nw_control_wire.c\nsrc/nw_crypto.c\nsrc/nw_wifi.c\n" == text
        build_component.install_supplicant_crypto(module)
        assert sources.read_text() == text
        sources.write_text("src/nw_wifi.c\n")
        try:
            build_component.install_supplicant_crypto(module)
            raise AssertionError("missing source-list anchor was accepted")
        except SystemExit:
            pass

    # A checkout whose HEAD is not the reviewed commit is refused: reverting
    # the pin (or checking out anything else) fails this stage.
    with tempfile.TemporaryDirectory() as temp:
        p = Path(temp) / "checkout"
        subprocess.run(["git", "init", "-q", str(p)], check=True)
        subprocess.run(["git", "-C", str(p), "-c", "user.name=t", "-c", "user.email=t@t",
                        "commit", "-q", "--allow-empty", "-m", "init"], check=True)
        try:
            build_component.ensure_checkout(p, build_component.ATH12KWIFI_REPO,
                                            "0" * 40)
            raise AssertionError("wrong commit was accepted")
        except SystemExit:
            pass
        assert build_component.head(p) != "0" * 40

    builder = ROOT / ".tmp/local-inputs/UniXNU-sheng/scripts/build-ath12k-wifi.py"
    if builder.is_file():
        text = builder.read_text()
        for anchor in ("from kernel_target import TRIPLE", "-mkernel", "-nostdinc",
                       "-DCONFIG_ATH12K_DEBUG", "-DCONFIG_MAC80211=1", "-DCONFIG_CFG80211=1",
                       "tools/fetch-sources.sh", "tools/prepare.sh"):
            assert anchor in text, f"build-ath12k-wifi.py lacks {anchor}"
        print("PASS pinned commits, mirror, TRIPLE and build-script anchors")
    else:
        print("PASS pinned commits, mirror and TRIPLE (build script not present for anchor check)")
    print("PASS WCN7860 prepare hook anchors and rejection")


if __name__ == "__main__":
    main()
