/*
 * Standard Linux MHI host for the PEACH (WCN7860) card on haotian.
 *
 * The Linux drivers/bus/mhi/host object (init/main/pm/boot) is built from the pinned Linux 7.0.14
 * source next to ath12k (tools/mk-ath12k.sh).  This file supplies only the platform side it asks
 * for -- a BAR0 read/write pair, a polled IRQ/tasklet pump, a small device/driver registry and the
 * QRTR endpoint on the IPCR channels -- so that the card is brought up with the same states, event
 * rings, channel contexts and command sequence as Mainline/UniXNU instead of the old hand-written
 * mhi_pcie_fw.c step 7/8 path.  Only PEACH uses this path; K90 keeps lx_os_rproc_boot().
 */
#include <linux/device.h>
#include <linux/err.h>
#include <linux/interrupt.h>
#include <linux/firmware.h>
#include <linux/mhi.h>
#include <linux/slab.h>
#include <linux/workqueue.h>

#include <lx_os.h>
#include <sys/systm.h>
#include "lx.h"
#include "lx_mhi.h"

void lx_os_delay_us(unsigned long us);

/* The same MHI controller config Mainline uses for WCN7860 (wifi7/mhi.c). */
extern const struct mhi_controller_config ath12k_wifi7_mhi_config_wcn7850;
extern int lx_os_qrtr_attach(int (*send)(const void *data, unsigned long length));
extern void lx_os_qrtr_input(const void *data, unsigned long length);

#define LX_MHI_MAX_DEV 128
#define LX_MHI_MAX_DRV 8
#define LX_MHI_MAX_IRQ 8
#define LX_MHI_MAX_TASK 32
#define LX_MHI_QRTR_BUFS 64

struct lx_irq_entry {
	unsigned int irq;
	irq_handler_t handler;
	irq_handler_t thread;
	void *data;
	bool enabled;
};

static struct {
	struct device ctrl_dev;
	void *bar;
	unsigned long bar_len;
	unsigned device_id;
	struct mhi_controller *c;
	bool registered;
	bool mission;
	bool failed;
	bool started;
	bool running;
	struct device *devs[LX_MHI_MAX_DEV];
	unsigned ndev;
	struct device_driver *drvs[LX_MHI_MAX_DRV];
	unsigned ndrv;
	struct lx_irq_entry irqs[LX_MHI_MAX_IRQ];
	struct tasklet_struct *tasks[LX_MHI_MAX_TASK];
	unsigned ntask;
	/* IPCR QRTR endpoint */
	struct mhi_device *qrtr_dev;
	bool qrtr_up;
	unsigned qrtr_buf_len;
	unsigned long rx_count, tx_count, tx_fail;
} mhi;

static const char *mhi_cb_name(enum mhi_callback cb)
{
	switch (cb) {
	case MHI_CB_SYS_ERROR: return "SYS_ERROR";
	case MHI_CB_BW_REQ: return "BW_REQ";
	case MHI_CB_EE_MISSION_MODE: return "EE_MISSION_MODE";
	case MHI_CB_EE_RDDM: return "EE_RDDM";
	case MHI_CB_FATAL_ERROR: return "FATAL_ERROR";
	default: return "other";
	}
}

static void lx_mhi_status_cb(struct mhi_controller *c, enum mhi_callback cb)
{
	(void)c;
	printf("lx-mhi: status %s\n", mhi_cb_name(cb));
	if (cb == MHI_CB_EE_MISSION_MODE) {
		mhi.mission = true;
	}
	if (cb == MHI_CB_SYS_ERROR || cb == MHI_CB_FATAL_ERROR || cb == MHI_CB_EE_RDDM) {
		mhi.failed = true;
	}
}

static int lx_mhi_read_reg(struct mhi_controller *c, void __iomem *addr, u32 *out)
{
	(void)c;
	*out = *(volatile u32 *)addr;
	return 0;
}

static void lx_mhi_write_reg(struct mhi_controller *c, void __iomem *addr, u32 val)
{
	(void)c;
	*(volatile u32 *)addr = val;
}

