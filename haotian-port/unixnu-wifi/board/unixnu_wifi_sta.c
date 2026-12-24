/*
 * Stage 3b: connect the UniXNU Ath12kWifi station to the kernel's existing
 * iOS 26 Apple80211 bridge (annibale_apple80211.c + annibale_sta.c), which is
 * already compiled into this kernel. The HakiOS annibale_lx.c caller of
 * annibale_sta_attach() was removed with mk-ath12k.sh in stage 3a, so this file
 * supplies the ops from the UniXNU module instead.
 *
 * Control plane only: switch, scan, join, leave, status and link events.
 * Ethernet rx/tx onto en0 is stage 3c.
 */
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/annibale_sta.h>
#include <sys/annibale_net.h>
#include <sys/kpi_mbuf.h>
#include "nw_abi.h"

extern void nw_wifi_set_events(const struct nw_wifi_events *ev);
extern int nw_wifi_scan_frequencies(const uint8_t *ssid, size_t len, const uint32_t *mhz, size_t count);
extern int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid,
                           const char *pass, size_t plen);
extern void nw_wifi_disconnect(void);
extern void nw_wifi_power(int enabled);
extern int nw_wifi_bss_count(void);
extern int nw_wifi_bss_get(int i, struct nw_bss_info *out);
extern void nw_wifi_status_get(struct nw_wifi_status *st);
extern int nw_wifi_step(void);
extern int nw_wifi_tx_packet_ex(void *context, size_t length, nw_packet_reader reader,
                                void (*release)(void *), uint32_t csum_flags, int *wake_needed);
extern void annibale_sta_attach(const struct annibale_sta_ops *ops);
extern void annibale_sta_lost(int error);
extern int unixnu_wifi_board_mac(uint8_t out[6]);
extern void nwk_nw_pbkdf2_sha1(const char *pass, size_t plen,
    const uint8_t *salt, size_t slen, unsigned iterations, uint8_t *out,
    size_t olen);

static void
u_sleep_ms(unsigned int ms)
{
	delay_for_interval((uint64_t)ms * 1000ULL, NSEC_PER_USEC);
}

static volatile int u_scan_done, u_connect_done, u_connect_result;
static volatile int u_pump_event;
static int u_autoscan, u_autoscan_attempts;
static int u_autoscan_freqs;
static uint64_t u_autoscan_last_ms;
static uint64_t u_start_ms;
static uint64_t u_ms(void);
static void u_supp_tick(void);
static const uint8_t *u_find_ie(const uint8_t *ies, size_t length,
    uint8_t id, size_t *out_len);
static int u_rsn_check(const uint8_t *e);
static unsigned u_ops_channels(struct annibale_sta_channel *channels,
    unsigned most);
static char u_autojoin_ssid[33], u_autojoin_pass[65];
static int u_autojoin_index = -1, u_autojoin_open, u_autojoin_done;

/* lx_pump() runs interrupts, due timers and workqueue callbacks inline, and
 * must be called continuously while the module is live: MHI mission-mode
 * work, QRTR on the IPCR channels, QMI firmware-ready and WMI events all
 * advance only from it. One pump thread owns nw_wifi_step() so no two threads
 * enter lx_pump() at once. */
static void
u_pump_thread(__unused void *arg, __unused wait_result_t wait_result)
{
	for (;;) {
		(void)nw_wifi_step();
		u_supp_tick();
		if (u_autoscan && u_autoscan_attempts < 10 &&
		    !annibale_sta_busy() && nw_wifi_bss_count() > 0) {
			u_autoscan_attempts = 10;
		}
		if (u_autoscan && u_autoscan_attempts < 10 &&
		    u_ms() - u_start_ms >= 4000 &&
		    u_ms() - u_autoscan_last_ms >= 4000 &&
		    !annibale_sta_busy()) {
			struct annibale_sta_scan scan;

			bzero(&scan, sizeof(scan));
			if (u_autoscan_freqs) {
				struct annibale_sta_channel channels[64];
				unsigned n = u_ops_channels(channels, 64);

				for (unsigned i = 0; i < n && i < 64; i++) {
					scan.frequencies[i] =
					    channels[i].frequency;
				}
				scan.frequency_count = (uint16_t)n;
			}
			u_autoscan_attempts++;
			u_autoscan_last_ms = u_ms();
			printf("unixnu-wifi (6): autoscan %d requested: %d\n",
			    u_autoscan_attempts,
			    annibale_sta_ask_scan(&scan));
		}
		if (u_autoscan && u_autojoin_done == 0 &&
		    !annibale_sta_busy() && nw_wifi_bss_count() > 0 &&
		    (u_autojoin_ssid[0] != '\0' || u_autojoin_index >= 0 ||
		    u_autojoin_open)) {
			struct annibale_sta_join join;
			struct nw_bss_info info;
			int index = u_autojoin_index;

			bzero(&join, sizeof(join));
			if (index < 0) {
				int n = nw_wifi_bss_count();
				index = -1;
				for (int i = 0; i < n; i++) {
					if (nw_wifi_bss_get(i, &info) != 0) {
						continue;
					}
					if (u_autojoin_open) {
						if (info.ssid_len != 0 &&
						    u_find_ie(info.ie,
						    info.ie_len, 48,
						    NULL) == NULL) {
							index = i;
							break;
						}
					} else if (info.ssid_len ==
					    strlen(u_autojoin_ssid) &&
					    memcmp(info.ssid,
					    u_autojoin_ssid,
					    info.ssid_len) == 0) {
						index = i;
						break;
					}
				}
			}
			if (index >= 0 &&
			    nw_wifi_bss_get(index, &info) == 0) {
				size_t plen = strlen(u_autojoin_pass);

				memcpy(join.ssid, info.ssid, info.ssid_len);
				join.ssid_length = info.ssid_len;
				if (plen > 0) {
					join.security = ANNIBALE_STA_WPA2_PSK;
					join.passphrase_length =
					    plen > sizeof(join.passphrase) ?
					    sizeof(join.passphrase) : plen;
					memcpy(join.passphrase,
					    u_autojoin_pass,
					    join.passphrase_length);
				} else {
					join.security = ANNIBALE_STA_OPEN;
				}
				u_autojoin_done = 1;
				printf("unixnu-wifi (6): autojoin index %d (ssid_len %u, security %d, pass_len %u): %d\n",
				    index, join.ssid_length, join.security,
				    join.passphrase_length,
				    annibale_sta_ask_join(&join));
				bzero(join.passphrase, sizeof(join.passphrase));
			}
		}
		assert_wait_timeout((event_t)&u_pump_event, THREAD_UNINT, 1, NSEC_PER_MSEC);
		thread_block(THREAD_CONTINUE_NULL);
	}
}

static void
u_on_scan_done(void)
{
	u_scan_done = 1;
}

static void
u_on_connect_done(int result)
{
	u_connect_result = result;
	u_connect_done = 1;
	annibale_net_link_state(result == 0);
}

static void
u_on_link_lost(int reason)
{
	annibale_net_link_state(false);
	annibale_sta_lost(reason);
}

static void
u_on_rx(const uint8_t *eth, size_t len)
{
	if (eth != NULL && len <= ANNIBALE_NET_FRAME_MAX) {
		annibale_net_input(eth, len);
	}
}

