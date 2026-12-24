#!/usr/bin/env python3
"""Host test for the stage-2 haotian board inputs (no phone, no kernel rebuild)."""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import apply_board  # noqa: E402

ROOT = HERE.parents[1]


def main():
    board = apply_board.BOARD.read_text()
    for anchor in ("struct lx_platform", "struct nw_board", "unixnu_wifi_board_start",
                   "mhi_pcie_radio_registers", "mhi_pcie_radio_file",
                   "mhi_pcie_radio_memory", "mhi_pcie_ep_conf_read",
                   "mhi_pcie_ep_conf_write", "nw_wifi_control_transport_set",
                   "nw_wifi_poll()", "u_dma_free", "0x110e",
                   'PE_parse_boot_argn("wifi_debug"', "nwk_ath12k_debug_mask",
                   "unixnu_wifi_control_send", "u_rddm_poll", "MHI_CB_EE_RDDM", "rddm scan",
                   "mhi_pcie_radio_iova", "mhi_pcie_radio_to_pa",
                   "mhi_pcie_radio_memory(U_HOST_POOL_SIZE", "u_host_mem_va",
                   "U_HOST_POOL_SIZE 0xb05000ULL",
                   'PE_parse_boot_arg_str("wifi_mac"', "wlan_mac.bin",
                   "u_prepare_board_mac", "unixnu_wifi_board_mac"):
        assert anchor in board, f"board source lacks {anchor}"
    # The board must not hand physical windows/cards to the old power-up or
    # firmware paths: mhi_pcie_power_up()/mhi_pcie_firmware() expect mapped
    # addresses and the UniXNU module boots the firmware itself over MHI.
    for forbidden in ("mhi_pcie_power_up(", "mhi_pcie_firmware(", "mhi_pcie_windows",
                      "struct mhi_pcie_card", ".parf = 0x", ".dm_core = 0x", ".conf = 0x"):
        assert forbidden not in board, f"board source still contains {forbidden}"
    assert board.index("nw_wifi_control_transport_set") < \
        board.index("nw_wifi_start(&u_platform, &u_board)"), \
        "control transport must be installed before nw_wifi_start"
    assert "nw_wifi_step()" not in board, \
        "u_poll must not call nw_wifi_step (lx_pump recursion)"
    assert "u_free(p)" not in board, \
        "u_dma_free must not free lowdma mapped VA through u_free/kfree_data"
    assert apply_board.FILES_ANCHOR.strip() == "bsd/dev/mhi/mhi_boot.c\t\tstandard"
    assert "ep_conf(unsigned where)" in apply_board.CONF_ANCHOR
    assert "mhi_pcie_ep_conf_write" in apply_board.CONF_EXTRA
    assert 'last == NULL ? name : last + 1' in apply_board.AMSS_ANCHOR
    assert "amss20.bin" in apply_board.AMSS_NEW
    assert 'strcmp(last, "board.bin") == 0' in apply_board.AMSS_NEW
    for marker in ("sid_table(card->parf)", "mhi_pcie_radio_prepare"):
        assert marker in apply_board.MHI_FW_EXTRA, f"mhi_pcie_fw wrapper lacks {marker}"
    for marker in ("rmt_smmu_window", "RMT_IOVA_BASE", "0x97fff000", "0x98000000",
                   "mhi_pcie_radio_iova", "mhi_pcie_radio_to_pa"):
        assert marker in apply_board.MHI_FW_EXTRA, f"stage-1 SMMU wrapper lacks {marker}"
    assert "smmu_pass(uint16_t stream)" in apply_board.MHI_FW_ANCHOR or \
        "SMR_VALID | stream" in apply_board.MHI_FW_ANCHOR

    # Reverting an anchor must fail: replace_once refuses a missing or duplicated anchor.
    try:
        apply_board.replace_once("nothing here\n", apply_board.FILES_ANCHOR, "x")
        raise AssertionError("missing anchor was accepted")
    except ValueError:
        pass
    try:
        apply_board.replace_once(apply_board.FILES_ANCHOR * 2, apply_board.FILES_ANCHOR, "x")
        raise AssertionError("duplicate anchor was accepted")
    except ValueError:
        pass

    tree = ROOT / ".tmp/local-inputs/hackios-xnu-kernel-local"
    if (tree / "xnu-src/xnu-12377.121.6/bsd/conf/files").is_file():
        target = apply_board.apply_tree(tree)
        assert target.is_file()
        assert apply_board.apply_tree(tree) == target
        fw = tree / "xnu-src/xnu-12377.121.6/bsd/dev/mhi/mhi_pcie_fw.c"
        assert "mhi_pcie_radio_prepare" in fw.read_text()
        assert "smmu_pass(0x1401)" in fw.read_text()
        print("PASS stage-2 board anchors and idempotent apply on real tree")
    else:
        print("PASS stage-2 board anchors (expanded kernel tree not present)")


if __name__ == "__main__":
    main()