static int lx_mhi_runtime_get(struct mhi_controller *c) { (void)c; return 0; }
static void lx_mhi_runtime_put(struct mhi_controller *c) { (void)c; }

/* ---- tiny device/driver model: MHI only needs its bus, controller and IPCR device ---- */

static bool lx_match_bus(struct device *dev, struct device_driver *drv)
{
	if (!dev->bus || drv->bus != dev->bus) {
		return false;
	}
	if (!dev->bus->match) {
		return true;
	}
	return dev->bus->match(dev, drv) != 0;
}

static void lx_probe_one(struct device *dev)
{
	if (!dev->lx_registered || dev->driver || !dev->bus) {
		return;
	}
	for (unsigned i = 0; i < mhi.ndrv; i++) {
		struct device_driver *drv = mhi.drvs[i];
		if (!lx_match_bus(dev, drv)) {
			continue;
		}
		dev->driver = drv;
		if (dev->bus->probe) {
			int r = dev->bus->probe(dev);
			if (r) {
				printf("lx-mhi: probe %s failed: %d\n", drv->name ? drv->name : "?", r);
				dev->driver = NULL;
			}
		}
		return;
	}
}

int bus_register(const struct bus_type *bus)
{
	(void)bus;
	return 0;
}
void bus_unregister(const struct bus_type *bus) { (void)bus; }

int driver_register(struct device_driver *drv)
{
	if (!drv) {
		return -EINVAL;
	}
	for (unsigned i = 0; i < mhi.ndrv; i++) {
		if (mhi.drvs[i] == drv) {
			return -EEXIST;
		}
	}
	if (mhi.ndrv >= LX_MHI_MAX_DRV) {
		return -ENOMEM;
	}
	mhi.drvs[mhi.ndrv++] = drv;
	for (unsigned i = 0; i < mhi.ndev; i++) {
		lx_probe_one(mhi.devs[i]);
	}
	return 0;
}

void driver_unregister(struct device_driver *drv)
{
	for (unsigned i = 0; i < mhi.ndrv; i++) {
		if (mhi.drvs[i] == drv) {
			mhi.drvs[i] = mhi.drvs[--mhi.ndrv];
			return;
		}
	}
}

void lx_device_initialize(struct device *dev)
{
	dev->lx_refs = 1;
	dev->lx_registered = false;
	dev->driver = NULL;
	INIT_LIST_HEAD(&dev->lx_children);
	INIT_LIST_HEAD(&dev->lx_sibling);
	dev->lx_name[0] = '\0';
	dev->kobj.name = dev->lx_name;
}

struct device *lx_get_device(struct device *dev)
{
	if (dev && dev->lx_refs != ~0u) {
		dev->lx_refs++;
	}
	return dev;
}

void lx_put_device(struct device *dev)
{
	if (!dev || dev->lx_refs == 0) {
		return;
	}
	if (--dev->lx_refs == 0 && dev->release) {
		dev->release(dev);
	}
}

int lx_device_add(struct device *dev)
{
	if (!dev || dev->lx_registered) {
		return -EBUSY;
	}
	if (mhi.ndev >= LX_MHI_MAX_DEV) {
		return -ENOMEM;
	}
	mhi.devs[mhi.ndev++] = dev;
	dev->lx_registered = true;
	if (dev->parent) {
		list_add_tail(&dev->lx_sibling, &dev->parent->lx_children);
	}
	lx_probe_one(dev);
	return 0;
}

void lx_device_del(struct device *dev)
{
	if (!dev || !dev->lx_registered) {
		return;
	}
	if (dev->driver && dev->bus && dev->bus->remove) {
		dev->bus->remove(dev);
	}
	dev->driver = NULL;
	dev->lx_registered = false;
	if (!list_empty(&dev->lx_sibling)) {
		list_del_init(&dev->lx_sibling);
	}
	for (unsigned i = 0; i < mhi.ndev; i++) {
		if (mhi.devs[i] == dev) {
			mhi.devs[i] = mhi.devs[--mhi.ndev];
			break;
		}
	}
}

