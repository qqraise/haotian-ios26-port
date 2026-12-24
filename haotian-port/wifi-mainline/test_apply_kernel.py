"""Host tests for the Mainline/iola1999 MHI alignment overlay (no kernel or phone needed)."""
import importlib.util
from pathlib import Path
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("wifi_mainline_apply", HERE / "apply_kernel.py")
apply_kernel = importlib.util.module_from_spec(spec)
spec.loader.exec_module(apply_kernel)

LX_PCI = """\
#include <lx_os.h>
#include "lx.h"
#define PEACH_DEVICE\t\t0x110e
static struct {
\tu8 __iomem *mem;\t\t\t/* BAR0 */
\tu32 window;
\tspinlock_t window_lock;
} bus;
/* pci.c: ath12k_pci_power_up(): the card's reset and the firmware's download are the kernel's (steps 7 and 8) */
static int
bus_power_up(struct ath12k_base *ab)
{
\tint error = lx_os_rproc_boot();

\tspin_lock_bh(&bus.window_lock);
\tbus.window = ~0u;\t\t\t/* (the kernel's steps moved it) */
\tspin_unlock_bh(&bus.window_lock);
\treturn (-error);
}

static void
bus_power_down(struct ath12k_base *ab, bool is_suspend)
{
\tlx_tell("lx: the driver powers the card down: it is left running (the kernel does not stop it yet)\\n");
}
static int probe(void)
{
\tbus.mem = lx_os_map_registers(physical, size);
\tab->id.device = device_id;
}
"""

LX_MORE = """\
#ifndef _LX_MORE_H_
#define _LX_MORE_H_
#define WIPHY_FLAG_NOTIFY_REGDOM_BY_DRIVER\t\tBIT(24)

#endif
"""

ANNIBALE_LX_C = """\
#include <sys/annibale_lx.h>
#include <sys/annibale_net.h>
int
lx_os_firmware(const char *name, const void **data, unsigned long *size)
{
\tuint64_t length = 0;
\tconst uint8_t *file = mhi_pcie_radio() ? mhi_pcie_radio_file(name, &length) : NULL;

\tif (file == NULL) {
\t\treturn ENOENT;
\t}
\t*data = file;
\t*size = (unsigned long)length;
\treturn 0;
}
"""

ANNIBALE_LX_H = """\
#ifndef _SYS_ANNIBALE_LX_H_
#define _SYS_ANNIBALE_LX_H_
int\t lx_os_firmware(const char *name, const void **data, unsigned long *size);
int\t lx_os_rproc_boot(void);
#endif
"""

MHI_PCIE_C = """\
static const uint8_t *
mhi_pcie_radio_file(const char *name, uint64_t *size)
{
\tconst char *last = strrchr(name, '/'), *file = NULL, *alt = NULL;

\tlast = last == NULL ? name : last + 1;
\tif (strcmp(last, "board.bin") == 0) {
\t\tfile = "bdwlan.elf";
\t} else if (strcmp(last, "regdb.bin") == 0) {
\t\tfile = "regdb.bin";
\t}
\treturn image;
}
"""

MK_ATH12K = """\
set -e
VERSION=7.0.14
ROOT=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
B=$ROOT/xnu-deps/build/ath12k
W=$ROOT/wifi/lx
[ "$1" = fetch ] && { echo fetched; exit 0; }

# --- FreeBSD's LinuxKPI and the kernel headers under it, with our patches on top
FREEBSD=15.1
CFLAGS="-mkernel -mgeneral-regs-only -fno-builtin
\t-I$W/include -Igen -I$S -I$S/contrib/ck/include
\t-D__FreeBSD__=15"
if [ -f out/ath12k.o ] && [ -d "$W" ] && [ -d src/ath12k ]; then
\tif [ -z "$(find "$ROOT/tools/mk-ath12k.sh" "$W" src/ath12k "$K" -newer out/ath12k.o 2>/dev/null | head -1)" ]; then
\t\techo up to date
\t\texit 0
\tfi
fi
OBJECTS=
for f in $DRIVER; do
\to=obj/ath12k_$(echo $f | tr / _).o
\tOBJECTS="$OBJECTS $o"
\trun_compile src/ath12k/$f.c $o $DFLAGS
done
for f in "$W"/src/*.c "$W"/ath12k/*.c; do
\to=obj/$(basename "$(dirname "$f")")_$(basename "$f" .c).o
\tOBJECTS="$OBJECTS $o"
\trun_compile "$f" $o $DFLAGS -I$W/src
done
"""


