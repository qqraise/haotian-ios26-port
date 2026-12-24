/*
 * haotian (Xiaomi 15 Pro, O2) board inputs for the UniXNU Ath12kWifi module.
 *
 * All hardware facts below come from this phone's own device tree
 * (.tmp/local-inputs/fdt/live.dts: pcie@1c00000, qcom,cnss-peach@b0000000),
 * ANDROID-DRIVERS-20261217.md §§2/4/7 and the already device-verified
 * mhi_pcie_power.c / mhi_pcie_fw.c steps 2-7 (574 ms to AMSS, EE=2).
 *
 * PCIe0: parf 0x1c00000, phy 0x1c06000, dm_core 0x40000000 (DBI/ELBI/iATU),
 * gcc 0x100000, tlmm 0xf100000; PERST# GPIO 102, WLAN_EN GPIO 16,
 * SMMU streams 0x1400/0x1401, PDC s5f.v 876 mV. The endpoint is PEACH
 * 17cb:110e (WCN7860 / FastConnect 7900).
 *
 * Stage 2a: this file defines the lx_platform / nw_board callbacks and the
 * board power-up used by the module. It does not call nw_wifi_start yet: the
 * 128 component objects are linked in stage 2b, keeping each stage a single
 * verifiable change.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#include "../mhi/mhi_pcie_private.h"
#include "nw_abi.h"

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern uint32_t mhi_pcie_ep_conf_read(unsigned where);
extern void mhi_pcie_ep_conf_write(unsigned where, uint32_t value);
extern uint64_t kvtophys(vm_offset_t va);
extern uint64_t mhi_pcie_radio_iova(uint64_t pa);
extern uint64_t mhi_pcie_radio_to_pa(uint64_t bus);
extern void _disable_preemption(void);
extern void _enable_preemption(void);
extern void nw_wifi_set_platform(const struct lx_platform *p);
extern int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b);
extern void nw_wifi_poll(void);
/* merge_component.py prefixes the module's global symbols with nwk_. */
extern unsigned int nwk_ath12k_debug_mask;
/* nw_control_endpoint.h (Ath12kWifi): nw_wifi_start -> cfg80211_init -> nl80211_init
 * calls nw_wifi_control_bind(), which requires a transport installed first. */
struct nw_control_transport {
	void *context;
	int (*send)(void *context, uint64_t session, const void *bytes, size_t length);
	void (*wake)(void *context);
};
extern int nw_wifi_control_transport_set(const struct nw_control_transport *transport);

#define UNWIFI_SAY(...) mhi_pcie_say(__VA_ARGS__)

static uint64_t
u_now_ns(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

static uint64_t
u_now_ms(void)
{
	return u_now_ns() / 1000000ULL;
}

static uint64_t
u_boot_ns(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_continuous_time(), &ns);
	return ns;
}

static uint8_t u_board_mac[6];
static char u_board_mac_text[40];
static int u_board_mac_ready;