static void
u_on_rx_flush(void)
{
}

static void
u_on_rx_packet(void *context, size_t length, nw_packet_reader reader)
{
	uint8_t frame[ANNIBALE_NET_FRAME_MAX];

	if (length <= sizeof(frame) && reader(context, 0, frame, length) == 0) {
		annibale_net_input(frame, length);
	}
}

static void
u_on_link_update(const struct nw_wifi_status *status)
{
	annibale_net_link_state(status != NULL && status->state >= NW_STA_UP);
}

static void
u_on_rx_packet_ex(void *context, size_t length, nw_packet_reader reader, __unused uint32_t csum_flags)
{
	u_on_rx_packet(context, length, reader);
}

/* Copy the mbuf chain into a single low-level buffer whose lifetime the module
 * owns until it calls release on its wireless worker. */
static int
u_buf_reader(void *context, size_t offset, void *destination, size_t length)
{
	const uint8_t *base = context;

	memcpy(destination, base + offset, length);
	return 0;
}

static void
u_buf_release(void *context)
{
	uint8_t *base = (uint8_t *)context - 16;

	kfree_data(base, *(size_t *)base);
}

static bool
u_link_transmit(mbuf_t packet, size_t length)
{
	size_t total = (length + 15) & ~15u;
	uint8_t *buf, *frame;
	int wake = 0;

	if (length == 0 || length > ANNIBALE_NET_FRAME_MAX) {
		return false;
	}
	buf = kalloc_data(total + 16, Z_WAITOK | Z_ZERO);
	if (buf == NULL) {
		return false;
	}
	*(size_t *)buf = total + 16;
	frame = buf + 16;
	if (mbuf_copydata(packet, 0, length, frame) != 0) {
		kfree_data(buf, total + 16);
		return false;
	}
	if (nw_wifi_tx_packet_ex(frame, length, u_buf_reader, u_buf_release, 0, &wake) != 0) {
		kfree_data(buf, total + 16);
		return false;
	}
	return true;
}

static struct annibale_net_link u_net_link = {
	.name = "UniXNU Ath12kWifi (PEACH)",
	.wireless = true,
	.up = false,
	.transmit = u_link_transmit,
	.poll = NULL,
};

static const struct nw_wifi_events u_events = {
	u_on_scan_done, u_on_connect_done, u_on_link_lost,
	u_on_rx, u_on_rx_flush, u_on_rx_packet, u_on_link_update, u_on_rx_packet_ex,
};

static int
u_ops_power(bool on)
{
	nw_wifi_power(on ? 1 : 0);
	for (unsigned i = 0; i < 20; i++) {
		u_sleep_ms(10);
	}
	return 0;
}

static int
u_ops_scan(const struct annibale_sta_scan *what)
{
	uint32_t mhz[64];
	size_t count = 0;

	if (what->frequency_count > 64) {
		return EINVAL;
	}
	for (unsigned i = 0; i < what->frequency_count; i++) {
		mhz[count++] = what->frequencies[i];
	}
	u_scan_done = 0;
	if (nw_wifi_scan_frequencies(what->ssid_length ? what->ssid : NULL,
	    what->ssid_length, count ? mhz : NULL, count) != 0) {
		printf("unixnu-wifi (4): ops scan request rejected\n");
		return EIO;
	}
	for (unsigned i = 0; i < 1500 && !u_scan_done; i++) {
		u_sleep_ms(10);
	}
	printf("unixnu-wifi (6): ops scan %s (bss %d)\n",
	    u_scan_done ? "done" : "timeout", nw_wifi_bss_count());
	if (u_autoscan && u_scan_done) {
		int n = nw_wifi_bss_count();

		for (int i = 0; i < n; i++) {
			struct nw_bss_info info;
			size_t rsn_len = 0;

			if (nw_wifi_bss_get(i, &info) != 0) {
				continue;
			}
			const uint8_t *rsn = u_find_ie(info.ie, info.ie_len,
			    48, &rsn_len);
			printf("unixnu-wifi (6): bss %d len=%u freq=%u rssi=%d rsn=%u(%d)\n",
			    i, info.ssid_len, info.freq_mhz,
			    info.signal_dbm, (unsigned)rsn_len,
			    rsn != NULL ? u_rsn_check(rsn) : -1);
		}
	}
	return u_scan_done ? 0 : ETIMEDOUT;
}

static void
u_ops_heard(void (*each)(const struct annibale_sta_bss *bss, void *context), void *context)
{
	int n = nw_wifi_bss_count();

	for (int i = 0; i < n; i++) {
		struct nw_bss_info info;
		struct annibale_sta_bss bss;

		if (nw_wifi_bss_get(i, &info) != 0) {
			continue;
		}
		bzero(&bss, sizeof(bss));
		memcpy(bss.bssid, info.bssid, sizeof(bss.bssid));
		bss.ssid_length = info.ssid_len > sizeof(bss.ssid) ? sizeof(bss.ssid) : info.ssid_len;
		memcpy(bss.ssid, info.ssid, bss.ssid_length);
		bss.frequency = (uint16_t)info.freq_mhz;
		bss.rssi = info.signal_dbm;
		bss.beacon_interval = info.beacon_int;
		bss.capability = info.caps;
		bss.age_ms = info.age_ms;
		bss.elements_length = info.ie_len > sizeof(bss.elements) ? sizeof(bss.elements) : info.ie_len;
		memcpy(bss.elements, info.ie, bss.elements_length);
		each(&bss, context);
	}
}

static int
u_ops_join(const struct annibale_sta_join *what)
{
	const char *pass = NULL;
	size_t plen = 0;
	char pmk_hex[65];

	if (what->security == ANNIBALE_STA_WPA2_PSK) {
		uint8_t pmk[32];

		if (what->passphrase_length) {
			nwk_nw_pbkdf2_sha1((const char *)what->passphrase,
			    what->passphrase_length, what->ssid, what->ssid_length, 4096,
			    pmk, sizeof(pmk));
		} else {
			memcpy(pmk, what->pmk, sizeof(pmk));
		}
		static const char hex[] = "0123456789abcdef";

		for (unsigned i = 0; i < sizeof(pmk); i++) {
			pmk_hex[2 * i] = hex[pmk[i] >> 4];
			pmk_hex[2 * i + 1] = hex[pmk[i] & 15];
		}
		pmk_hex[64] = '\0';
		bzero(pmk, sizeof(pmk));
		pass = pmk_hex;
		plen = 64;
	}
	u_connect_done = 0;
	u_connect_result = -1;
	if (nw_wifi_connect(what->ssid, what->ssid_length, what->bssid, pass, plen) != 0) {
		printf("unixnu-wifi (4): ops join request rejected\n");
		return EIO;
	}
	printf("unixnu-wifi (6): ops join requested (security %d)\n",
	    what->security);
	for (unsigned i = 0; i < 3000 && !u_connect_done; i++) {
		u_sleep_ms(10);
	}
	if (!u_connect_done) {
		return ETIMEDOUT;
	}
	printf("unixnu-wifi (6): ops join result %d\n", u_connect_result);
	return u_connect_result == 0 ? 0 : EIO;
}