def make_tree(root):
    files = {
        "tools/mk-ath12k.sh": MK_ATH12K,
        "wifi/lx/ath12k/lx_pci.c": LX_PCI,
        "wifi/lx/include/lx_more.h": LX_MORE,
        "xnu/files/bsd/dev/annibale/annibale_lx.c": ANNIBALE_LX_C,
        "xnu/files/bsd/sys/annibale_lx.h": ANNIBALE_LX_H,
        "xnu/files/bsd/dev/mhi/mhi_pcie.c": MHI_PCIE_C,
        "xnu-src/xnu-12377.121.6/bsd/conf/files": "bsd/dev/annibale/annibale_lx.c standard\n",
        "xnu-src/xnu-12377.121.6/bsd/dev/annibale/annibale_lx.c": ANNIBALE_LX_C,
        "xnu-src/xnu-12377.121.6/bsd/sys/annibale_lx.h": ANNIBALE_LX_H,
        "xnu-src/xnu-12377.121.6/bsd/dev/mhi/mhi_pcie.c": MHI_PCIE_C,
    }
    for relative, text in files.items():
        p = root / relative
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8", newline="\n")


class ApplyTest(unittest.TestCase):
    def apply(self, root):
        apply_kernel.apply_tree(root)

    def test_idempotent_and_all_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            make_tree(root)
            self.apply(root)
            snapshot = {p: p.read_bytes() for p in root.rglob("*") if p.is_file()}
            self.apply(root)
            after = {p: p.read_bytes() for p in root.rglob("*") if p.is_file()}
            self.assertEqual(snapshot, after)

            lx_pci = (root / "wifi/lx/ath12k/lx_pci.c").read_text()
            self.assertIn("lx_mhi_power_up(bus.mem, bus.bar_len, ab->id.device)", lx_pci)
            self.assertIn("lx_mhi_power_down();", lx_pci)
            self.assertIn("bus.bar_len = size;", lx_pci)
            self.assertIn("lx_os_rproc_boot();", lx_pci)   # K90 branch kept
            self.assertIn("ab->id.device == PEACH_DEVICE", lx_pci)

            mk = (root / "tools/mk-ath12k.sh").read_text()
            self.assertIn("M=$B/mhi-host", mk)
            self.assertIn("drivers/bus/mhi", mk)
            self.assertIn("linux-$VERSION/include/linux/mhi.h", mk)
            self.assertIn("-I$M/include -Igen", mk)
            self.assertIn("for f in init main pm boot; do", mk)
            self.assertIn("$M/drivers/bus/mhi/host/$f.c", mk)
            self.assertIn('"$M" -newer out/ath12k.o', mk)
            self.assertIn("LX_MHI_TRACE_H", mk)

            for tree in ("xnu/files", "xnu-src/xnu-12377.121.6"):
                c = (root / tree / "bsd/dev/annibale/annibale_lx.c").read_text()
                self.assertIn("#include <sys/annibale_qrtr.h>", c)
                self.assertIn("lx_os_qrtr_attach", c)
                self.assertIn("lx_os_qrtr_input", c)
                self.assertIn("annibale_qrtr_attach(lx_qrtr_send_adapter)", c)
                h = (root / tree / "bsd/sys/annibale_lx.h").read_text()
                self.assertIn("int\t lx_os_qrtr_attach(", h)
                self.assertIn("void\t lx_os_qrtr_input(", h)
                m = (root / tree / "bsd/dev/mhi/mhi_pcie.c").read_text()
                self.assertIn('strcmp(last, "amss.bin") == 0', m)
                self.assertIn('file = "amss20.bin"', m)
                self.assertIn('alt = "amss.bin"', m)

            self.assertIn('"lx_mhi_compat.h"', (root / "wifi/lx/include/lx_more.h").read_text())
            lx_mhi = (root / "wifi/lx/src/lx_mhi.c").read_text()
            self.assertIn("ath12k_wifi7_mhi_config_wcn7850", lx_mhi)
            self.assertIn("mhi_prepare_for_power_up", lx_mhi)
            self.assertIn("mhi_sync_power_up", lx_mhi)
            self.assertIn("mhi_prepare_for_transfer", lx_mhi)
            self.assertIn("mhi_queue_buf", lx_mhi)
            self.assertIn("lx_os_qrtr_attach", lx_mhi)
            self.assertIn("lx_os_qrtr_input", lx_mhi)
            self.assertNotIn("mhi_pcie_ipcr", lx_mhi)
            self.assertTrue((root / "wifi/lx/include/lx_mhi_compat.h").is_file())
            self.assertTrue((root / "wifi/lx/src/lx_mhi.h").is_file())
            patch = (root / "wifi/lx/patches/include-linux-mhi-host.patch").read_text()
            self.assertIn("lx_device_add", patch)
            self.assertIn("kobject_uevent_env", patch)
            self.assertIn("sysfs_create_file", patch)
            self.assertIn("lkpi_kvmalloc", patch)
            self.assertEqual(patch, (HERE / "patches/include-linux-mhi-host.patch").read_text())

    def test_missing_or_reverted_inputs_are_refused(self):
        cases = [
            ("tools/mk-ath12k.sh", "VERSION=7.0.15\n"),
            ("wifi/lx/ath12k/lx_pci.c", "no PEACH_DEVICE"),
            ("wifi/lx/ath12k/lx_pci.c", "int error = lx_os_rproc_boot();\n\n\tspin_lock_bh(&bus.window_lock);"),
            ("tools/mk-ath12k.sh", "no fetched marker"),
            ("xnu/files/bsd/dev/annibale/annibale_lx.c", "no firmware anchor"),
            ("xnu/files/bsd/sys/annibale_lx.h", "no firmware declaration"),
            ("xnu/files/bsd/dev/mhi/mhi_pcie.c", "no board.bin branch"),
        ]
        for relative, replacement in cases:
            with self.subTest(relative=relative, replacement=replacement[:25]):
                with tempfile.TemporaryDirectory() as tmp:
                    root = Path(tmp)
                    make_tree(root)
                    p = root / relative
                    text = p.read_text()
                    if replacement == "no fetched marker":
                        text = text.replace('[ "$1" = fetch ] && { echo fetched; exit 0; }\n', "")
                        text = text.replace("# --- FreeBSD's LinuxKPI and the kernel headers under it, with our patches on top\n", "")
                    elif replacement.startswith("int error ="):
                        text = text.replace(
                            "\tint error = lx_os_rproc_boot();\n\n\tspin_lock_bh(&bus.window_lock);",
                            "\tint error;\n\tspin_lock_bh(&bus.window_lock);",
                        )
                    elif replacement == "no PEACH_DEVICE":
                        text = text.replace("PEACH_DEVICE", "SOMETHING_ELSE")
                    else:
                        text = replacement
                    p.write_text(text)
                    with self.assertRaises(ValueError):
                        self.apply(root)

    def test_mhi_controller_config_is_the_mainline_wcn7850_one(self):
        # The overlay must not hard-code a second channel/event layout: it uses Mainline's config symbol.
        src = (HERE / "lx_mhi.c").read_text()
        self.assertIn("ath12k_wifi7_mhi_config_wcn7850", src)
        self.assertIn("mhi_register_controller(c, &ath12k_wifi7_mhi_config_wcn7850)", src)
        self.assertNotIn("nw_channels", src)
        self.assertNotIn("nw_events", src)
        self.assertNotIn("channel(&ul", src)
        self.assertNotIn("mhi_pcie_ipcr", src)


if __name__ == "__main__":
    unittest.main()
