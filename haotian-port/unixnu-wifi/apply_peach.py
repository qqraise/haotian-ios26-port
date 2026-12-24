#!/usr/bin/env python3
"""Apply WCN7860/PEACH (PCI 17cb:110e) support to Ath12kWifi's generated ath12k sources.

Run after Ath12kWifi/tools/prepare.sh on out/ath12k-src:
- ports the reviewed Linux 7.0.14 WCN7860 patch (sensor-wifi/ath12k/0004-wcn7860-peach.patch)
- adds the matching WiFi-7 PCI id and probe case that the old HakiOS port kept in lx_pci.c
  but UniXNU's standard pci_register_driver path needs in wifi7/pci.c.

No modified upstream source is committed: only patches are applied to generated files.
"""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PATCH_0004 = HERE.parent / "sensor-wifi/ath12k/0004-wcn7860-peach.patch"
PATCH_TARGETS = ("core.h", "qmi.c", "qmi.h", "wifi7/hal.c", "wifi7/hw.c")
PCI_TARGET = "wifi7/pci.c"

PCI_ID_ANCHOR = "\t{ PCI_VDEVICE(QCOM, QCC2072_DEVICE_ID) },\n\t{}\n};"
PCI_ID_NEW = ("\t{ PCI_VDEVICE(QCOM, QCC2072_DEVICE_ID) },\n"
              "\t{ PCI_VDEVICE(QCOM, ATH12K_PCI_DEVICE_ID_WCN7860) },\n"
              "\t{}\n};")
PCI_CASE_ANCHOR = """\tcase QCC2072_DEVICE_ID:
\t\tab->id.bdf_search = ATH12K_BDF_SEARCH_BUS_AND_BOARD;
\t\tab_pci->msi_config = &ath12k_wifi7_msi_config[0];
\t\tab->static_window_map = false;
\t\tab_pci->pci_ops = &ath12k_wifi7_pci_ops_wcn7850;
\t\tab_pci->window_reg_addr = WINDOW_REG_ADDRESS_QCC2072;
\t\tab->target_mem_mode = ATH12K_QMI_MEMORY_MODE_DEFAULT;
\t\t/* there is only one version till now */
\t\tab->hw_rev = ATH12K_HW_QCC2072_HW10;
\t\tbreak;
"""
PCI_CASE_NEW = PCI_CASE_ANCHOR + """\tcase ATH12K_PCI_DEVICE_ID_WCN7860:
\t\tab->id.bdf_search = ATH12K_BDF_SEARCH_BUS_AND_BOARD;
\t\tab_pci->msi_config = &ath12k_wifi7_msi_config[0];
\t\tab->static_window_map = false;
\t\tab_pci->pci_ops = &ath12k_wifi7_pci_ops_wcn7850;
\t\tab_pci->window_reg_addr = WINDOW_REG_ADDRESS_QCC2072;
\t\tab->target_mem_mode = ATH12K_QMI_MEMORY_MODE_DEFAULT;
\t\tab->hw_rev = ATH12K_HW_WCN7860_HW20;
\t\tbreak;
"""
MARKERS = {
    "core.h": ("ATH12K_HW_WCN7860_HW20", "ATH12K_PCI_DEVICE_ID_WCN7860"),
    "qmi.c": ("phy_ucode20.elf", "tmel_peach_20.elf", "qdss_trace_config_v2.cfg",
              "nw_on_demand_mem_valid = nw_on_demand_ddr",
              "nw_host_cap_ei", "host cap ddr_range 0x98000000+0x18010000"),
    "wifi7/hal.c": ("ATH12K_HW_WCN7860_HW20",),
    "wifi7/hw.c": ("wcn7860 hw2.0", "WCN7860/hw2.0"),
    "wifi7/pci.c": ("ATH12K_PCI_DEVICE_ID_WCN7860", "ATH12K_HW_WCN7860_HW20"),
}


def replace_once(text, old, new):
    count = text.count(old)
    if count != 1:
        raise ValueError(f"anchor is not unique (count={count}): {old[:70]!r}")
    return text.replace(old, new, 1)


def materialize(path):
    """patch edits regular files; unlink the prepare.sh symlink first."""
    if path.is_symlink():
        data = path.read_bytes()
        path.unlink()
        path.write_bytes(data)


def patch_pci(text):
    text = replace_once(text, PCI_ID_ANCHOR, PCI_ID_NEW)
    text = replace_once(text, PCI_CASE_ANCHOR, PCI_CASE_NEW)
    return text


QMI_ONDEMAND_ANCHOR = ("\treq.nw_on_demand_mem_valid = 1;\n"
                       "\treq.nw_on_demand_mem = 1;\n")