struct device *lx_find_mhi_device(const char *name)
{
	for (unsigned i = 0; i < mhi.ndev; i++) {
		struct device *dev = mhi.devs[i];
		if (dev->bus && dev->bus->name && !strcmp(dev->bus->name, "mhi")) {
			struct mhi_device *md = container_of(dev, struct mhi_device, dev);
			if (md->name && !strcmp(md->name, name)) {
				return dev;
			}
		}
	}
	return NULL;
}

int device_for_each_child(struct device *parent, void *data, int (*fn)(struct device *, void *))
{
	/* Only a handful exist; copy pointers because fn may unregister one. */
	struct device *snap[LX_MHI_MAX_DEV];
	unsigned n = 0;

	if (!parent) {
		return 0;
	}
	for (unsigned i = 0; i < mhi.ndev && n < LX_MHI_MAX_DEV; i++) {
		if (mhi.devs[i]->parent == parent) {
			snap[n++] = mhi.devs[i];
		}
	}
	for (unsigned i = 0; i < n; i++) {
		int r = fn(snap[i], data);
		if (r) {
			return r;
		}
	}
	return 0;
}

/* ---- polled IRQ / tasklet pump ---- */

int lkpi_request_irq(struct device *dev, unsigned int irq, irq_handler_t handler,
    irq_handler_t thread_handler, unsigned long flags, const char *name, void *arg)
{
	(void)dev; (void)flags; (void)name;
	for (unsigned i = 0; i < LX_MHI_MAX_IRQ; i++) {
		if (mhi.irqs[i].handler == NULL && mhi.irqs[i].thread == NULL) {
			mhi.irqs[i].irq = irq;
			mhi.irqs[i].handler = handler;
			mhi.irqs[i].thread = thread_handler;
			mhi.irqs[i].data = arg;
			mhi.irqs[i].enabled = false;    /* MHI enables in async_power_up */
			return 0;
		}
	}
	return -ENOMEM;
}

int lkpi_enable_irq(unsigned int irq)
{
	for (unsigned i = 0; i < LX_MHI_MAX_IRQ; i++) {
		if ((mhi.irqs[i].handler || mhi.irqs[i].thread) &&
		    (mhi.irqs[i].irq == irq || irq == (unsigned)-1)) {
			mhi.irqs[i].enabled = true;
		}
	}
	return 0;
}

void lkpi_disable_irq(unsigned int irq)
{
	for (unsigned i = 0; i < LX_MHI_MAX_IRQ; i++) {
		if (mhi.irqs[i].irq == irq) {
			mhi.irqs[i].enabled = false;
		}
	}
}

void lkpi_free_irq(unsigned int irq, void *arg)
{
	(void)arg;
	for (unsigned i = 0; i < LX_MHI_MAX_IRQ; i++) {
		if (mhi.irqs[i].irq == irq) {
			mhi.irqs[i].handler = NULL;
			mhi.irqs[i].thread = NULL;
			mhi.irqs[i].data = NULL;
			mhi.irqs[i].enabled = false;
		}
	}
}

void tasklet_init(struct tasklet_struct *t, void (*func)(unsigned long), unsigned long data)
{
	memset(t, 0, sizeof(*t));
	t->func = func;
	t->data = data;
}

static void lx_task_push(struct tasklet_struct *t)
{
	bool present = false;

	for (unsigned i = 0; i < mhi.ntask; i++) {
		if (mhi.tasks[i] == t) {
			present = true;
			break;
		}
	}
	if (!present && mhi.ntask < LX_MHI_MAX_TASK) {
		mhi.tasks[mhi.ntask++] = t;
	}
}

void tasklet_schedule(struct tasklet_struct *t)
{
	if (!t || !t->func) {
		return;
	}
	lx_os_lock();
	lx_task_push(t);
	lx_os_unlock();
}

void tasklet_kill(struct tasklet_struct *t)
{
	for (unsigned i = 0; i < mhi.ntask; i++) {
		if (mhi.tasks[i] == t) {
			mhi.tasks[i] = mhi.tasks[--mhi.ntask];
			break;
		}
	}
}