/* ---- in-kernel control client / minimal WPA2-PSK supplicant ----
 * The Ath12kWifi mainline runtime delegates scan/join to a userspace control
 * client. This station has none: it owns one control session and turns the
 * mainline requests into cfg80211 control requests, then completes the WPA2
 * four-way handshake with the component's pure-C crypto primitives. */
#define U_C_MAGIC 0x3143574eu
#define U_C_VERSION 1u
#define U_C_HEADER_SIZE 40u
enum { U_C_KIND_REQUEST = 1, U_C_KIND_REPLY = 2, U_C_KIND_EVENT = 3 };
enum {
	U_C_OK = 0, U_C_INVALID, U_C_BUSY, U_C_NOT_READY, U_C_AUTH_FAILED,
	U_C_TIMED_OUT, U_C_UNSUPPORTED, U_C_NO_MEMORY, U_C_NOT_FOUND,
	U_C_DRIVER_FAILED, U_C_STALE,
};
enum {
	U_C_INFO = 1, U_C_SCAN, U_C_GET_BSS, U_C_AUTHENTICATE, U_C_ASSOCIATE,
	U_C_DEAUTHENTICATE, U_C_SET_KEY, U_C_SET_PORT, U_C_TX_EAPOL,
	U_C_SET_OPERSTATE, U_C_GET_CHANNELS, U_C_REPORT_RESULT, U_C_SEND_MGMT,
	U_C_COMMAND_MAX,
	U_C_READY = 0x100, U_C_SCAN_STARTED, U_C_SCAN_DONE, U_C_AUTH_FRAME,
	U_C_ASSOC_RESULT, U_C_DISCONNECTED, U_C_RX_EAPOL, U_C_EAPOL_STATUS,
	U_C_JOIN_REQUEST, U_C_DISCONNECT_REQUEST, U_C_POWER_REQUEST,
	U_C_SCAN_REQUEST, U_C_AUTH_TIMEOUT, U_C_ASSOC_TIMEOUT,
	U_C_WIRELESS_EVENT,
};
enum {
	U_C_ATTR_IFNAME = 1, U_C_ATTR_MAC, U_C_ATTR_BSSID, U_C_ATTR_SSID,
	U_C_ATTR_FREQUENCY, U_C_ATTR_IE, U_C_ATTR_AUTH_TYPE, U_C_ATTR_REASON,
	U_C_ATTR_CIPHER, U_C_ATTR_KEY_INDEX, U_C_ATTR_KEY_FLAGS, U_C_ATTR_KEY,
	U_C_ATTR_KEY_SEQUENCE, U_C_ATTR_AUTHORIZED, U_C_ATTR_EAPOL,
	U_C_ATTR_NO_ENCRYPT, U_C_ATTR_COOKIE, U_C_ATTR_STATUS_CODE,
	U_C_ATTR_SCAN_SSIDS, U_C_ATTR_SCAN_FREQUENCIES, U_C_ATTR_BSS_INDEX,
	U_C_ATTR_SIGNAL, U_C_ATTR_CAPABILITY, U_C_ATTR_BEACON_INTERVAL,
	U_C_ATTR_AGE, U_C_ATTR_FRAME, U_C_ATTR_CIPHERS, U_C_ATTR_FEATURES,
	U_C_ATTR_MAX_SCAN_SSIDS, U_C_ATTR_MAX_SCAN_IE, U_C_ATTR_CHANNELS,
	U_C_ATTR_OPERSTATE, U_C_ATTR_PASSWORD, U_C_ATTR_PAIRWISE_CIPHER,
	U_C_ATTR_GROUP_CIPHER, U_C_ATTR_AKM, U_C_ATTR_MFP,
	U_C_ATTR_PREVIOUS_BSSID, U_C_ATTR_LOCAL_ONLY, U_C_ATTR_ETHERTYPE,
	U_C_ATTR_ACKED, U_C_ATTR_REQUEST_IE, U_C_ATTR_NO_ACK, U_C_ATTR_WAIT,
	U_C_ATTR_NO_CCK, U_C_ATTR_AUTH_DATA, U_C_ATTR_WPA_VERSIONS,
};
struct u_ctrl_header {
	uint32_t magic;
	uint16_t version, kind, operation, reserved;
	uint32_t sequence, length;
	int32_t status;
	uint64_t session, generation;
};
struct u_ctrl_builder {
	uint8_t *bytes;
	size_t length, capacity;
	uint64_t attributes;
};
struct u_ctrl_view {
	struct u_ctrl_header header;
	const uint8_t *bytes;
	uint64_t attributes;
};
_Static_assert(sizeof(struct u_ctrl_header) == U_C_HEADER_SIZE, "control header");
extern int nw_wifi_control_attach(uint64_t *session);
extern int nw_wifi_control_receive(uint64_t session, size_t length,
    int (*reader)(void *, void *, size_t), void *context);
extern int nwk_nw_control_begin(void *builder, void *buffer, size_t capacity,
    unsigned kind, unsigned operation, uint32_t sequence, uint64_t session,
    uint64_t generation, int status);
extern int nwk_nw_control_put(void *builder, unsigned attribute,
    const void *bytes, size_t length);
extern int nwk_nw_control_put_u32(void *builder, unsigned attribute,
    uint32_t value);
extern int nwk_nw_control_decode(const void *bytes, size_t length, void *view);
extern const void *nwk_nw_control_get(const void *view, unsigned attribute,
    size_t *length);
extern int nwk_nw_control_get_u32(const void *view, unsigned attribute,
    uint32_t *value);
extern void nwk_nw_sha1(const uint8_t *data, size_t len, uint8_t out[20]);
extern void nwk_nw_hmac_sha1(const uint8_t *key, size_t klen,
    const uint8_t *data, size_t len, uint8_t out[20]);
extern void nwk_nw_pbkdf2_sha1(const char *pass, size_t plen,
    const uint8_t *salt, size_t slen, unsigned iterations, uint8_t *out,
    size_t olen);
extern void nwk_nw_prf(const uint8_t *key, size_t klen, const char *label,
    const uint8_t *data, size_t dlen, uint8_t *out, size_t bits);
extern int nwk_nw_aes_unwrap(const uint8_t *kek, const uint8_t *in, size_t len,
    uint8_t *out);

enum { SUPP_IDLE, SUPP_AUTH, SUPP_ASSOC, SUPP_OPEN_PORT, SUPP_KEYS,
       SUPP_M4, SUPP_CONNECTED };
struct u_eapol_key {
	uint8_t ver, type, len[2];
	uint8_t desc;
	uint8_t info[2];
	uint8_t keylen[2];
	uint8_t replay[8];
	uint8_t nonce[32];
	uint8_t iv[16];
	uint8_t rsc[8];
	uint8_t id[8];
	uint8_t mic[16];
	uint8_t datalen[2];
	uint8_t data[];
} __attribute__((packed));

static struct {
	int state, secure, ptk_ready, have_replay, hs_stage, m4_sent;
	int gtk_len, gtk_idx, keys_installed;
	uint8_t ap_bssid[6], ssid[32], ssid_len;
	uint32_t freq;
	uint8_t pmk[32], ptk[48], anonce[32], snonce[32], gtk[16];
	uint64_t replay, gen, started_ms, m4_at;
} u_supp;
static uint64_t u_ctrl_session, u_ctrl_gen = 1;
static uint32_t u_ctrl_seq;
static int u_ctrl_attached;
static int u_scan_pending;
static uint8_t u_txbuf[1024];

