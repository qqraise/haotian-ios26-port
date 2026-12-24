#!/usr/bin/env python3
"""Align the PEACH Wi-Fi transport with the standard Linux MHI host.

Applies haotian's M0 overlay to a pinned hackios-xnu-kernel tree (after
sensor-wifi/apply_kernel.py and wifi-peach-20261215/apply_kernel.py):

- wifi/lx/src/lx_mhi.c (platform side of Linux drivers/bus/mhi/host),
  lx_mhi.h, include/lx_mhi_compat.h and patches/include-linux-mhi-host.patch;
- tools/mk-ath12k.sh extracts the pinned Linux 7.0.14 MHI host (init/main/pm/boot)
  and compiles it into ath12k.o;
- lx_pci.c routes PEACH (0x110e) power_up/power_down to lx_mhi_power_up/down
  (K90 keeps lx_os_rproc_boot());
- annibale_lx.c/.h provide the QRTR link bridge (lx_os_qrtr_attach/input);
- mhi_pcie.c resolves Linux's "amss.bin" to the RAM-disk amss20.bin/amss.bin.

No third-party source is stored here: MHI host code is extracted from the
tarball mk-ath12k.sh already pins.  The transform is idempotent and refuses
missing anchors; rerunning leaves every file byte-identical.
"""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
PATCH = HERE / "patches/include-linux-mhi-host.patch"

MHI_TRACE = r"""#ifndef LX_MHI_TRACE_H
#define LX_MHI_TRACE_H
#define trace_mhi_gen_tre(...) ((void)0)
#define trace_mhi_intvec_states(...) ((void)0)
#define trace_mhi_tryset_pm_state(...) ((void)0)
#define trace_mhi_process_ev_ring(...) ((void)0)
#define trace_mhi_ctrl_event(...) ((void)0)
#define trace_mhi_data_event(...) ((void)0)
#define trace_mhi_pm_state(...) ((void)0)
#define trace_mhi_ring_ev_db(...) ((void)0)
#define trace_mhi_ring_chan_db(...) ((void)0)
#define trace_mhi_tryset_state(...) ((void)0)
#define trace_mhi_pm_st_transition(...) ((void)0)
#define trace_mhi_update_channel_state(...) ((void)0)
#define trace_mhi_ring_er_db(...) ((void)0)
#define trace_mhi_channel_command_start(...) ((void)0)
#define trace_mhi_channel_command_end(...) ((void)0)
#define TPS(x) (x)
#endif
"""


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"anchor is not unique (count={text.count(old)}): {old[:80]!r}")
    return text.replace(old, new, 1)


def lx_more_h(text):
    if '"lx_mhi_compat.h"' in text:
        return text
    if not text.rstrip().endswith("#endif"):
        raise ValueError("wifi/lx/include/lx_more.h has no final #endif")
    return text + '\n#include "lx_mhi_compat.h"\n'


def lx_pci_c(text):
    if "lx_mhi_power_up" in text:
        return text
    if "PEACH_DEVICE" not in text:
        raise ValueError("wifi/lx/ath12k/lx_pci.c: apply sensor-wifi/apply_kernel.py first (no PEACH_DEVICE)")
    text = replace_once(
        text,
        '#include <lx_os.h>\n#include "lx.h"\n',
        '#include <lx_os.h>\n#include "lx.h"\n#include "lx_mhi.h"\n',
    )
    text = replace_once(
        text,
        "\tu8 __iomem *mem;\t\t\t/* BAR0 */\n",
        "\tu8 __iomem *mem;\t\t\t/* BAR0 */\n\tunsigned long bar_len;\n",
    )
    text = replace_once(
        text,
        "\tbus.mem = lx_os_map_registers(physical, size);\n",
        "\tbus.mem = lx_os_map_registers(physical, size);\n\tbus.bar_len = size;\n",
    )
    old_up = """static int
bus_power_up(struct ath12k_base *ab)
{
\tint error = lx_os_rproc_boot();

\tspin_lock_bh(&bus.window_lock);
\tbus.window = ~0u;\t\t\t/* (the kernel's steps moved it) */
\tspin_unlock_bh(&bus.window_lock);
\treturn (-error);
}
"""
    new_up = """static int
bus_power_up(struct ath12k_base *ab)
{
\tint error;

\tif (ab->id.device == PEACH_DEVICE) {
\t\t/* PEACH: standard Linux MHI host (init/main/pm/boot), QRTR on IPCR. */
\t\terror = lx_mhi_power_up(bus.mem, bus.bar_len, ab->id.device);
\t\tif (error != 0) {
\t\t\tlx_tell("lx: standard MHI power-up failed: %d\\n", error);
\t\t\treturn (error);
\t\t}
\t} else {
\t\t/* K90 (WCN7850): keep the original hand-written step 7/8 path. */
\t\terror = lx_os_rproc_boot();
\t\tif (error != 0) {
\t\t\treturn (-error);
\t\t}
\t}
\tspin_lock_bh(&bus.window_lock);
\tbus.window = ~0u;\t\t\t/* (the kernel's steps moved it) */
\tspin_unlock_bh(&bus.window_lock);
\treturn (0);
}
"""
    text = replace_once(text, old_up, new_up)
    old_down = """static void
bus_power_down(struct ath12k_base *ab, bool is_suspend)
{
\tlx_tell("lx: the driver powers the card down: it is left running (the kernel does not stop it yet)\\n");
}
"""
    new_down = """static void
bus_power_down(struct ath12k_base *ab, bool is_suspend)
{
\tif (ab->id.device == PEACH_DEVICE) {
\t\tlx_mhi_power_down();
\t}
\tlx_tell("lx: the driver powers the card down: it is left running (the kernel does not stop it yet)\\n");
}
"""
    return replace_once(text, old_down, new_down)