void tasklet_enable(struct tasklet_struct *t) { (void)t; }
void tasklet_disable(struct tasklet_struct *t) { (void)t; }
void tasklet_disable_nosync(struct tasklet_struct *t) { (void)t; }
int tasklet_trylock(struct tasklet_struct *t) { (void)t; return 1; }
void tasklet_unlock(struct tasklet_struct *t) { (void)t; }
void tasklet_unlock_wait(struct tasklet_struct *t) { (void)t; }

static void lx_mhi_run_tasks(void)
{
	for (;;) {
		struct tasklet_struct *t = NULL;

		lx_os_lock();
		if (mhi.ntask) {
			t = mhi.tasks[0];
			mhi.tasks[0] = mhi.tasks[--mhi.ntask];
		}
		lx_os_unlock();
		if (!t) {
			return;
		}
		t->func(t->data);
	}
}

static void lx_mhi_poll_irqs(void)
{
	for (unsigned i = 0; i < LX_MHI_MAX_IRQ; i++) {
		struct lx_irq_entry *e = &mhi.irqs[i];

		if (!e->enabled) {
			continue;
		}
		if (e->thread) {
			e->thread((int)e->irq, e->data);
		} else if (e->handler) {
			e->handler((int)e->irq, e->data);
		}
	}
}

static void lx_mhi_poll_thread(void *arg)
{
	(void)arg;
	while (mhi.running) {
		lx_mhi_poll_irqs();
		lx_mhi_run_tasks();
		lx_pause_ms(1);
	}
}

/* ---- QRTR endpoint on the MHI "IPCR" channel pair (as Mainline net/qrtr/mhi.c) ---- */

static int lx_mhi_qrtr_send(const void *data, unsigned long length);

static int lx_mhi_qrtr_probe(struct mhi_device *mhi_dev, const struct mhi_device_id *id)
{
	int ret;

	(void)id;
	printf("lx-mhi: IPCR probe, buffer %zu\n", mhi_dev->mhi_cntrl->buffer_len);
	ret = mhi_prepare_for_transfer(mhi_dev);
	if (ret) {
		printf("lx-mhi: mhi_prepare_for_transfer failed: %d\n", ret);
		return ret;
	}
	mhi.qrtr_dev = mhi_dev;
	mhi.qrtr_buf_len = (unsigned)mhi_dev->mhi_cntrl->buffer_len;
	mhi.qrtr_up = true;
	if (lx_os_qrtr_attach(lx_mhi_qrtr_send) != 0) {
		printf("lx-mhi: cannot attach QRTR link\n");
		mhi.qrtr_up = false;
		mhi.qrtr_dev = NULL;
		return -EIO;
	}
	for (unsigned i = 0; i < LX_MHI_QRTR_BUFS; i++) {
		dma_addr_t pa = 0;
		void *buf = dma_alloc_coherent(mhi_dev->mhi_cntrl->cntrl_dev,
		    mhi.qrtr_buf_len, &pa, GFP_KERNEL);
		if (!buf) {
			printf("lx-mhi: no DMA memory for QRTR buffer %u\n", i);
			break;
		}
		ret = mhi_queue_buf(mhi_dev, DMA_FROM_DEVICE, buf,
		    mhi.qrtr_buf_len, MHI_EOT);
		if (ret) {
			printf("lx-mhi: queue QRTR rx buffer %u failed: %d\n", i, ret);
			break;
		}
	}
	printf("lx-mhi: IPCR channels up; QRTR attached\n");
	return 0;
}

static void lx_mhi_qrtr_remove(struct mhi_device *mhi_dev)
{
	(void)mhi_dev;
	mhi.qrtr_up = false;
	mhi.qrtr_dev = NULL;
}