static uint64_t
u_ms(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ULL;
}

static uint16_t
u_le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static uint64_t
u_be64(const uint8_t *p)
{
	uint64_t v = 0;

	for (int i = 0; i < 8; i++) {
		v = (v << 8) | p[i];
	}
	return v;
}

static void
u_supp_reset(void)
{
	bzero(&u_supp, sizeof(u_supp));
	u_scan_pending = 0;
}

static int
u_ctrl_reader(void *context, void *destination, size_t length)
{
	const uint8_t *source = context;

	memcpy(destination, source, length);
	return 0;
}

static int
u_ctrl_begin(struct u_ctrl_builder *b, unsigned operation, uint64_t gen)
{
	uint64_t g = gen ? gen : (u_ctrl_gen ? u_ctrl_gen : 1);

	bzero(b, sizeof(*b));
	u_ctrl_seq++;
	if (u_ctrl_seq == 0) {
		u_ctrl_seq = 1;
	}
	return nwk_nw_control_begin(b, u_txbuf, sizeof(u_txbuf), U_C_KIND_REQUEST,
	    operation, u_ctrl_seq, u_ctrl_session, g, 0);
}

static int
u_ctrl_send(struct u_ctrl_builder *b)
{
	if (u_ctrl_session == 0 || b->length < U_C_HEADER_SIZE) {
		return -1;
	}
	return nw_wifi_control_receive(u_ctrl_session, b->length, u_ctrl_reader,
	    b->bytes);
}

static void
u_supp_report(unsigned status, uint32_t reason, uint64_t gen)
{
	struct u_ctrl_builder b;

	if (u_ctrl_begin(&b, U_C_REPORT_RESULT, gen) == 0) {
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_STATUS_CODE, status);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_REASON, reason);
		if (u_ctrl_send(&b) != 0) {
			printf("unixnu-wifi (4): supp report %u failed to queue\n",
			    status);
		}
	}
}

static void
u_supp_fail(unsigned status)
{
	uint64_t gen = u_supp.gen ? u_supp.gen : u_ctrl_gen;

	printf("unixnu-wifi (4): supp join failed status=%u (state %d)\n",
	    status, u_supp.state);
	u_supp_report(status, U_C_JOIN_REQUEST, gen);
	u_supp_reset();
}

static void
u_supp_send_eapol(const uint8_t *eapol, size_t length, uint64_t gen)
{
	struct u_ctrl_builder b;

	if (u_ctrl_begin(&b, U_C_TX_EAPOL, gen) != 0) {
		return;
	}
	(void)nwk_nw_control_put(&b, U_C_ATTR_BSSID, u_supp.ap_bssid, 6);
	(void)nwk_nw_control_put(&b, U_C_ATTR_EAPOL, eapol, length);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_ETHERTYPE, 0x888e);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_NO_ENCRYPT, 1);
	if (u_ctrl_send(&b) != 0) {
		printf("unixnu-wifi (4): supp EAPOL tx failed to queue\n");
	}
}

static void
u_supp_sign(struct u_eapol_key *k, size_t total)
{
	uint8_t h[20];

	bzero(k->mic, sizeof(k->mic));
	nwk_nw_hmac_sha1(u_supp.ptk, 16, (const uint8_t *)k, total, h);
	memcpy(k->mic, h, 16);
}

static void
u_supp_make_nonce(uint8_t out[32])
{
	static uint64_t counter;
	uint8_t in[64], h[20];
	uint64_t now = u_ms();

	counter++;
	bzero(in, sizeof(in));
	memcpy(in, &now, sizeof(now));
	memcpy(in + 8, &counter, sizeof(counter));
	memcpy(in + 16, u_supp.ap_bssid, 6);
	memcpy(in + 22, u_supp.anonce, 32);
	nwk_nw_sha1(in, 60, h);
	memcpy(out, h, 20);
	in[63] ^= 0x5a;
	nwk_nw_sha1(in, sizeof(in), h);
	memcpy(out + 20, h, 12);
}

static void
u_supp_derive_ptk(void)
{
	uint8_t data[76];
	const uint8_t *a = u_net_link.address, *b = u_supp.ap_bssid;
	const uint8_t *lo = memcmp(a, b, 6) < 0 ? a : b;
	const uint8_t *hi = lo == a ? b : a;
	const uint8_t *nl = memcmp(u_supp.anonce, u_supp.snonce, 32) < 0 ?
	    u_supp.anonce : u_supp.snonce;
	const uint8_t *nh = nl == u_supp.anonce ? u_supp.snonce : u_supp.anonce;

	memcpy(data, lo, 6);
	memcpy(data + 6, hi, 6);
	memcpy(data + 12, nl, 32);
	memcpy(data + 44, nh, 32);
	nwk_nw_prf(u_supp.pmk, 32, "Pairwise key expansion", data,
	    sizeof(data), u_supp.ptk, 384);
	u_supp.ptk_ready = 1;
}

static const uint8_t u_rsn_ie[] = {
	48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4,
	1, 0, 0x00, 0x0f, 0xac, 2, 0, 0,
};

static int
u_rsn_check(const uint8_t *e)
{
	const uint8_t oui[3] = { 0x00, 0x0f, 0xac };
	const uint8_t *p, *end;
	unsigned n;
	int ccmp = 0, psk = 0;

	if (e == NULL || e[1] < 2) {
		return -1;
	}
	p = e + 2;
	end = p + e[1];
	p += 2;
	if (end - p < 4) {
		return -1;
	}
	p += 4;
	if (end - p < 2) {
		return -1;
	}
	n = u_le16(p);
	p += 2;
	for (unsigned i = 0; i < n; i++) {
		if (end - p < 4) {
			return -1;
		}
		if (memcmp(p, oui, 3) == 0 && p[3] == 4) {
			ccmp = 1;
		}
		p += 4;
	}
	if (end - p < 2) {
		return -1;
	}
	n = u_le16(p);
	p += 2;
	for (unsigned i = 0; i < n; i++) {
		if (end - p < 4) {
			return -1;
		}
		if (memcmp(p, oui, 3) == 0 && p[3] == 2) {
			psk = 1;
		}
		p += 4;
	}
	if (end - p >= 2 && (u_le16(p) & 0x0040)) {
		return -2;
	}
	return (ccmp && psk) ? 0 : -2;
}

static const uint8_t *
u_find_ie(const uint8_t *ies, size_t length, uint8_t id, size_t *out_len)
{
	size_t at = 0;

	while (at + 2 <= length) {
		uint8_t eid = ies[at], elen = ies[at + 1];

		if (at + 2 + elen > length) {
			break;
		}
		if (eid == id) {
			if (out_len != NULL) {
				*out_len = elen;
			}
			return ies + at;
		}
		at += 2 + elen;
	}
	return NULL;
}

