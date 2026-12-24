#!/usr/bin/env python3
"""Host test for stage-3a kernel linking (no phone, no kernel rebuild)."""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import apply_link  # noqa: E402

ROOT = HERE.parents[1]


def main():
    assert apply_link.BUILD_ANCHOR.endswith("ath12k.o")
    assert apply_link.BUILD_NEW.endswith("unixnu-ath12k.o")
    assert "mk-ath12k.sh" in apply_link.MK_ANCHOR
    assert "unixnu_wifi_board_start()" in apply_link.BOOT_NEW
    assert "unixnu_wifi_sta_attach()" in apply_link.BOOT_NEW
    assert "mhi_pcie_radio_prepare(&radio_card)" in apply_link.BOOT_NEW
    assert "return EIO;" in apply_link.BOOT_NEW
    assert "annibale_lx_start()" in apply_link.STEP10_ANCHOR
    assert "mhi_pcie_radio_boot()" in apply_link.STEP10_NEW
    assert apply_link.STA.is_file()
    assert "bsd/dev/unixnu/unixnu_wifi_sta.c" in apply_link.STA_ENTRY
    for anchor in (apply_link.BUILD_ANCHOR, apply_link.MK_ANCHOR, apply_link.BOOT_ANCHOR):
        try:
            apply_link.replace_once("nothing here\n", anchor, "x")
            raise AssertionError("missing anchor was accepted")
        except ValueError:
            pass
        try:
            apply_link.replace_once(anchor * 2, anchor, "x")
            raise AssertionError("duplicate anchor was accepted")
        except ValueError:
            pass
    board = (HERE / "board/unixnu_wifi_board.c").read_text()
    for sym in ("nw_wifi_set_platform(&u_platform)", "nw_wifi_start(&u_platform, &u_board)", "nw_wifi_poll()"):
        assert sym in board, f"board lacks {sym}"
    for sym in ("wlan_mac.bin", "unixnu_wifi_board_mac"):
        assert sym in board, f"board lacks MAC handoff {sym}"
    sta = apply_link.STA.read_text()
    assert "u_pump_thread" in sta, "station bridge lacks the lx_pump pump thread"
    assert "kernel_thread_start(u_pump_thread" in sta, "pump thread is never started"
    assert sta.count("nw_wifi_step();") == 1, \
        "only the pump thread may call nw_wifi_step() (sta ops must not enter lx_pump)"
    for sym in ("unixnu_wifi_control_send", "unixnu_wifi_control_start",
                "u_supp_handle_scan_req", "u_supp_handle_join",
                "u_supp_handle_eapol", "Pairwise key expansion",
                "u_supp_install_keys", "annibale_net_link_state(result == 0)",
                "kfree_data(base,"):
        assert sym in sta, f"station supplicant lacks {sym}"
    assert "kfree_data(context," not in sta, \
        "tx release must free the allocation base, not the frame offset"
    assert "nwk_nw_control_put(&b, U_C_ATTR_KEY_SEQUENCE" not in sta, \
        "key install must omit an empty KEY_SEQUENCE attr (CCMP validation requires NULL or 6 bytes)"
    print("PASS stage-3a link anchors, board calls and reverted-anchor rejection")


if __name__ == "__main__":
    main()