def mk_ath12k(text):
    if "mk-host" in text or "mhi-host" in text:
        return text
    if "VERSION=7.0.14\n" not in text:
        raise ValueError("tools/mk-ath12k.sh no longer pins Linux 7.0.14")
    text = replace_once(
        text,
        "# --- FreeBSD's LinuxKPI and the kernel headers under it, with our patches on top\n",
        """# --- standard Linux MHI host (Mainline's WCN7860 sequence) compiled into the same object
M=$B/mhi-host
if [ ! -f "$M/include/linux/mhi.h" ] || [ ! -f "$M/drivers/bus/mhi/host/trace.h" ]; then
\t[ -f linux-$VERSION.tar.xz ] || { echo "mk-ath12k.sh: linux-$VERSION.tar.xz missing before MHI extraction" >&2; exit 1; }
\trm -rf "$M"
\tmkdir -p "$M"
\ttar xJf linux-$VERSION.tar.xz --strip-components=1 -C "$M" \\
\t\tlinux-$VERSION/drivers/bus/mhi linux-$VERSION/include/linux/mhi.h
\tcat > "$M/drivers/bus/mhi/host/trace.h" <<'MHI_TRACE'
""" + MHI_TRACE + """MHI_TRACE
fi

# --- FreeBSD's LinuxKPI and the kernel headers under it, with our patches on top
""",
    )
    text = replace_once(
        text,
        "\t-I$W/include -Igen -I$S -I$S/contrib/ck/include\n",
        "\t-I$W/include -I$M/include -Igen -I$S -I$S/contrib/ck/include\n",
    )
    text = replace_once(
        text,
        '\tif [ -z "$(find "$ROOT/tools/mk-ath12k.sh" "$W" src/ath12k "$K" -newer out/ath12k.o 2>/dev/null | head -1)" ]; then\n',
        '\tif [ -z "$(find "$ROOT/tools/mk-ath12k.sh" "$W" src/ath12k "$K" "$M" -newer out/ath12k.o 2>/dev/null | head -1)" ]; then\n',
    )
    text = replace_once(
        text,
        """for f in "$W"/src/*.c "$W"/ath12k/*.c; do
\to=obj/$(basename "$(dirname "$f")")_$(basename "$f" .c).o
\tOBJECTS="$OBJECTS $o"
\trun_compile "$f" $o $DFLAGS -I$W/src
done
""",
        """# Linux 7.0.14 drivers/bus/mhi/host: the same init/main/pm/boot Mainline uses.
for f in init main pm boot; do
\to=obj/mhi_host_$f.o
\tOBJECTS="$OBJECTS $o"
\trun_compile "$M/drivers/bus/mhi/host/$f.c" $o $DFLAGS -I$M/drivers/bus/mhi/host
done
for f in "$W"/src/*.c "$W"/ath12k/*.c; do
\to=obj/$(basename "$(dirname "$f")")_$(basename "$f" .c).o
\tOBJECTS="$OBJECTS $o"
\trun_compile "$f" $o $DFLAGS -I$W/src
done
""",
    )
    return text


def mhi_pcie_c(text):
    if 'strcmp(last, "amss.bin") == 0' in text:
        return text
    return replace_once(
        text,
        '\tlast = last == NULL ? name : last + 1;\n'
        '\tif (strcmp(last, "board.bin") == 0) {\n',
        '\tlast = last == NULL ? name : last + 1;\n'
        '\tif (strcmp(last, "amss.bin") == 0) {\n'
        '\t\tfile = "amss20.bin";\n'
        '\t\talt = "amss.bin";\n'
        '\t} else if (strcmp(last, "board.bin") == 0) {\n',
    )