static void lx_mhi_qrtr_dl(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	int status = result->transaction_status;

	if (status == -ENOTCONN) {
		kmem_free(result->buf_addr, mhi.qrtr_buf_len);
		return;
	}
	if (status) {
		printf("lx-mhi: QRTR rx error %d\n", status);
	} else if (result->bytes_xferd) {
		mhi.rx_count++;
		lx_os_qrtr_input(result->buf_addr, result->bytes_xferd);
	}
	int ret = mhi_queue_buf(mhi_dev, DMA_FROM_DEVICE, result->buf_addr,
	    mhi_dev->mhi_cntrl->buffer_len, MHI_EOT);
	if (ret) {
		printf("lx-mhi: cannot recycle QRTR rx buffer: %d\n", ret);
	}
}

static void lx_mhi_qrtr_ul(struct mhi_device *mhi_dev, struct mhi_result *result)
{
	(void)mhi_dev;
	if (result->transaction_status && result->transaction_status != -ENOTCONN) {
		printf("lx-mhi: QRTR tx error %d\n", result->transaction_status);
	}
	kmem_free(result->buf_addr, mhi_dev->mhi_cntrl->buffer_len);
}

static int lx_mhi_qrtr_send(const void *data, unsigned long length)
{
	struct mhi_device *dev = mhi.qrtr_dev;
	dma_addr_t pa = 0;
	void *buf;
	int ret;

	if (!dev || !mhi.qrtr_up) {
		return -ENOTCONN;
	}
	if (length > mhi.qrtr_buf_len) {
		return -EMSGSIZE;
	}
	buf = dma_alloc_coherent(dev->mhi_cntrl->cntrl_dev, mhi.qrtr_buf_len,
	    &pa, GFP_KERNEL);
	if (!buf) {
		return -ENOMEM;
	}
	memcpy(buf, data, length);
	ret = mhi_queue_buf(dev, DMA_TO_DEVICE, buf, (size_t)length, MHI_EOT);
	if (ret) {
		kmem_free(buf, mhi.qrtr_buf_len);
		mhi.tx_fail++;
		return ret;
	}
	mhi.tx_count++;
	return 0;
}

static const struct mhi_device_id lx_mhi_qrtr_ids[] = {
	{ .chan = "IPCR" },
	{ },
};

static struct mhi_driver lx_mhi_qrtr_driver = {
	.id_table = lx_mhi_qrtr_ids,
	.probe = lx_mhi_qrtr_probe,
	.remove = lx_mhi_qrtr_remove,
	.ul_xfer_cb = lx_mhi_qrtr_ul,
	.dl_xfer_cb = lx_mhi_qrtr_dl,
	.driver = {
		.name = "lx_qrtr_mhi",
	},
};

/* ---- platform entry points ---- */