static int
u_supp_find_bss(const uint8_t *ssid, size_t ssid_len,
    const uint8_t *bssid, int have_bssid, struct nw_bss_info *out)
{
	struct nw_bss_info info;
	int n = nw_wifi_bss_count(), found = 0;

	bzero(out, sizeof(*out));
	for (int i = 0; i < n; i++) {
		if (nw_wifi_bss_get(i, &info) != 0) {
			continue;
		}
		if (info.ssid_len != ssid_len ||
		    memcmp(info.ssid, ssid, ssid_len) != 0) {
			continue;
		}
		if (have_bssid && memcmp(info.bssid, bssid, 6) != 0) {
			continue;
		}
		if (!found || info.signal_dbm > out->signal_dbm) {
			*out = info;
			found = 1;
		}
	}
	return found;
}

static void
u_supp_handle_eapol(const uint8_t *data, size_t length, uint64_t gen)
{
	const struct u_eapol_key *k;
	unsigned info, dlen, total;
	uint8_t buf[512], plain[400], h[20];

	if (u_supp.state != SUPP_KEYS && u_supp.state != SUPP_M4) {
		return;
	}
	if (length >= 18 && data[12] == 0x88 && data[13] == 0x8e &&
	    (data[14] == 1 || data[14] == 2) && data[15] == 3) {
		data += 14;
		length -= 14;
	}
	if (length < sizeof(struct u_eapol_key)) {
		return;
	}
	k = (const void *)data;
	if (k->type != 3 || (k->desc != 2 && k->desc != 254)) {
		return;
	}
	info = (unsigned)k->info[0] << 8 | k->info[1];
	dlen = (unsigned)k->datalen[0] << 8 | k->datalen[1];
	if (sizeof(struct u_eapol_key) + dlen > length || (info & 7) != 2) {
		return;
	}
	total = sizeof(struct u_eapol_key) + dlen;
	int pairwise = (info & 0x0008) != 0;
	int ack = (info & 0x0080) != 0;
	int mic = (info & 0x0100) != 0;

	if (pairwise && ack && !mic) {
		struct u_eapol_key *o = (void *)buf;

		if (u_supp.hs_stage >= 1 &&
		    memcmp(u_supp.anonce, k->nonce, 32) == 0 &&
		    u_supp.ptk_ready) {
			/* retransmitted message 1: same SNonce and PTK */
		} else {
			memcpy(u_supp.anonce, k->nonce, 32);
			u_supp_make_nonce(u_supp.snonce);
			u_supp_derive_ptk();
		}
		u_supp.replay = u_be64(k->replay);
		u_supp.have_replay = 1;
		u_supp.hs_stage = 1;
		bzero(buf, sizeof(struct u_eapol_key) + sizeof(u_rsn_ie));
		o->ver = 2;
		o->type = 3;
		o->desc = 2;
		unsigned body = sizeof(struct u_eapol_key) - 4 +
		    sizeof(u_rsn_ie);
		o->len[0] = body >> 8;
		o->len[1] = body;
		o->info[0] = 0x01;
		o->info[1] = 0x0a;
		memcpy(o->replay, k->replay, 8);
		memcpy(o->nonce, u_supp.snonce, 32);
		o->datalen[0] = 0;
		o->datalen[1] = sizeof(u_rsn_ie);
		memcpy(o->data, u_rsn_ie, sizeof(u_rsn_ie));
		u_supp_sign(o, sizeof(*o) + sizeof(u_rsn_ie));
		u_supp_send_eapol(buf, sizeof(*o) + sizeof(u_rsn_ie), gen);
		printf("unixnu-wifi (6): supp WPA2 message 2 sent\n");
		return;
	}
	if (!u_supp.ptk_ready || !mic || total > sizeof(buf)) {
		return;
	}
	memcpy(buf, data, total);
	struct u_eapol_key *c = (void *)buf;
	bzero(c->mic, 16);
	nwk_nw_hmac_sha1(u_supp.ptk, 16, buf, total, h);
	if (memcmp(h, k->mic, 16) != 0) {
		printf("unixnu-wifi (4): supp WPA2 MIC failed (wrong passphrase?)\n");
		u_supp_fail(U_C_AUTH_FAILED);
		return;
	}
	uint64_t replay = u_be64(k->replay);
	if (u_supp.have_replay && replay <= u_supp.replay &&
	    !(pairwise && u_supp.hs_stage == 1)) {
		return;
	}
	u_supp.replay = replay;
	const uint8_t *kd = k->data;
	unsigned pl = dlen;
	if (info & 0x1000) {
		if (dlen < 24 || dlen > sizeof(plain) + 8 ||
		    nwk_nw_aes_unwrap(u_supp.ptk + 16, k->data, dlen, plain) != 0) {
			printf("unixnu-wifi (4): supp WPA2 key data unwrap failed\n");
			return;
		}
		kd = plain;
		pl = dlen - 8;
	}
	const uint8_t *gtk = NULL;
	unsigned gtk_len = 0;
	int gtk_idx = 0;
	for (unsigned i = 0; i + 2 <= pl;) {
		uint8_t t = kd[i], l = kd[i + 1];

		if (i + 2 + l > pl) {
			break;
		}
		if (t == 0xdd && l >= 6 && memcmp(kd + i + 2, "\x00\x0f\xac", 3) == 0 &&
		    kd[i + 5] == 1) {
			gtk_idx = kd[i + 6] & 3;
			gtk = kd + i + 8;
			gtk_len = l - 6;
		}
		if (t == 0 && l == 0) {
			break;
		}
		i += 2 + l;
	}
	if (pairwise && ack) {
		struct u_eapol_key *o;

		if (memcmp(k->nonce, u_supp.anonce, 32) != 0) {
			printf("unixnu-wifi (4): supp WPA2 message 3 nonce changed\n");
			return;
		}
		bzero(buf, sizeof(struct u_eapol_key));
		o = (void *)buf;
		o->ver = 2;
		o->type = 3;
		o->desc = 2;
		unsigned body = sizeof(struct u_eapol_key) - 4;
		o->len[0] = body >> 8;
		o->len[1] = body;
		o->info[0] = 0x03;
		o->info[1] = 0x0a;
		memcpy(o->replay, k->replay, 8);
		u_supp_sign(o, sizeof(*o));
		u_supp_send_eapol(buf, sizeof(*o), gen);
		if (u_supp.m4_sent) {
			printf("unixnu-wifi (6): supp WPA2 message 4 sent again\n");
			return;
		}
		if (gtk != NULL && gtk_len >= 16) {
			u_supp.gtk_len = 16;
			u_supp.gtk_idx = gtk_idx;
			memcpy(u_supp.gtk, gtk, 16);
		} else {
			printf("unixnu-wifi (4): supp WPA2 message 3 had no GTK\n");
		}
		u_supp.m4_sent = 1;
		u_supp.hs_stage = 3;
		u_supp.m4_at = u_ms() + 300;
		u_supp.state = SUPP_M4;
		printf("unixnu-wifi (6): supp WPA2 message 4 sent\n");
	}
}

static void
u_supp_send_set_key(int pairwise, unsigned index, const uint8_t *key,
    size_t key_len, uint64_t gen)
{
	struct u_ctrl_builder b;
	unsigned flags = pairwise ? 1u : 2u;

	if (u_ctrl_begin(&b, U_C_SET_KEY, gen) != 0) {
		return;
	}
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_CIPHER, 0x000fac04);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_KEY_FLAGS, flags);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_KEY_INDEX, index);
	if (pairwise) {
		(void)nwk_nw_control_put(&b, U_C_ATTR_BSSID, u_supp.ap_bssid, 6);
	}
	(void)nwk_nw_control_put(&b, U_C_ATTR_KEY, key, key_len);
	if (u_ctrl_send(&b) != 0) {
		printf("unixnu-wifi (4): supp set_key failed to queue\n");
	}
}

