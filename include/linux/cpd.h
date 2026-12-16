/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CPD_H
#define _LINUX_CPD_H

#include <linux/completion.h>
#include <linux/kobject.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/types.h>
#include <linux/workqueue.h>

/* Core-managed state embedded in each provider-owned device. */
struct cpd_targets {
	struct mutex lock;	/* Protect the target list and its count. */
	struct kobject *dir;
	struct list_head list;
	unsigned int count;
	struct work_struct reap_work;
};

/**
 * struct cpd_device - physical memory range monitored by a CPD provider
 * @name: Device name supplied by the provider.
 * @start_pfn: First PFN supported by the device.
 * @end_pfn: First PFN past the supported range.
 * @numa_node: Online NUMA node associated with the device.
 *
 * Embed this object in the provider's allocation. Zero it before first
 * use and initialize @name through @numa_node. Keep the device and
 * name alive until cpd_unregister_device() returns.
 */
struct cpd_device {
	const char *name;
	unsigned long start_pfn;
	unsigned long end_pfn;
	int numa_node;

	/* private: managed by the CPD core */
	struct kobject kobj;
	struct completion released;
	int id;
	struct mutex lock;	/* Serialize configuration and run transitions. */
	bool registered;
	bool enabled;
	struct cpd_targets targets;
};

/*
 * Registration and unregistration can sleep. Registration returns -ENODEV
 * if the CPD core has not initialized successfully. Serialize these calls
 * for the same device. After unregister returns, the provider may reuse
 * or free its enclosing object.
 */
int cpd_register_device(struct cpd_device *device);
void cpd_unregister_device(struct cpd_device *device);

#endif