int lx_mhi_power_up(void *bar, unsigned long bar_len, unsigned device_id)
{
	struct mhi_controller *c;
	const void *fw = NULL;
	unsigned long fw_len = 0;
	static int irq_ids[3] = { 1000, 1001, 1002 };
	int ret;

	if (mhi.registered) {
		return 0;
	}
	memset(&mhi, 0, sizeof(mhi));
	mhi.bar = bar;
	mhi.bar_len = bar_len;
	mhi.device_id = device_id;

	if (lx_os_firmware("amss.bin", &fw, &fw_len) != 0 || fw == NULL || fw_len == 0) {
		printf("lx-mhi: no amss image in fw/\n");
		return -ENOENT;
	}
	c = mhi_alloc_controller();
	if (!c) {
		return -ENOMEM;
	}
	memset(&mhi.ctrl_dev, 0, sizeof(mhi.ctrl_dev));
	mhi.ctrl_dev.kobj.name = "wcn7860_mhi";
	mhi.ctrl_dev.dma_priv = NULL;
	c->cntrl_dev = &mhi.ctrl_dev;
	c->regs = bar;
	c->reg_len = bar_len;
	c->fw_data = fw;
	c->fw_sz = (size_t)fw_len;
	c->sbl_size = 512 * 1024;
	c->seg_len = 512 * 1024;
	c->fbc_download = true;
	c->rddm_size = 0;
	c->iova_start = 0;
	c->iova_stop = 0xffffffffull;
	c->irq = irq_ids;
	c->nr_irqs = 3;
	c->timeout_ms = ath12k_wifi7_mhi_config_wcn7850.timeout_ms;
	c->runtime_get = lx_mhi_runtime_get;
	c->runtime_put = lx_mhi_runtime_put;
	c->status_cb = lx_mhi_status_cb;
	c->read_reg = lx_mhi_read_reg;
	c->write_reg = lx_mhi_write_reg;
	mhi.c = c;

	mhi.running = true;
	ret = lx_os_thread("wifi-mhi", lx_mhi_poll_thread, NULL);
	if (ret != 0) {
		mhi.running = false;
		ret = -ENOMEM;
		goto fail;
	}
	ret = __mhi_driver_register(&lx_mhi_qrtr_driver, NULL);
	if (ret) {
		printf("lx-mhi: cannot register IPCR driver: %d\n", ret);
		goto fail_poll;
	}
	ret = mhi_register_controller(c, &ath12k_wifi7_mhi_config_wcn7850);
	if (ret) {
		printf("lx-mhi: mhi_register_controller failed: %d\n", ret);
		goto fail_driver;
	}
	mhi.registered = true;
	ret = mhi_prepare_for_power_up(c);
	if (ret) {
		printf("lx-mhi: mhi_prepare_for_power_up failed: %d\n", ret);
		goto fail_unregister;
	}
	ret = mhi_sync_power_up(c);
	if (ret) {
		printf("lx-mhi: mhi_sync_power_up failed: %d (mission %d failed %d)\n",
		    ret, mhi.mission, mhi.failed);
		goto fail_unregister;
	}
	for (unsigned i = 0; i < 2000 && !mhi.qrtr_up && !mhi.failed; i++) {
		lx_pause_ms(1);
	}
	if (!mhi.qrtr_up) {
		printf("lx-mhi: IPCR did not come up (mission %d failed %d)\n",
		    mhi.mission, mhi.failed);
		ret = -EIO;
		goto fail_unregister;
	}
	mhi.started = true;
	printf("lx-mhi: PEACH is up through the standard MHI host (mission %d, rx %lu tx %lu)\n",
	    mhi.mission, mhi.rx_count, mhi.tx_count);
	return 0;

fail_unregister:
	mhi_unregister_controller(c);
	mhi.registered = false;
fail_driver:
	driver_unregister(&lx_mhi_qrtr_driver.driver);
fail_poll:
	mhi.running = false;
	lx_pause_ms(2);
fail:
	mhi_free_controller(c);
	mhi.c = NULL;
	return ret;
}

void lx_mhi_power_down(void)
{
	if (mhi.registered && mhi.c) {
		mhi_power_down(mhi.c, false);
		mhi_unregister_controller(mhi.c);
		mhi.registered = false;
	}
	driver_unregister(&lx_mhi_qrtr_driver.driver);
	mhi.running = false;
	mhi.started = false;
	mhi.qrtr_up = false;
	mhi.qrtr_dev = NULL;
	lx_pause_ms(2);
	if (mhi.c) {
		mhi_free_controller(mhi.c);
		mhi.c = NULL;
	}
}

/* Small LinuxKPI helpers MHI host references. */
bool linux_flush_work(struct work_struct *work)
{
	(void)work;
	lx_pause_ms(2);
	return true;
}

static int next_ida_id;
void ida_init(struct ida *ida) { (void)ida; }
int ida_simple_get(struct ida *ida, unsigned int start, unsigned int end, gfp_t gfp)
{
	(void)ida; (void)end; (void)gfp;
	return next_ida_id++ + (int)start;
}
void ida_remove(struct ida *ida, int id) { (void)ida; (void)id; }
void ida_destroy(struct ida *ida) { (void)ida; }
void kmem_free(void *address, unsigned long size);

void *
lkpi_kvmalloc(size_t size, gfp_t flags)
{
	return (lkpi_kmalloc(size, flags));
}

int
linuxkpi_request_firmware(const struct linuxkpi_firmware **fw, const char *name,
    struct device *dev)
{
	extern int linuxkpi_firmware_request_nowarn(const struct linuxkpi_firmware **,
	    const char *, struct device *);
	return linuxkpi_firmware_request_nowarn(fw, name, dev);
}