QMI_ONDEMAND_NEW = ("\t/* Offer on-demand host memory only when the firmware's PHY capability\n"
                    "\t * reply takes it (TLV 0x17); this WCN7860 firmware reports 0. */\n"
                    "\treq.nw_on_demand_mem_valid = nw_on_demand_ddr ? 1 : 0;\n"
                    "\treq.nw_on_demand_mem = nw_on_demand_ddr ? 1 : 0;\n")
QMI_PHYLOG_ANCHOR = ('\tath12k_dbg(ab, ATH12K_DBG_QMI, "phy capability: host memory on demand %u\\n", '
                     'nw_on_demand_ddr);\n')
QMI_PHYLOG_NEW = ('\tath12k_dbg(ab, ATH12K_DBG_QMI,\n'
                  '\t\t   "phy capability: host memory on demand valid %u value %u\\n",\n'
                  '\t\t   resp.nw_on_demand_ddr_valid, resp.nw_on_demand_ddr);\n')
QMI_MEMLOG_ANCHOR = ('\t\t\tath12k_dbg(ab, ATH12K_DBG_QMI,\n'
                     '\t\t\t\t   "qmi req mem_seg[%d] %pad %u %u\\n", i,\n'
                     '\t\t\t\t   &ab->qmi.target_mem[i].paddr,\n'
                     '\t\t\t\t   ab->qmi.target_mem[i].size,\n'
                     '\t\t\t\t   ab->qmi.target_mem[i].type);\n')
QMI_MEMLOG_NEW = ('\t\t\tath12k_dbg(ab, ATH12K_DBG_QMI,\n'
                  '\t\t\t\t   "qmi req mem_seg[%d] %llx %u %u\\n", i,\n'
                  '\t\t\t\t   (unsigned long long)ab->qmi.target_mem[i].paddr,\n'
                  '\t\t\t\t   ab->qmi.target_mem[i].size,\n'
                  '\t\t\t\t   ab->qmi.target_mem[i].type);\n')
QMI_LOADLOG_ANCHOR = ('\tath12k_dbg(ab, ATH12K_DBG_QMI, "qmi loaded %s size %zu addr %pad\\n",\n'
                      '\t\t   filename, fw->size, &mem->paddr);\n')
QMI_LOADLOG_NEW = ('\tath12k_dbg(ab, ATH12K_DBG_QMI, "qmi loaded %s size %zu addr %llx\\n",\n'
                   '\t\t   filename, fw->size, (unsigned long long)mem->paddr);\n')
QMI_HOSTCAP_ANCHOR = "int ath12k_qmi_host_cap_send(struct ath12k_base *ab)\n{"
QMI_HOSTCAP_NEW = """/* Android cnss2's SMMU window on haotian: our apps-SMMU window
 * (0x98000000 + 128 MiB) is inside it. ath12k's host capability EI leaves the
 * ddr_range members undescribed, so use a copy that has their EI attached. */
static const struct qmi_elem_info nw_ddr_range_ei[] = {
\t{ .data_type = QMI_UNSIGNED_8_BYTE, .elem_len = 1, .elem_size = sizeof(u64), .array_type = NO_ARRAY,
\t  .offset = offsetof(struct qmi_wlanfw_host_ddr_range, start) },
\t{ .data_type = QMI_UNSIGNED_8_BYTE, .elem_len = 1, .elem_size = sizeof(u64), .array_type = NO_ARRAY,
\t  .offset = offsetof(struct qmi_wlanfw_host_ddr_range, size) },
\t{ .data_type = QMI_EOTI, .array_type = NO_ARRAY, .tlv_type = QMI_COMMON_TLV_TYPE },
};

static const struct qmi_elem_info *
nw_host_cap_ei(void)
{
\tstatic struct qmi_elem_info ei[sizeof(qmi_wlanfw_host_cap_req_msg_v01_ei) /
\t\tsizeof(qmi_wlanfw_host_cap_req_msg_v01_ei[0])];
\tstatic bool ready;

\tif (!ready) {
\t\tmemcpy(ei, qmi_wlanfw_host_cap_req_msg_v01_ei, sizeof(ei));
\t\tfor (size_t i = 0; i < sizeof(ei) / sizeof(ei[0]); i++) {
\t\t\tif (ei[i].data_type == QMI_STRUCT &&
\t\t\t    ei[i].offset == offsetof(struct qmi_wlanfw_host_cap_req_msg_v01,
\t\t\t\t\t\t     ddr_range)) {
\t\t\t\tei[i].ei_array = nw_ddr_range_ei;
\t\t\t}
\t\t}
\t\tready = true;
\t}
\treturn ei;
}

int ath12k_qmi_host_cap_send(struct ath12k_base *ab)
{"""
QMI_DDRRANGE_ANCHOR = ("\treq.nw_on_demand_mem_valid = nw_on_demand_ddr ? 1 : 0;\n"
                       "\treq.nw_on_demand_mem = nw_on_demand_ddr ? 1 : 0;\n")