static void
u_supp_install_keys(void)
{
	struct u_ctrl_builder b;
	uint64_t gen = u_supp.gen;

	printf("unixnu-wifi (6): supp installing keys (gtk %d)\n",
	    u_supp.gtk_len);
	u_supp_send_set_key(1, 0, u_supp.ptk + 32, 16, gen);
	if (u_supp.gtk_len >= 16) {
		u_supp_send_set_key(0, (unsigned)u_supp.gtk_idx, u_supp.gtk, 16,
		    gen);
	}
	if (u_ctrl_begin(&b, U_C_SET_PORT, gen) == 0) {
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_AUTHORIZED, 1);
		(void)u_ctrl_send(&b);
	}
	u_supp.keys_installed = 1;
	u_supp.state = SUPP_CONNECTED;
}

static void
u_supp_start_assoc(uint64_t gen)
{
	struct u_ctrl_builder b;
	uint32_t zero = 0;

	u_supp.state = SUPP_ASSOC;
	if (u_ctrl_begin(&b, U_C_ASSOCIATE, gen) != 0) {
		return;
	}
	(void)nwk_nw_control_put(&b, U_C_ATTR_BSSID, u_supp.ap_bssid, 6);
	(void)nwk_nw_control_put(&b, U_C_ATTR_SSID, u_supp.ssid,
	    u_supp.ssid_len);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_FREQUENCY, u_supp.freq);
	if (u_supp.secure) {
		(void)nwk_nw_control_put(&b, U_C_ATTR_IE, u_rsn_ie,
		    sizeof(u_rsn_ie));
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_PAIRWISE_CIPHER,
		    0x000fac04);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_GROUP_CIPHER,
		    0x000fac04);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_AKM, 0x000fac02);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_WPA_VERSIONS, 2);
	} else {
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_PAIRWISE_CIPHER, 0);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_GROUP_CIPHER, 0);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_AKM, 0);
		(void)nwk_nw_control_put_u32(&b, U_C_ATTR_WPA_VERSIONS, 0);
	}
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_MFP, zero);
	if (u_ctrl_send(&b) != 0) {
		u_supp_fail(U_C_DRIVER_FAILED);
	}
}

static void
u_supp_handle_join(const struct u_ctrl_view *view)
{
	size_t ssid_len = 0, pass_len = 0, bssid_len = 0;
	const uint8_t *ssid = nwk_nw_control_get(view, U_C_ATTR_SSID,
	    &ssid_len);
	const uint8_t *pass = nwk_nw_control_get(view, U_C_ATTR_PASSWORD,
	    &pass_len);
	const uint8_t *bssid = nwk_nw_control_get(view, U_C_ATTR_BSSID,
	    &bssid_len);
	uint32_t freq = 0;
	struct nw_bss_info bss;
	size_t ie_len = 0;
	const uint8_t *rsn;
	int have_bssid = bssid != NULL && bssid_len == 6 &&
	    (bssid[0] | bssid[1] | bssid[2] | bssid[3] | bssid[4] | bssid[5]);
	int rsn_status;
	uint64_t gen = view->header.generation;

	(void)nwk_nw_control_get_u32(view, U_C_ATTR_FREQUENCY, &freq);
	u_supp_reset();
	if (ssid == NULL || ssid_len == 0 || ssid_len > 32 ||
	    pass_len > 64 || (pass != NULL && pass_len != 0 && pass_len < 8)) {
		u_supp.gen = gen;
		u_supp_report(U_C_INVALID, U_C_JOIN_REQUEST, gen);
		return;
	}
	if (!u_supp_find_bss(ssid, ssid_len, bssid, have_bssid, &bss)) {
		printf("unixnu-wifi (4): supp join: network not in scan list (%u bytes, %u MHz)\n",
		    (unsigned)ssid_len, freq);
		u_supp.gen = gen;
		u_supp_report(U_C_NOT_FOUND, U_C_JOIN_REQUEST, gen);
		return;
	}
	memcpy(u_supp.ap_bssid, bss.bssid, 6);
	memcpy(u_supp.ssid, ssid, ssid_len);
	u_supp.ssid_len = (uint8_t)ssid_len;
	u_supp.freq = bss.freq_mhz;
	u_supp.gen = gen;
	u_supp.started_ms = u_ms();
	rsn = u_find_ie(bss.ie, bss.ie_len, 48, &ie_len);
	rsn_status = rsn != NULL ? u_rsn_check(rsn) : -1;
	if (rsn != NULL && rsn_status != 0) {
		printf("unixnu-wifi (4): supp join: unsupported RSN (%u bytes, %d)\n",
		    (unsigned)ie_len, rsn_status);
		u_supp_report(U_C_UNSUPPORTED, U_C_JOIN_REQUEST, gen);
		u_supp_reset();
		return;
	}
	if (pass != NULL && pass_len > 0) {
		if (rsn == NULL) {
			printf("unixnu-wifi (4): supp join: passphrase for an open network\n");
			u_supp_report(U_C_UNSUPPORTED, U_C_JOIN_REQUEST, gen);
			u_supp_reset();
			return;
		}
		u_supp.secure = 1;
		if (pass_len == 64) {
			int ok = 1;

			for (unsigned i = 0; i < 32; i++) {
				unsigned hi = pass[2 * i], lo = pass[2 * i + 1];

				hi = hi >= '0' && hi <= '9' ? hi - '0' :
				    (hi | 32) - 'a' + 10;
				lo = lo >= '0' && lo <= '9' ? lo - '0' :
				    (lo | 32) - 'a' + 10;
				if (hi > 15 || lo > 15) {
					ok = 0;
					break;
				}
				u_supp.pmk[i] = (uint8_t)(hi << 4 | lo);
			}
			if (!ok) {
				u_supp_fail(U_C_AUTH_FAILED);
				return;
			}
		} else if (pass_len == 32) {
			memcpy(u_supp.pmk, pass, 32);
		} else {
			nwk_nw_pbkdf2_sha1((const char *)pass, pass_len, ssid,
			    ssid_len, 4096, u_supp.pmk, sizeof(u_supp.pmk));
		}
	} else if (rsn != NULL) {
		printf("unixnu-wifi (4): supp join: secure network without a key\n");
		u_supp_report(U_C_AUTH_FAILED, U_C_JOIN_REQUEST, gen);
		u_supp_reset();
		return;
	} else {
		u_supp.secure = 0;
	}
	u_supp.state = SUPP_AUTH;
	printf("unixnu-wifi (6): supp join auth start (%u bytes, %u MHz, secure %d)\n",
	    (unsigned)ssid_len, (unsigned)u_supp.freq, u_supp.secure);
	struct u_ctrl_builder b;
	if (u_ctrl_begin(&b, U_C_AUTHENTICATE, gen) != 0) {
		return;
	}
	(void)nwk_nw_control_put(&b, U_C_ATTR_BSSID, u_supp.ap_bssid, 6);
	(void)nwk_nw_control_put(&b, U_C_ATTR_SSID, u_supp.ssid,
	    u_supp.ssid_len);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_FREQUENCY, u_supp.freq);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_AUTH_TYPE, 0);
	(void)nwk_nw_control_put_u32(&b, U_C_ATTR_LOCAL_ONLY, 0);
	if (u_ctrl_send(&b) != 0) {
		u_supp_fail(U_C_DRIVER_FAILED);
	}
}

