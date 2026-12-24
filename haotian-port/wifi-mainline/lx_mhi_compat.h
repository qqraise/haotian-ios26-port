/* LinuxKPI surface needed by the standard Linux MHI host on the XNU build. */
#ifndef LX_MHI_COMPAT_H
#define LX_MHI_COMPAT_H

#include <linux/device.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/delay.h>
#include <linux/interrupt.h>

struct mhi_device_id {
	const char *chan;
	unsigned long driver_data;
};

struct bus_type {
	const char *name;
	const char *dev_name;
	int (*match)(struct device *dev, const struct device_driver *drv);
	void *uevent;
	int (*probe)(struct device *dev);
	void (*remove)(struct device *dev);
	const struct dev_pm_ops *pm;
	const struct attribute_group **dev_groups;
};

#ifndef IRQF_NO_SUSPEND
#define IRQF_NO_SUSPEND 0
#endif
#ifndef read_lock_bh
#define read_lock_bh(l) read_lock(l)
#define read_unlock_bh(l) read_unlock(l)
#endif
#ifndef write_lock_bh
#define write_lock_bh(l) write_lock(l)
#define write_unlock_bh(l) write_unlock(l)
#endif
#ifndef vcalloc
#define vcalloc(n, s) kvcalloc((n), (s), GFP_KERNEL | __GFP_ZERO)
#endif
#ifndef device_init_wakeup
static inline int device_init_wakeup(struct device *dev, bool enable) { (void)dev; (void)enable; return 0; }
#endif
#ifndef add_uevent_var
#define add_uevent_var(env, ...) (0)
#endif
#ifndef device_for_each_child
int device_for_each_child(struct device *dev, void *data, int (*fn)(struct device *, void *));
#endif
int bus_register(const struct bus_type *bus);
void bus_unregister(const struct bus_type *bus);
int driver_register(struct device_driver *drv);
void driver_unregister(struct device_driver *drv);

#endif