QMI_DDRRANGE_NEW = QMI_DDRRANGE_ANCHOR + """
\t/* The firmware's memory-map setup expects host DDR inside this window
\t * (and maps ETMREMOTE inside it). */
\treq.ddr_range_valid = 1;
\treq.ddr_range[0].start = 0x98000000ULL;
\treq.ddr_range[0].size = 0x18010000ULL;
\tath12k_dbg(ab, ATH12K_DBG_QMI, "host cap ddr_range 0x98000000+0x18010000\\n");
"""
QMI_HOSTCAP_CALL_ANCHOR = (
    "\tret = qmi_send_request(&ab->qmi.handle, NULL, &txn,\n"
    "\t\t\t       QMI_WLANFW_HOST_CAP_REQ_V01,\n"
    "\t\t\t       QMI_WLANFW_HOST_CAP_REQ_MSG_V01_MAX_LEN,\n"
    "\t\t\t       qmi_wlanfw_host_cap_req_msg_v01_ei, &req);\n")
QMI_HOSTCAP_CALL_NEW = (
    "\tret = qmi_send_request(&ab->qmi.handle, NULL, &txn,\n"
    "\t\t\t       QMI_WLANFW_HOST_CAP_REQ_V01,\n"
    "\t\t\t       QMI_WLANFW_HOST_CAP_REQ_MSG_V01_MAX_LEN,\n"
    "\t\t\t       nw_host_cap_ei(), &req);\n")


def patch_qmi_policy(text):
    text = replace_once(text, QMI_ONDEMAND_ANCHOR, QMI_ONDEMAND_NEW)
    text = replace_once(text, QMI_PHYLOG_ANCHOR, QMI_PHYLOG_NEW)
    text = replace_once(text, QMI_MEMLOG_ANCHOR, QMI_MEMLOG_NEW)
    text = replace_once(text, QMI_LOADLOG_ANCHOR, QMI_LOADLOG_NEW)
    text = replace_once(text, QMI_HOSTCAP_ANCHOR, QMI_HOSTCAP_NEW)
    text = replace_once(text, QMI_DDRRANGE_ANCHOR, QMI_DDRRANGE_NEW)
    text = replace_once(text, QMI_HOSTCAP_CALL_ANCHOR, QMI_HOSTCAP_CALL_NEW)
    return text


def apply_tree(tree, patch=PATCH_0004):
    tree = Path(tree).resolve()
    if not (tree / "core.h").is_file() or not (tree / PCI_TARGET).is_file():
        raise ValueError(f"{tree}: not an Ath12kWifi prepared out/ath12k-src tree")
    if not patch.is_file():
        raise ValueError(f"missing WCN7860 patch: {patch}")
    if "ATH12K_HW_WCN7860_HW20" in (tree / "core.h").read_text():
        raise ValueError(f"{tree}: WCN7860 patch already applied")

    inputs = {}
    for name in (*PATCH_TARGETS, PCI_TARGET):
        target = tree / name
        inputs[name] = hashlib.sha256(target.read_bytes()).hexdigest()
        materialize(target)

    subprocess.run(["patch", "--batch", "--forward", "--fuzz=0", "-p1", "-i", str(patch)],
                   cwd=tree, check=True, stdout=subprocess.DEVNULL)
    pci = tree / PCI_TARGET
    pci.write_text(patch_pci(pci.read_text()))
    qmi = tree / "qmi.c"
    qmi.write_text(patch_qmi_policy(qmi.read_text()))

    for name, markers in MARKERS.items():
        text = (tree / name).read_text()
        for marker in markers:
            if marker not in text:
                raise ValueError(f"{name}: missing marker {marker!r} after WCN7860 patch")
    record = {
        "wcn7860_patch": str(patch),
        "wcn7860_patch_sha256": hashlib.sha256(patch.read_bytes()).hexdigest(),
        "apply_peach_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "files": {name: {"input_sha256": inputs[name],
                         "output_sha256": hashlib.sha256((tree / name).read_bytes()).hexdigest()}
                  for name in (*PATCH_TARGETS, PCI_TARGET)},
    }
    (tree.parent / "ath12k-peach.json").write_text(json.dumps(record, indent=2) + "\n")
    return record


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("tree", type=Path, help="Ath12kWifi/out/ath12k-src after prepare.sh")
    a = ap.parse_args()
    record = apply_tree(a.tree)
    print(json.dumps({"wcn7860_patch_sha256": record["wcn7860_patch_sha256"],
                      "files": list(record["files"])}, indent=2))


if __name__ == "__main__":
    main()