char *
kasprintf(gfp_t flags, const char *fmt, ...)
{
	char *buf = lkpi_kmalloc(256, flags);
	va_list ap;

	if (!buf)
		return NULL;
	va_start(ap, fmt);
	vsnprintf(buf, 256, fmt, ap);
	va_end(ap);
	return buf;
}

unsigned long
strtoul(const char *nptr, char **endptr, int base)
{
	unsigned long v = 0;
	const char *p = nptr;

	(void)base;
	while (*p >= '0' && *p <= '9') {
		v = v * 10 + (unsigned long)(*p - '0');
		p++;
	}
	if (endptr)
		*endptr = (char *)p;
	return v;
}

void
lx_os_delay_us(unsigned long us)
{
	static int key;

	if (us == 0)
		return;
	if (us >= 1000) {
		lx_pause_ms((unsigned)((us + 999) / 1000));
		return;
	}
	lx_os_lock();
	lx_os_sleep(&key, us * 1000ull);
	lx_os_unlock();
}

void
DELAY(int usec)
{
	if (usec > 0)
		lx_os_delay_us((unsigned long)usec);
}

int
pause_sbt(const char *wmesg, sbintime_t sbt, sbintime_t pr, int flags)
{
	unsigned long long us = ((unsigned long long)sbt * 1000000ull) >> 32;

	(void)wmesg; (void)pr; (void)flags;
	if (us == 0)
		us = 1000;
	lx_os_delay_us(us);
	return 0;
}

/* One recursive spin lock for MHI's rwlock_t users (short register/ring sections). */
static volatile int lx_rw_busy;
static void *lx_rw_owner;
static int lx_rw_depth;

static void
lx_rw_acquire(void)
{
	void *me = lx_os_thread_self();

	if (lx_rw_owner == me && lx_rw_depth > 0) {
		lx_rw_depth++;
		return;
	}
	while (__sync_lock_test_and_set(&lx_rw_busy, 1)) {
		for (volatile int i = 0; i < 128; i++) {
		}
	}
	lx_rw_owner = me;
	lx_rw_depth = 1;
}

static void
lx_rw_release(void)
{
	if (lx_rw_depth > 1) {
		lx_rw_depth--;
		return;
	}
	lx_rw_depth = 0;
	lx_rw_owner = NULL;
	__sync_lock_release(&lx_rw_busy);
}

void _rw_init_flags(volatile uintptr_t *c, const char *name, int opts) { (void)name; (void)opts; *c = 0; }
void _rw_destroy(volatile uintptr_t *c) { (void)c; }
void rw_sysinit(const void *arg) { (void)arg; }
int _rw_wowned(const volatile uintptr_t *c) { (void)c; return (lx_rw_owner == lx_os_thread_self()); }
void _rw_wlock_cookie(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; lx_rw_acquire(); }
void _rw_wunlock_cookie(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; lx_rw_release(); }
void __rw_rlock(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; lx_rw_acquire(); }
void __rw_rlock_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; lx_rw_acquire(); }
void _rw_runlock_cookie(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; lx_rw_release(); }
void _rw_runlock_cookie_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; lx_rw_release(); }
void __rw_wlock_hard(volatile uintptr_t *c, uintptr_t v, const char *file, int line) { (void)c; (void)v; (void)file; (void)line; lx_rw_acquire(); }
void __rw_wunlock_hard(volatile uintptr_t *c, uintptr_t v, const char *file, int line) { (void)c; (void)v; (void)file; (void)line; lx_rw_release(); }
int __rw_try_wlock(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; return 1; }
int __rw_try_wlock_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; return 1; }
int __rw_try_rlock(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; return 1; }
int __rw_try_rlock_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; return 1; }
void __rw_downgrade(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; }
void __rw_downgrade_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; }
int __rw_try_upgrade(volatile uintptr_t *c, const char *file, int line) { (void)c; (void)file; (void)line; return 1; }
int __rw_try_upgrade_int(struct rwlock *rw LOCK_FILE_LINE_ARG_DEF) { (void)rw; return 1; }
