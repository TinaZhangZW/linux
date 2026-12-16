// SPDX-License-Identifier: GPL-2.0-only
#include <linux/sysfs.h>

#include "internal.h"

static ssize_t numa_node_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", cpd_from_kobj(kobj)->numa_node);
}

static ssize_t start_pfn_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lu\n", cpd_from_kobj(kobj)->start_pfn);
}

static ssize_t end_pfn_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%lu\n", cpd_from_kobj(kobj)->end_pfn);
}

static ssize_t state_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%s\n", device->enabled ? "on" : "off");
}

static ssize_t state_store(struct kobject *kobj, struct kobj_attribute *attr,
			   const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	bool enable;

	if (sysfs_streq(buf, "on"))
		enable = true;
	else if (sysfs_streq(buf, "off"))
		enable = false;
	else
		return -EINVAL;

	guard(mutex)(&device->lock);
	if (device->enabled == enable)
		return len;
	if (enable) {
		int ret = cpd_targets_create(device);

		if (ret)
			return ret;
	} else {
		cpd_targets_remove(&device->targets);
	}
	device->enabled = enable;
	return len;
}

static struct kobj_attribute numa_node_attr = __ATTR_RO(numa_node);
static struct kobj_attribute start_pfn_attr = __ATTR_RO(start_pfn);
static struct kobj_attribute end_pfn_attr = __ATTR_RO(end_pfn);
static struct kobj_attribute state_attr = __ATTR(state, 0600, state_show, state_store);

/* Publish the enable switch last so a partial group cannot start work. */
static struct attribute *cpd_admin_attrs[] = {
	&numa_node_attr.attr,
	&start_pfn_attr.attr,
	&end_pfn_attr.attr,
	&state_attr.attr,
	NULL
};

const struct attribute_group cpd_admin_group = {
	.attrs = cpd_admin_attrs,
};