def annibale_lx_c(text):
    if "lx_os_qrtr_attach" in text:
        return text
    text = replace_once(
        text,
        "#include <sys/annibale_lx.h>\n",
        "#include <sys/annibale_lx.h>\n#include <sys/annibale_qrtr.h>\n",
    )
    anchor = """int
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
    add = anchor + """
/* The standard MHI host's IPCR endpoint (wifi/lx/src/lx_mhi.c) talks to the QRTR router here. */
static int (*lx_qrtr_send)(const void *data, unsigned long length);

static int
lx_qrtr_send_adapter(const void *data, uint32_t length)
{
\treturn lx_qrtr_send != NULL ? lx_qrtr_send(data, length) : EIO;
}

int
lx_os_qrtr_attach(int (*send)(const void *data, unsigned long length))
{
\tlx_qrtr_send = send;
\tannibale_qrtr_attach(lx_qrtr_send_adapter);
\treturn 0;
}

void
lx_os_qrtr_input(const void *data, unsigned long length)
{
\tannibale_qrtr_input(data, (uint32_t)length);
}
"""
    return replace_once(text, anchor, add)


def annibale_lx_h(text):
    if "lx_os_qrtr_attach" in text:
        return text
    return replace_once(
        text,
        "int\t lx_os_firmware(const char *name, const void **data, unsigned long *size);\n",
        "int\t lx_os_firmware(const char *name, const void **data, unsigned long *size);\n"
        "/* QRTR over the standard MHI host's IPCR channels: the datagram sender and received datagrams */\n"
        "int\t lx_os_qrtr_attach(int (*send)(const void *data, unsigned long length));\n"
        "void\t lx_os_qrtr_input(const void *data, unsigned long length);\n",
    )


def apply_tree(root):
    root = Path(root)
    changes = []
    # Pre-validate anchors before mutating anything.
    builder = root / "tools/mk-ath12k.sh"
    if not builder.is_file():
        raise ValueError(f"{builder}: not a hackios-xnu-kernel tree")
    new_builder = mk_ath12k(builder.read_text())
    changes.append((builder, new_builder))

    lx_pci = root / "wifi/lx/ath12k/lx_pci.c"
    if not lx_pci.is_file():
        raise ValueError(f"{lx_pci}: missing")
    changes.append((lx_pci, lx_pci_c(lx_pci.read_text())))

    lx_more = root / "wifi/lx/include/lx_more.h"
    if not lx_more.is_file():
        raise ValueError(f"{lx_more}: missing")
    changes.append((lx_more, lx_more_h(lx_more.read_text())))

    trees = [root / "xnu/files"]
    if (root / "xnu-src/xnu-12377.121.6/bsd/conf/files").is_file():
        trees.append(root / "xnu-src/xnu-12377.121.6")
    if not (trees[0] / "bsd/dev/annibale/annibale_lx.c").is_file():
        raise ValueError(f"{trees[0]}: not a hackios-xnu-kernel xnu/files tree")
    for tree in trees:
        for relative, fn in (
            ("bsd/dev/annibale/annibale_lx.c", annibale_lx_c),
            ("bsd/sys/annibale_lx.h", annibale_lx_h),
            ("bsd/dev/mhi/mhi_pcie.c", mhi_pcie_c),
        ):
            path = tree / relative
            if not path.is_file():
                raise ValueError(f"{path}: missing")
            changes.append((path, fn(path.read_text())))

    # New overlay files.
    overlay = [
        (root / "wifi/lx/src/lx_mhi.c", (HERE / "lx_mhi.c").read_bytes()),
        (root / "wifi/lx/src/lx_mhi.h", (HERE / "lx_mhi.h").read_bytes()),
        (root / "wifi/lx/include/lx_mhi_compat.h", (HERE / "lx_mhi_compat.h").read_bytes()),
        (root / "wifi/lx/patches/include-linux-mhi-host.patch", PATCH.read_bytes()),
    ]

    for path, contents in changes:
        with path.open("w", encoding="utf-8", newline="\n") as handle:
            handle.write(contents)
    for path, contents in overlay:
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_bytes() != contents:
            path.write_bytes(contents)
    return [path for path, _ in changes] + [path for path, _ in overlay]


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: apply_kernel.py <kernel-tree>")
    for changed in apply_tree(sys.argv[1]):
        print("applied", changed)