static void
u_supp_handle_scan_req(const struct u_ctrl_view *view)
{
	struct u_ctrl_builder b;
	size_t ssid_len = 0, freq_len = 0;
	const uint8_t *ssid = nwk_nw_control_get(view, U_C_ATTR_SSID,
	    &ssid_len);
	const uint8_t *freqs = nwk_nw_control_get(view,
	    U_C_ATTR_SCAN_FREQUENCIES, &freq_len);
	uint8_t records[33];
	uint64_t gen = view->header.generation;

	bzero(records, sizeof(records));
	if (ssid != NULL && ssid_len > 0 && ssid_len <= 32) {
		records[0] = (uint8_t)ssid_len;
		memcpy(records + 1, ssid, ssid_len);
	}
	if (u_ctrl_begin(&b, U_C_SCAN, gen) != 0) {
		return;
	}
	(void)nwk_nw_control_put(&b, U_C_ATTR_SCAN_SSIDS, records,
	    sizeof(records));
	if (freqs != NULL && freq_len > 0 && (freq_len & 3) == 0 &&
	    freq_len <= 256 * 4) {
		(void)nwk_nw_control_put(&b, U_C_ATTR_SCAN_FREQUENCIES, freqs,
		    freq_len);
	}
	u_scan_pending = 1;
	printf("unixnu-wifi (6): supp scan request (ssid %u bytes, freqs %u)\n",
	    (unsigned)ssid_len, (unsigned)(freq_len / 4));
	if (u_ctrl_send(&b) != 0) {
		u_supp_report(U_C_BUSY, U_C_SCAN_REQUEST, gen);
		u_scan_pending = 0;
	}
}

static void
u_supp_handle_event(const struct u_ctrl_view *view)
{
	unsigned op = view->header.operation;
	uint32_t value;
	size_t length;
	const uint8_t *bytes;

	switch (op) {
	case U_C_SCAN_REQUEST:
		u_supp_handle_scan_req(view);
		break;
	case U_C_SCAN_DONE:
		printf("unixnu-wifi (6): supp scan done (status %d)\n",
		    view->header.status);
		u_scan_pending = 0;
		break;
	case U_C_JOIN_REQUEST:
		u_supp_handle_join(view);
		break;
	case U_C_DISCONNECT_REQUEST:
		u_supp_reset();
		break;
	case U_C_POWER_REQUEST:
		if (!nwk_nw_control_get_u32(view, U_C_ATTR_OPERSTATE, &value) &&
		    !value) {
			u_supp_reset();
		}
		break;
	case U_C_AUTH_FRAME:
		if (u_supp.state != SUPP_AUTH) {
			break;
		}
		bytes = nwk_nw_control_get(view, U_C_ATTR_FRAME, &length);
		if (bytes != NULL && length >= 30) {
			uint16_t seq = u_le16(bytes + 26);
			uint16_t status = u_le16(bytes + 28);

			if (seq == 2) {
				if (status != 0) {
					printf("unixnu-wifi (4): supp auth refused %u\n",
					    status);
					u_supp_fail(U_C_AUTH_FAILED);
				} else {
					u_supp_start_assoc(view->header.generation);
				}
			}
		}
		break;
	case U_C_ASSOC_RESULT:
		if (u_supp.state != SUPP_ASSOC) {
			break;
		}
		if (nwk_nw_control_get_u32(view, U_C_ATTR_STATUS_CODE, &value) ||
		    value != 0) {
			printf("unixnu-wifi (4): supp assoc refused %u\n", value);
			u_supp_fail(U_C_AUTH_FAILED);
			break;
		}
		if (u_supp.secure) {
			u_supp.state = SUPP_KEYS;
			u_supp.hs_stage = 0;
			u_supp.ptk_ready = 0;
			u_supp.started_ms = u_ms();
			printf("unixnu-wifi (6): supp associated, waiting for WPA2 handshake\n");
		} else {
			struct u_ctrl_builder b;

			u_supp.state = SUPP_OPEN_PORT;
			if (u_ctrl_begin(&b, U_C_SET_PORT,
			    view->header.generation) == 0) {
				(void)nwk_nw_control_put_u32(&b,
				    U_C_ATTR_AUTHORIZED, 1);
				(void)u_ctrl_send(&b);
			}
			u_supp.state = SUPP_CONNECTED;
			printf("unixnu-wifi (6): supp open network associated\n");
		}
		break;
	case U_C_RX_EAPOL:
		bytes = nwk_nw_control_get(view, U_C_ATTR_EAPOL, &length);
		if (bytes != NULL) {
			u_supp_handle_eapol(bytes, length,
			    view->header.generation);
		}
		break;
	case U_C_EAPOL_STATUS:
		if (!nwk_nw_control_get_u32(view, U_C_ATTR_ACKED, &value)) {
			printf("unixnu-wifi (6): supp EAPOL status acked=%u\n",
			    value);
		}
		break;
	case U_C_AUTH_TIMEOUT:
	case U_C_ASSOC_TIMEOUT:
		if (u_supp.state == SUPP_AUTH || u_supp.state == SUPP_ASSOC) {
			u_supp_fail(U_C_TIMED_OUT);
		}
		break;
	case U_C_DISCONNECTED:
		u_supp_reset();
		break;
	default:
		break;
	}
}

static void
u_supp_handle_reply(const struct u_ctrl_view *view)
{
	unsigned op = view->header.operation;

	if (view->header.status == U_C_OK) {
		if (op == U_C_SCAN) {
			printf("unixnu-wifi (6): supp scan accepted\n");
		} else if (op == U_C_AUTHENTICATE) {
			printf("unixnu-wifi (6): supp auth request accepted\n");
		} else if (op == U_C_ASSOCIATE) {
			printf("unixnu-wifi (6): supp assoc request accepted\n");
		}
		return;
	}
	printf("unixnu-wifi (4): supp request op=%u status=%d\n", op,
	    view->header.status);
	if (op == U_C_SCAN && u_scan_pending) {
		u_supp_report((unsigned)view->header.status, U_C_SCAN_REQUEST,
		    view->header.generation);
		u_scan_pending = 0;
	} else if (op == U_C_AUTHENTICATE || op == U_C_ASSOCIATE ||
	    op == U_C_SET_KEY || op == U_C_SET_PORT ||
	    op == U_C_TX_EAPOL) {
		if (u_supp.state != SUPP_IDLE && u_supp.state != SUPP_CONNECTED) {
			u_supp_fail((unsigned)view->header.status);
		}
	}
}

int
unixnu_wifi_control_send(void *context, uint64_t session, const void *bytes,
    size_t length)
{
	struct u_ctrl_view view;

	(void)context;
	if (bytes == NULL || length < U_C_HEADER_SIZE ||
	    nwk_nw_control_decode(bytes, length, &view) != 0) {
		return 0;
	}
	if (session != u_ctrl_session) {
		return 0;
	}
	if (view.header.generation != 0) {
		u_ctrl_gen = view.header.generation;
	}
	if (view.header.kind == U_C_KIND_EVENT) {
		u_supp_handle_event(&view);
	} else if (view.header.kind == U_C_KIND_REPLY) {
		u_supp_handle_reply(&view);
	}
	return 0;
}