static int
u_hex_nibble(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

/* The same address for en0, mac80211's wlan0 and the component's
 * wlan_mac.bin lookup. Without a factory address use a stable local one. */
static void
u_prepare_board_mac(void)
{
	char text[64];
	unsigned nibbles = 0;
	int high = -1;

	if (u_board_mac_ready) {
		return;
	}
	bzero(u_board_mac, sizeof(u_board_mac));
	if (PE_parse_boot_arg_str("wifi_mac", text, sizeof(text))) {
		for (const char *p = text; *p != '\0' && nibbles < 12; p++) {
			int v = u_hex_nibble(*p);

			if (v < 0) {
				if (*p == ':' || *p == '-') {
					continue;
				}
				break;
			}
			if (high < 0) {
				high = v;
			} else {
				u_board_mac[nibbles / 2] =
				    (uint8_t)(high << 4 | v);
				high = -1;
				nibbles += 2;
			}
		}
	}
	if (nibbles != 12) {
		u_board_mac[0] = 0x02;
		u_board_mac[1] = 0x00;
		u_board_mac[2] = 0x00;
		u_board_mac[3] = 0x00;
		u_board_mac[4] = 0x00;
		u_board_mac[5] = 0x01;
	}
	snprintf(u_board_mac_text, sizeof(u_board_mac_text),
	    "wifi_mac=%02x%02x%02x%02x%02x%02x\n",
	    u_board_mac[0], u_board_mac[1], u_board_mac[2],
	    u_board_mac[3], u_board_mac[4], u_board_mac[5]);
	u_board_mac_ready = 1;
}

int
unixnu_wifi_board_mac(uint8_t out[6])
{
	u_prepare_board_mac();
	memcpy(out, u_board_mac, 6);
	return 0;
}

static void
u_sleep_ms(unsigned int ms)
{
	delay_for_interval((uint64_t)ms * 1000ULL, NSEC_PER_USEC);
}

static void
u_busy_delay_us(unsigned int us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

static void u_rddm_poll(void);

static void
u_poll(void)
{
	/* Called from inside lx_pump(); nw_wifi_step itself calls lx_pump,
	 * so polling back into step would recurse until the kernel stack
	 * overflows. UniXNU-sheng's pPoll only pumps the board poll hook. */
	u_rddm_poll();
	nw_wifi_poll();
}

/* ---- RDDM RAM-dump scan on the first firmware crash (diagnostic only) ---- */
struct u_dma_rec {
	uint8_t *va;
	uint64_t pa;
	size_t n;
};
static struct u_dma_rec u_dmas[256];
static unsigned u_dma_count;
static void *u_host_mem_va;
static uint64_t u_host_mem_pa;
static int u_host_mem_stage;

#define U_HOST_POOL_SIZE 0xb05000ULL
#define U_HOST_SIZE      0x710000ULL
#define U_CALDB_SIZE     0x3f4000ULL
static volatile uint32_t *u_bar_regs;
static size_t u_bar_bytes;
static volatile uint64_t u_rddm_trigger;
static int u_rddm_state;
static uint64_t u_rddm_deadline;

static void *
u_to_va(uint64_t pa, uint64_t n)
{
	pa = mhi_pcie_radio_to_pa(pa);
	for (unsigned i = 0; i < u_dma_count; i++) {
		if (pa >= u_dmas[i].pa && pa + n <= u_dmas[i].pa + u_dmas[i].n) {
			return u_dmas[i].va + (pa - u_dmas[i].pa);
		}
	}
	return NULL;
}

static int
u_printable(uint8_t c)
{
	return c >= 0x20 && c < 0x7f;
}

static int
u_looks_like_error(const char *t, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (t[i] == '%') {
			return 0;
		}
	}
	for (size_t i = 0; i + 3 < n; i++) {
		if (t[i] == '.' && t[i + 1] == 'c' && t[i + 2] == ':' &&
		    t[i + 3] >= '0' && t[i + 3] <= '9') {
			return 1;
		}
		if (i + 5 <= n && (!memcmp(t + i, "ssert", 5) ||
		    !memcmp(t + i, "SSERT", 5) || !memcmp(t + i, "FATAL", 5))) {
			return 1;
		}
		if (i + 8 <= n && !memcmp(t + i, "rr_fatal", 8)) {
			return 1;
		}
	}
	return 0;
}

static void
u_rddm_poll(void)
{
	uint32_t bhie, status = 0;
	uint64_t now;

	if (u_rddm_state != 1 || !u_bar_regs || !u_rddm_trigger) {
		return;
	}
	now = u_now_ms();
	if (now < u_rddm_trigger + 200) {
		return;
	}
	bhie = u_bar_regs[0x2c / 4];
	if (bhie >= u_bar_bytes || (bhie & 3)) {
		u_rddm_state = 2;
		return;
	}
	status = u_bar_regs[(bhie + 0x78) / 4];
	if ((status >> 30) < 2 && now < u_rddm_deadline) {
		return;
	}
	u_rddm_state = 2;
	{
		uint64_t vec = (uint64_t)u_bar_regs[(bhie + 0x60) / 4] |
		    ((uint64_t)u_bar_regs[(bhie + 0x64) / 4] << 32);
		uint32_t vec_bytes = u_bar_regs[(bhie + 0x68) / 4];
		const uint8_t *table = u_to_va(vec, vec_bytes);
		unsigned found = 0;
		uint64_t scanned = 0;

		UNWIFI_SAY("unixnu-wifi: rddm upload status=%08x table=%#llx bytes=%u",
		    status, (unsigned long long)vec, vec_bytes);
		if (table == NULL || (status >> 30) != 2) {
			return;
		}
		for (uint32_t e = 0; e + 16 <= vec_bytes && found < 32; e += 16) {
			uint64_t addr, size;
			const uint8_t *seg;

			memcpy(&addr, table + e, 8);
			memcpy(&size, table + e + 8, 8);
			seg = u_to_va(addr, size);
			if (seg == NULL) {
				continue;
			}
			scanned += size;
			for (uint64_t i = 0; i < size && found < 32;) {
				uint64_t j;
				size_t n, len;
				char body[81];

				if (!u_printable(seg[i])) {
					i++;
					continue;
				}
				j = i;
				while (j < size && u_printable(seg[j]) && j - i < 200) {
					j++;
				}
				n = (size_t)(j - i);
				if (n >= 10 && u_looks_like_error((const char *)(seg + i), n)) {
					len = n < 80 ? n : 80;
					memcpy(body, seg + i, len);
					body[len] = 0;
					for (size_t k = 0; k < len; k++) {
						if (!u_printable((uint8_t)body[k])) {
							body[k] = '?';
						}
					}
					UNWIFI_SAY("unixnu-wifi: rddm %u+%llx: %s",
					    e / 16, (unsigned long long)i, body);
					found++;
				}
				i = j;
			}
		}
		UNWIFI_SAY("unixnu-wifi: rddm scan %llu bytes, %u messages",
		    (unsigned long long)scanned, found);
		/* Context from the crash record (segment 0) and the firmware's
		 * own runtime log (segment 1, 0x78000 on), as sheng's WifiProbe
		 * does: the second immediately precedes the assertion. */
		{
			static const struct {
				uint32_t seg;
				uint64_t from;
				uint64_t to;
				size_t min;
			} ranges[] = {
				{ 0, 0, 0x1000, 4 },
				{ 0, 0xec00, 0xf400, 4 },
				{ 1, 0x78000, 0x80000, 12 },
			};
			unsigned lines = 0;

			for (unsigned r = 0; r < sizeof(ranges) / sizeof(ranges[0]) &&
			    lines < 140; r++) {
				uint64_t addr, size;
				const uint8_t *seg;
				uint64_t to;

				if ((uint64_t)(ranges[r].seg + 1) * 16 > vec_bytes) {
					continue;
				}
				memcpy(&addr, table + ranges[r].seg * 16, 8);
				memcpy(&size, table + ranges[r].seg * 16 + 8, 8);
				seg = u_to_va(addr, size);
				if (seg == NULL || ranges[r].from >= size) {
					continue;
				}
				to = ranges[r].to < size ? ranges[r].to : size;
				for (uint64_t i = ranges[r].from; i < to && lines < 140;) {
					uint64_t j;
					size_t n, len;
					char body[81];

					if (!u_printable(seg[i])) {
						i++;
						continue;
					}
					j = i;
					while (j < to && u_printable(seg[j]) && j - i < 200) {
						j++;
					}
					n = (size_t)(j - i);
					{
						int has_pct = 0;

						for (size_t k = 0; k < n; k++) {
							if (seg[i + k] == '%') {
								has_pct = 1;
								break;
							}
						}
						if (has_pct) {
							i = j;
							continue;
						}
					}
					if (n >= ranges[r].min) {
						len = n < 80 ? n : 80;
						memcpy(body, seg + i, len);
						body[len] = 0;
						UNWIFI_SAY("unixnu-wifi: rddm log%u+%llx: %s",
						    r, (unsigned long long)i, body);
						lines++;
					}
					i = j;
				}
			}
		}
		/* Raw RDDM header/crash record words (first 1.5 KiB of segment 0):
		 * the section descriptors and registers sit between the names. */
		if (vec_bytes >= 16) {
			uint64_t addr, size;
			const uint8_t *seg;

			memcpy(&addr, table, 8);
			memcpy(&size, table + 8, 8);
			seg = u_to_va(addr, size);
			if (seg != NULL) {
				UNWIFI_SAY("unixnu-wifi: rddm seg0 words 0..0x600");
				for (uint64_t off = 0; off < 0x600 && off + 32 <= size; off += 32) {
					const volatile uint32_t *w =
					    (const volatile uint32_t *)(seg + off);

					UNWIFI_SAY("unixnu-wifi: rddm hdr %03llx: %08x %08x %08x %08x %08x %08x %08x %08x",
					    (unsigned long long)off, w[0], w[1], w[2], w[3],
					    w[4], w[5], w[6], w[7]);
				}
			}
		}
	}
}

static int
u_has_text(const char *s, const char *w)
{
	for (; s != NULL && *s; s++) {
		const char *a = s, *b = w;
		while (*a && *b && *a == *b) {
			a++;
			b++;
		}
		if (*b == 0) {
			return 1;
		}
	}
	return 0;
}

static void
u_log(int level, const char *line)
{
	if (u_rddm_state == 0 && line != NULL &&
	    (u_has_text(line, "MHI_CB_EE_RDDM") ||
	     u_has_text(line, "MHI_CB_SYS_ERROR"))) {
		u_rddm_trigger = u_now_ms() | 1;
		u_rddm_deadline = u_rddm_trigger + 3000;
		u_rddm_state = 1;
	}
	UNWIFI_SAY("unixnu-wifi (%d): %s", level, line ? line : "");
}

static void
u_halt(void)
{
	UNWIFI_SAY("unixnu-wifi: halted by the module");
	for (;;) {
		u_sleep_ms(1000);
	}
}

/* lx_platform.free takes no size: keep the allocation size just before the
 * returned pointer, the same trick UniXNU-sheng's hAlloc/hFree uses. */
static void *
u_alloc(size_t n)
{
	uint8_t *p = kalloc_data(n + 16, Z_WAITOK | Z_ZERO);

	if (p == NULL) {
		return NULL;
	}
	*(size_t *)p = n + 16;
	return p + 16;
}

static void
u_free(void *q)
{
	uint8_t *p;

	if (q == NULL) {
		return;
	}
	p = (uint8_t *)q - 16;
	kfree_data(p, *(size_t *)p);
}

/* Everything the endpoint reads or writes lives in lowdma (< 4 GB), where
 * mhi_pcie_radio_memory returns bus address == physical address. */
static void *
u_dma_alloc(size_t n, uint64_t *bus)
{
	uint64_t pa = 0;
	void *va;

	/* HOST_DDR + CALDB + LPASS are contiguous in firmware's fixed layout.
	 * Return them from one reserved pool at IOVA 0x98000000 in request
	 * order (type 1, 4, 11). */
	if (u_host_mem_va != NULL && u_host_mem_stage == 0 && n == U_HOST_SIZE) {
		u_host_mem_stage = 1;
		va = u_host_mem_va;
		pa = u_host_mem_pa;
	} else if (u_host_mem_va != NULL && u_host_mem_stage == 1 &&
	    n == U_CALDB_SIZE) {
		u_host_mem_stage = 2;
		va = (uint8_t *)u_host_mem_va + U_HOST_SIZE;
		pa = u_host_mem_pa + U_HOST_SIZE;
	} else if (u_host_mem_va != NULL && u_host_mem_stage == 2 && n == 0x1000) {
		u_host_mem_stage = 3;
		va = (uint8_t *)u_host_mem_va + U_HOST_SIZE + U_CALDB_SIZE;
		pa = u_host_mem_pa + U_HOST_SIZE + U_CALDB_SIZE;
	} else {
		va = mhi_pcie_radio_memory(n, &pa);
	}

	if (va != NULL && bus != NULL) {
		*bus = mhi_pcie_radio_iova(pa);
		if (!(va >= u_host_mem_va &&
		    (uint8_t *)va < (uint8_t *)u_host_mem_va + U_HOST_POOL_SIZE) &&
		    u_dma_count < sizeof(u_dmas) / sizeof(u_dmas[0])) {
			u_dmas[u_dma_count].va = va;
			u_dmas[u_dma_count].pa = pa;
			u_dmas[u_dma_count].n = n;
			u_dma_count++;
		}
	}
	return va;
}

static void
u_dma_free(size_t n, void *p, uint64_t bus)
{
	(void)n;
	(void)p;
	(void)bus;
	/* u_dma_alloc returns memory from mhi_pcie_radio_memory(), the loader's
	 * shared lowdma bump arena mapped by ml_io_map_unmappable(). It is not a
	 * u_alloc() object (no 16-byte kalloc size header), so it must never be
	 * passed to u_free()/kfree_data(): ath12k_ce_free_pipes() doing so
	 * panicked with "kfree: addr ... not found in any zone". */
}

static uint64_t
u_dma_map(void *p, size_t n, int dir)
{
	(void)n;
	(void)dir;
	return p == NULL ? 0 : mhi_pcie_radio_iova(kvtophys((vm_offset_t)p));
}

static void
u_dma_sync(uint64_t bus, size_t n, int dir)
{
	(void)bus;
	(void)n;
	(void)dir;
}

static int
u_fw_get(const char *name, const uint8_t **data, size_t *size)
{
	uint64_t bytes = 0;
	const uint8_t *p;

	if (name != NULL && strcmp(name, "wlan_mac.bin") == 0) {
		u_prepare_board_mac();
		*data = (const uint8_t *)u_board_mac_text;
		*size = strlen(u_board_mac_text);
		return 0;
	}
	p = name ? mhi_pcie_radio_file(name, &bytes) : NULL;

	if (p == NULL || bytes == 0 || bytes > 64 * 1024 * 1024) {
		return -1;
	}
	*data = p;
	*size = (size_t)bytes;
	return 0;
}

static void
u_preempt_disable(void)
{
	_disable_preemption();
}

static void
u_preempt_enable(void)
{
	_enable_preemption();
}

static const struct lx_platform u_platform = {
	u_now_ms, u_sleep_ms, u_poll, u_log, u_halt, u_alloc, u_free,
	u_dma_alloc, u_dma_free, u_dma_map, u_dma_sync, u_fw_get,
	u_now_ns, u_boot_ns, u_busy_delay_us, u_preempt_disable, u_preempt_enable,
};

/* The kernel-side control client in unixnu_wifi_sta.c owns a control session
 * and answers mainline's SCAN/JOIN requests, so events and replies go there. */
extern int unixnu_wifi_control_send(void *context, uint64_t session,
    const void *bytes, size_t length);

static int
u_control_send(void *context, uint64_t session, const void *bytes,
    size_t length)
{
	return unixnu_wifi_control_send(context, session, bytes, length);
}

static void
u_control_wake(__unused void *context)
{
}

static const struct nw_control_transport u_control_transport = {
	NULL, u_control_send, u_control_wake,
};

static vm_offset_t u_bar;
static uint64_t u_bar_pa, u_bar_size, u_msi_pa;
static uint32_t u_msi_cap;

/* Bit 31 of off asks for a capability at u_msi_cap, as UniXNU's nw_board does. */
static unsigned
u_cfg_offset(int off)
{
	uint32_t o = (uint32_t)off;

	if (o & 0x80000000u) {
		return u_msi_cap + (o & 0x7fffffffu);
	}
	return o;
}

static int
u_cfg_read(int off, int size, uint32_t *v)
{
	uint32_t w;

	if (v == NULL || (size != 1 && size != 2 && size != 4)) {
		return -1;
	}
	w = mhi_pcie_ep_conf_read(u_cfg_offset(off));
	if (size == 4) {
		*v = w;
	} else {
		unsigned shift = ((size == 2) ? (u_cfg_offset(off) & 2) : (u_cfg_offset(off) & 3)) * 8;
		*v = (w >> shift) & ((size == 2) ? 0xffffu : 0xffu);
	}
	return 0;
}

static int
u_cfg_write(int off, int size, uint32_t v)
{
	unsigned where = u_cfg_offset(off);

	if (size != 1 && size != 2 && size != 4) {
		return -1;
	}
	if (size == 4) {
		mhi_pcie_ep_conf_write(where, v);
		return 0;
	}
	{
		unsigned shift = ((size == 2) ? (where & 2) : (where & 3)) * 8;
		uint32_t mask = ((size == 2) ? 0xffffu : 0xffu) << shift;
		uint32_t w = mhi_pcie_ep_conf_read(where & ~3u);

		mhi_pcie_ep_conf_write(where & ~3u, (w & ~mask) | ((v << shift) & mask));
	}
	return 0;
}

static int
u_msi_target(uint32_t *lo, uint32_t *hi, uint32_t *data)
{
	if (lo == NULL || hi == NULL || data == NULL || u_msi_pa == 0) {
		return -1;
	}
	*lo = (uint32_t)mhi_pcie_radio_iova(u_msi_pa);
	*hi = (uint32_t)(mhi_pcie_radio_iova(u_msi_pa) >> 32);
	*data = 0;
	return 0;
}

static struct nw_board u_board = {
	.bar = NULL,
	.bar_len = 0,
	.device_id = 0x110e,              /* PEACH, haotian's own endpoint */
	.msi_cap = 0,
	.irq_base = 1000,                 /* same vector base as UniXNU-sheng */
	.cfg_read = u_cfg_read,
	.cfg_write = u_cfg_write,
	.msi_target = u_msi_target,
	.map_phys = NULL,
	.diagnostics = 0,
	.pci_mrrs = 512,
};

const struct lx_platform *
unixnu_wifi_platform(void)
{
	return &u_platform;
}

const struct nw_board *
unixnu_wifi_board(void)
{
	return &u_board;
}

/*
 * PCIe0 power-up and the config/BAR survey have already run in mhi_pcie.c's
 * steps 1-6 (with pcie_power=1) before step 10 calls us. Do not run the old
 * hand-written firmware boot here: the UniXNU module has its own Linux MHI
 * host and boots the firmware from PBL itself. This function only hands the
 * module the endpoint's mapped BAR0, config hooks and MSI target, then
 * starts it.
 * Returns 0 when the board inputs are ready for nw_wifi_start.
 */
int
unixnu_wifi_board_start(void)
{
	uint32_t cap, hdr;

	if (!mhi_pcie_radio_registers(&u_bar_pa, &u_bar_size) || u_bar_size == 0) {
		UNWIFI_SAY("unixnu-wifi: PCIe0 / BAR0 unavailable");
		return -1;
	}
	u_bar = ml_io_map_wcomb(u_bar_pa, u_bar_size);
	if (u_bar == 0) {
		UNWIFI_SAY("unixnu-wifi: BAR0 cannot be mapped");
		return -1;
	}
	u_bar_regs = (volatile uint32_t *)u_bar;
	u_bar_bytes = (size_t)u_bar_size;
	u_host_mem_va = mhi_pcie_radio_memory(U_HOST_POOL_SIZE, &u_host_mem_pa);
	if (u_host_mem_va == NULL) {
		UNWIFI_SAY("unixnu-wifi: no low DMA memory for host DDR");
		return -1;
	}
	UNWIFI_SAY("unixnu-wifi: host DDR pool reserved pa=%#llx iova=%#llx",
	    u_host_mem_pa, mhi_pcie_radio_iova(u_host_mem_pa));
	if (u_dma_count < sizeof(u_dmas) / sizeof(u_dmas[0])) {
		u_dmas[u_dma_count].va = u_host_mem_va;
		u_dmas[u_dma_count].pa = u_host_mem_pa;
		u_dmas[u_dma_count].n = (size_t)U_HOST_POOL_SIZE;
		u_dma_count++;
	}
	u_board.device_id = (uint16_t)mhi_pcie_radio_device();
	u_board.bar = (void *)u_bar;
	u_board.bar_len = (size_t)u_bar_size;
	/* Walk the endpoint's PCI capability list from the standard header (0x34) for MSI (0x05). */
	hdr = mhi_pcie_ep_conf_read(0x34) & 0xff;
	for (unsigned i = 0; i < 48 && hdr >= 0x40 && (hdr & 3) == 0; i++) {
		cap = mhi_pcie_ep_conf_read(hdr);
		if ((cap & 0xff) == 0x05) {
			u_msi_cap = hdr;
			break;
		}
		hdr = (cap >> 8) & 0xff;
	}
	u_board.msi_cap = (uint16_t)u_msi_cap;
	{
		void *msi = mhi_pcie_radio_memory(4096, &u_msi_pa);

		if (msi == NULL) {
			UNWIFI_SAY("unixnu-wifi: no low DMA memory for MSI target");
			return -1;
		}
	}
	UNWIFI_SAY("unixnu-wifi: board ready device=%#x bar=%#llx+%#llx msi=%#x msi_pa=%#llx",
	    u_board.device_id, u_bar_pa, u_bar_size, u_msi_cap, u_msi_pa);
	nw_wifi_set_platform(&u_platform);
	if (nw_wifi_control_transport_set(&u_control_transport) != 0) {
		UNWIFI_SAY("unixnu-wifi: control transport registration failed");
		return -1;
	}
	{
		int err = nw_wifi_start(&u_platform, &u_board);
		uint32_t debug = 0;

		if (err == 0 &&
		    PE_parse_boot_argn("wifi_debug", &debug, sizeof(debug))) {
			nwk_ath12k_debug_mask = debug;
		}
		return err;
	}
}
