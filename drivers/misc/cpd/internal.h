/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _CPD_INTERNAL_H
#define _CPD_INTERNAL_H

#include <linux/cpd.h>

extern struct kobject *cpd_root;
extern const struct attribute_group cpd_admin_group;

static inline struct cpd_device *cpd_from_kobj(struct kobject *kobj)
{
	return container_of(kobj, struct cpd_device, kobj);
}

int cpd_targets_create(struct cpd_device *device);
void cpd_targets_remove(struct cpd_targets *targets);

int cpd_init_windows(struct cpd_device *device);
int cpd_update_windows(struct cpd_device *device, u64 mask, unsigned int entries);
int cpd_alloc_buffers(struct cpd_device *device, unsigned int nr_slots);
void cpd_free_buffers(struct cpd_device *device);

int cpd_monitor_start(struct cpd_device *device);
void cpd_monitor_stop(struct cpd_device *device);
enum cpd_run_state cpd_monitor_state(struct cpd_device *device);

#endif
