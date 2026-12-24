#!/usr/bin/env python3
"""Host test for the WCN7860/PEACH component patch (no phone, no kernel tree)."""
from pathlib import Path
import shutil
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import apply_peach  # noqa: E402

ROOT = HERE.parents[1]


def main():
    assert apply_peach.PATCH_0004.is_file()
    patch_text = apply_peach.PATCH_0004.read_text()
    for marker in ("ATH12K_HW_WCN7860_HW20", "ATH12K_PCI_DEVICE_ID_WCN7860",
                   "tmel_peach_20.elf", "phy_ucode20.elf", "qdss_trace_config_v2.cfg",
                   "wcn7860 hw2.0"):
        assert marker in patch_text, f"0004 patch lacks {marker}"

    # The WiFi-7 PCI additions must apply from exact anchors and reject a
    # missing or duplicated anchor (reverting the upstream context fails).
    sample = ("\t{ PCI_VDEVICE(QCOM, QCC2072_DEVICE_ID) },\n\t{}\n};\n"
              + apply_peach.PCI_CASE_ANCHOR)
    patched = apply_peach.patch_pci(sample)
    assert "ATH12K_PCI_DEVICE_ID_WCN7860" in patched
    assert "case ATH12K_PCI_DEVICE_ID_WCN7860:" in patched
    assert "ATH12K_HW_WCN7860_HW20" in patched
    for bad in (sample.replace("QCC2072_DEVICE_ID", "OTHER_ID"), sample * 2):
        try:
            apply_peach.patch_pci(bad)
            raise AssertionError("bad PCI anchor was accepted")
        except ValueError:
            pass
    qmi_sample = (apply_peach.QMI_ONDEMAND_ANCHOR + apply_peach.QMI_PHYLOG_ANCHOR +
                  apply_peach.QMI_MEMLOG_ANCHOR + apply_peach.QMI_LOADLOG_ANCHOR +
                  apply_peach.QMI_HOSTCAP_ANCHOR + "\n" +
                  apply_peach.QMI_HOSTCAP_CALL_ANCHOR)
    qmi_patched = apply_peach.patch_qmi_policy(qmi_sample)
    assert "nw_on_demand_ddr ? 1 : 0" in qmi_patched
    assert "host memory on demand valid %u value %u" in qmi_patched
    assert "%llx %u %u" in qmi_patched
    assert "qmi loaded %s size %zu addr %llx" in qmi_patched
    assert "nw_host_cap_ei" in qmi_patched
    assert "ddr_range[0].start = 0x98000000ULL" in qmi_patched
    assert "ddr_range[0].size = 0x18010000ULL" in qmi_patched
    for anchor in (apply_peach.QMI_ONDEMAND_ANCHOR, apply_peach.QMI_PHYLOG_ANCHOR,
                   apply_peach.QMI_MEMLOG_ANCHOR, apply_peach.QMI_LOADLOG_ANCHOR,
                   apply_peach.QMI_HOSTCAP_ANCHOR,
                   apply_peach.QMI_HOSTCAP_CALL_ANCHOR):
        for bad in (qmi_sample.replace(anchor, "", 1), qmi_sample + anchor):
            try:
                apply_peach.patch_qmi_policy(bad)
                raise AssertionError("bad QMI anchor was accepted")
            except ValueError:
                pass

    # If the prepared checkout exists, apply on a scratch copy and check markers.
    src = ROOT / ".tmp/local-inputs/Ath12kWifi/out/ath12k-src"
    if (src / "core.h").is_file() and "ATH12K_HW_WCN7860_HW20" not in (src / "core.h").read_text():
        with tempfile.TemporaryDirectory() as temp:
            tree = Path(temp) / "ath12k-src"
            (tree / "wifi7").mkdir(parents=True)
            for name in (*apply_peach.PATCH_TARGETS, apply_peach.PCI_TARGET):
                shutil.copyfile(src / name, tree / name)
            record = apply_peach.apply_tree(tree)
            assert set(record["files"]) == set((*apply_peach.PATCH_TARGETS, apply_peach.PCI_TARGET))
            pci = (tree / apply_peach.PCI_TARGET).read_text()
            assert "ATH12K_PCI_DEVICE_ID_WCN7860" in pci and "ATH12K_HW_WCN7860_HW20" in pci
            qmi = (tree / "qmi.c").read_text()
            assert "nw_on_demand_mem_valid = nw_on_demand_ddr" in qmi
            assert "host memory on demand valid %u value %u" in qmi
            assert "nw_host_cap_ei" in qmi
            assert "ddr_range[0].size = 0x18010000ULL" in qmi
            try:
                apply_peach.apply_tree(tree)
                raise AssertionError("already-patched tree was accepted")
            except ValueError:
                pass
        print("PASS WCN7860/PEACH patch anchors and scratch apply")
    else:
        print("PASS WCN7860/PEACH patch anchors (prepared checkout not present)")


if __name__ == "__main__":
    main()
