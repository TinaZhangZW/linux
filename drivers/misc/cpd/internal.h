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

#endif
