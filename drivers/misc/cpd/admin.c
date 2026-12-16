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
		cpd_monitor_stop(device);
		cpd_targets_remove(&device->targets);
	}
	device->enabled = enable;
	return len;
}

static ssize_t page_mask_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%#llx\n", device->page_mask);
}

static ssize_t page_mask_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	u64 mask;
	int ret;

	ret = kstrtou64(buf, 0, &mask);
	if (ret)
		return ret;
	guard(mutex)(&device->lock);
	ret = cpd_update_windows(device, mask, device->log_entries);
	return ret ? ret : len;
}

static ssize_t log_entries_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%u\n", device->log_entries);
}

static ssize_t log_entries_store(struct kobject *kobj, struct kobj_attribute *attr,
				 const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	unsigned int entries;
	int ret;

	ret = kstrtouint(buf, 0, &entries);
	if (ret)
		return ret;
	guard(mutex)(&device->lock);
	ret = cpd_update_windows(device, device->page_mask, entries);
	return ret ? ret : len;
}

static ssize_t period_ms_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%u\n", device->period_ms);
}

static ssize_t period_ms_store(struct kobject *kobj, struct kobj_attribute *attr,
			       const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	u32 period;
	int ret;

	ret = kstrtou32(buf, 0, &period);
	if (ret)
		return ret;
	if (!period)
		return -EINVAL;
	guard(mutex)(&device->lock);
	if (device->enabled)
		return -EBUSY;
	device->period_ms = period;
	return len;
}

static ssize_t mode_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%s\n", device->config.mode == CPD_MODE_LOOP ? "loop" : "oneshot");
}

static ssize_t mode_store(struct kobject *kobj, struct kobj_attribute *attr,
			  const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	enum cpd_mode mode;

	if (sysfs_streq(buf, "oneshot"))
		mode = CPD_MODE_ONESHOT;
	else if (sysfs_streq(buf, "loop"))
		mode = CPD_MODE_LOOP;
	else
		return -EINVAL;

	guard(mutex)(&device->lock);
	if (device->enabled)
		return -EBUSY;
	device->config.mode = mode;
	return len;
}

static ssize_t loop_num_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);

	guard(mutex)(&device->lock);
	if (device->config.mode != CPD_MODE_LOOP)
		return -EOPNOTSUPP;
	return sysfs_emit(buf, "%u\n", device->config.loop_num);
}

static ssize_t loop_num_store(struct kobject *kobj, struct kobj_attribute *attr,
			      const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	u32 cycles;
	int ret;

	guard(mutex)(&device->lock);
	if (device->config.mode != CPD_MODE_LOOP)
		return -EOPNOTSUPP;
	ret = kstrtou32(buf, 0, &cycles);
	if (ret)
		return ret;
	if (!cycles)
		return -EINVAL;
	device->config.loop_num = cycles;
	return len;
}

static ssize_t run_show(struct kobject *kobj, struct kobj_attribute *attr, char *buf)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	static const char * const names[] = {
		[CPD_RUN_IDLE] = "idle",
		[CPD_RUN_COMPLETE] = "complete",
		[CPD_RUN_RUNNING] = "running",
		[CPD_RUN_ERROR] = "error",
		[CPD_RUN_OVERFLOW] = "overflow",
	};

	guard(mutex)(&device->lock);
	return sysfs_emit(buf, "%s\n", names[cpd_monitor_state(device)]);
}

static ssize_t run_store(struct kobject *kobj, struct kobj_attribute *attr,
			 const char *buf, size_t len)
{
	struct cpd_device *device = cpd_from_kobj(kobj);
	int ret = 0;

	guard(mutex)(&device->lock);
	if (sysfs_streq(buf, "stop"))
		cpd_monitor_stop(device);
	else if (sysfs_streq(buf, "start"))
		ret = device->enabled ? cpd_monitor_start(device) : -ENODATA;
	else
		return -EINVAL;
	return ret ? ret : len;
}

static struct kobj_attribute numa_node_attr = __ATTR_RO(numa_node);
static struct kobj_attribute start_pfn_attr = __ATTR_RO(start_pfn);
static struct kobj_attribute end_pfn_attr = __ATTR_RO(end_pfn);
static struct kobj_attribute state_attr = __ATTR(state, 0600, state_show, state_store);
static struct kobj_attribute page_mask_attr =
	__ATTR(page_mask, 0600, page_mask_show, page_mask_store);
static struct kobj_attribute log_entries_attr =
	__ATTR(log_entries, 0600, log_entries_show, log_entries_store);
static struct kobj_attribute period_ms_attr =
	__ATTR(period_ms, 0600, period_ms_show, period_ms_store);
static struct kobj_attribute mode_attr = __ATTR(mode, 0600, mode_show, mode_store);
static struct kobj_attribute loop_num_attr = __ATTR(loop_num, 0600, loop_num_show, loop_num_store);
static struct kobj_attribute run_attr = __ATTR(run, 0600, run_show, run_store);

/* Publish the enable switch last so a partial group cannot start work. */
static struct attribute *cpd_admin_attrs[] = {
	&numa_node_attr.attr,
	&start_pfn_attr.attr,
	&end_pfn_attr.attr,
	&page_mask_attr.attr,
	&log_entries_attr.attr,
	&period_ms_attr.attr,
	&mode_attr.attr,
	&loop_num_attr.attr,
	&run_attr.attr,
	&state_attr.attr,
	NULL
};

const struct attribute_group cpd_admin_group = {
	.attrs = cpd_admin_attrs,
};