static void
u_supp_tick(void)
{
	if (!u_ctrl_attached) {
		return;
	}
	if (u_ctrl_session == 0) {
		return;
	}
	uint64_t now = u_ms();

	if (u_supp.state == SUPP_M4 && !u_supp.keys_installed &&
	    now >= u_supp.m4_at) {
		u_supp_install_keys();
	}
	if ((u_supp.state == SUPP_AUTH || u_supp.state == SUPP_ASSOC ||
	    u_supp.state == SUPP_KEYS || u_supp.state == SUPP_M4) &&
	    now - u_supp.started_ms > 15000) {
		u_supp_fail(U_C_TIMED_OUT);
	}
}

static void
unixnu_wifi_control_start(void)
{
	struct u_ctrl_builder b;
	int err;

	if (u_ctrl_attached) {
		return;
	}
	u_ctrl_attached = 1;
	err = nw_wifi_control_attach(&u_ctrl_session);
	if (err != 0) {
		printf("unixnu-wifi (4): control attach failed: %d\n", err);
		u_ctrl_session = 0;
		u_ctrl_attached = 0;
		return;
	}
	if (u_ctrl_begin(&b, U_C_INFO, 1) == 0) {
		err = u_ctrl_send(&b);
		printf("unixnu-wifi (6): control session %llu attached (INFO %d)\n",
		    (unsigned long long)u_ctrl_session, err);
	}
}

static int
u_ops_leave(void)
{
	annibale_net_link_state(false);
	nw_wifi_disconnect();
	return 0;
}

static void
u_ops_state(struct annibale_sta_state *state)
{
	struct nw_wifi_status st;

	bzero(state, sizeof(*state));
	nw_wifi_status_get(&st);
	switch (st.state) {
	case NW_STA_OFF:
		state->phase = ANNIBALE_STA_OFF;
		break;
	case NW_STA_SCANNING:
		state->phase = ANNIBALE_STA_SCANNING;
		break;
	case NW_STA_AUTH:
	case NW_STA_ASSOC:
	case NW_STA_KEYS:
		state->phase = ANNIBALE_STA_JOINING;
		break;
	case NW_STA_UP:
		state->phase = ANNIBALE_STA_JOINED;
		break;
	default:
		state->phase = ANNIBALE_STA_IDLE;
		break;
	}
	if (st.state >= NW_STA_AUTH) {
		memcpy(state->bss.bssid, st.bssid, sizeof(state->bss.bssid));
		state->bss.ssid_length = st.ssid_len > sizeof(state->bss.ssid) ? sizeof(state->bss.ssid) : st.ssid_len;
		memcpy(state->bss.ssid, st.ssid, state->bss.ssid_length);
		state->bss.frequency = (uint16_t)st.freq_mhz;
		state->bss.rssi = st.signal_dbm;
	}
	state->tx_mbps = st.tx_rate_100kbps / 10000u;
	state->last_error = st.result;
}

static unsigned
u_ops_channels(struct annibale_sta_channel *channels, unsigned most)
{
	static const uint16_t freqs[] = {
		2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472,
		5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560,
		5580, 5600, 5620, 5640, 5660, 5680, 5700, 5745, 5765, 5785, 5805, 5825,
	};
	unsigned n = sizeof(freqs) / sizeof(freqs[0]);

	if (most < n) {
		n = most;
	}
	for (unsigned i = 0; i < n; i++) {
		channels[i].frequency = freqs[i];
		channels[i].flags = (freqs[i] >= 5180 && freqs[i] <= 5320) ? ANNIBALE_STA_CHANNEL_PASSIVE : 0;
	}
	return n;
}

static int
u_ops_powersave(__unused bool on)
{
	return 0;
}

static struct annibale_sta_ops u_sta_ops = {
	.power = u_ops_power,
	.scan = u_ops_scan,
	.heard = u_ops_heard,
	.join = u_ops_join,
	.leave = u_ops_leave,
	.state = u_ops_state,
	.channels = u_ops_channels,
	.powersave = u_ops_powersave,
	.address = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 },
};

void
unixnu_wifi_sta_attach(void)
{
	struct nw_wifi_status st;
	unsigned int autoscan = 0;
	unsigned int autoscan_freqs = 0;
	unsigned int autojoin_index = 0;
	unsigned int autojoin_open = 0;
	uint8_t mac[6];

	u_start_ms = u_ms();
	if (PE_parse_boot_argn("unixnu_wifi_autoscan", &autoscan,
	    sizeof(autoscan))) {
		u_autoscan = autoscan != 0;
	}
	if (PE_parse_boot_argn("unixnu_wifi_autoscan_freqs", &autoscan_freqs,
	    sizeof(autoscan_freqs))) {
		u_autoscan_freqs = autoscan_freqs != 0;
	}
	if (PE_parse_boot_argn("unixnu_wifi_autojoin", u_autojoin_ssid,
	    sizeof(u_autojoin_ssid))) {
		u_autojoin_ssid[sizeof(u_autojoin_ssid) - 1] = '\0';
	}
	(void)PE_parse_boot_argn("unixnu_wifi_autopass", u_autojoin_pass,
	    sizeof(u_autojoin_pass));
	u_autojoin_pass[sizeof(u_autojoin_pass) - 1] = '\0';
	if (PE_parse_boot_argn("unixnu_wifi_autojoin_index", &autojoin_index,
	    sizeof(autojoin_index)) && autojoin_index < 100) {
		u_autojoin_index = (int)autojoin_index;
	}
	if (PE_parse_boot_argn("unixnu_wifi_autojoin_open", &autojoin_open,
	    sizeof(autojoin_open))) {
		u_autojoin_open = autojoin_open != 0;
	}
	bzero(&st, sizeof(st));
	nw_wifi_status_get(&st);
	unixnu_wifi_board_mac(mac);
	memcpy(u_net_link.address, mac, sizeof(u_net_link.address));
	memcpy(u_sta_ops.address, mac, sizeof(u_sta_ops.address));
	if (st.mac[0] != 0 || st.mac[1] != 0 || st.mac[2] != 0 ||
	    st.mac[3] != 0 || st.mac[4] != 0 || st.mac[5] != 0) {
		memcpy(u_net_link.address, st.mac, sizeof(u_net_link.address));
		memcpy(u_sta_ops.address, st.mac, sizeof(u_sta_ops.address));
	}
	nw_wifi_set_events(&u_events);
	unixnu_wifi_control_start();
	if (!annibale_net_attach(&u_net_link)) {
		printf("unixnu-wifi: en0 already has a link; frames go nowhere\n");
	}
	annibale_sta_attach(&u_sta_ops);
	{
		static bool pump_started;
		thread_t thread;

		if (!pump_started &&
		    kernel_thread_start(u_pump_thread, NULL, &thread) == KERN_SUCCESS) {
			pump_started = true;
			thread_set_thread_name(thread, "unixnu-wifi-pump");
			thread_deallocate(thread);
		}
	}
}
