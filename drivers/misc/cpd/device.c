// SPDX-License-Identifier: GPL-2.0-only
#include <linux/export.h>
#include <linux/idr.h>
#include <linux/nodemask.h>
#include <linux/string.h>

#include "internal.h"

static DEFINE_IDA(cpd_ids);

static void cpd_device_release(struct kobject *kobj)
{
	complete(&cpd_from_kobj(kobj)->released);
}

static const struct kobj_type cpd_device_type = {
	.sysfs_ops = &kobj_sysfs_ops,
	.release = cpd_device_release,
};

/* The provider may free the enclosing object as soon as we return. */
static void cpd_put_device(struct cpd_device *device)
{
	kobject_put(&device->kobj);
	wait_for_completion(&device->released);
	ida_free(&cpd_ids, device->id);
	device->window_start_pfn = device->requested_start_pfn;

	/* Reset the released kobject and private fields for re-registration. */
	memset_startat(device, 0, kobj);
}

int cpd_register_device(struct cpd_device *device)
{
	/* Pair with publication of the sysfs root in cpd_init(). */
	struct kobject *root = smp_load_acquire(&cpd_root);
	int id, ret;

	if (!root)
		return -ENODEV;
	if (!device || !device->name || !device->name[0])
		return -EINVAL;
	if (!device->ops || !device->ops->start || !device->ops->stop)
		return -EINVAL;
	if (device->start_pfn >= device->end_pfn)
		return -EINVAL;
	if (device->numa_node < 0 || device->numa_node >= MAX_NUMNODES ||
	    !node_online(device->numa_node))
		return -EINVAL;
	if (device->registered)
		return -EEXIST;

	id = ida_alloc(&cpd_ids, GFP_KERNEL);
	if (id < 0)
		return id;

	device->id = id;
	mutex_init(&device->lock);
	init_completion(&device->released);
	kobject_init(&device->kobj, &cpd_device_type);
	mutex_init(&device->targets.lock);
	INIT_LIST_HEAD(&device->targets.list);
	device->requested_start_pfn = device->window_start_pfn;
	device->config.loop_num = 1;

	device->period_ms = 1000;
	ret = cpd_init_windows(device);
	if (ret)
		goto put;
	ret = kobject_add(&device->kobj, root, "cpd%d", id);
	if (ret)
		goto put;
	ret = sysfs_create_group(&device->kobj, &cpd_admin_group);
	if (!ret) {
		device->registered = true;
		return 0;
	}

	kobject_del(&device->kobj);
put:
	cpd_put_device(device);
	return ret;
}
EXPORT_SYMBOL_GPL(cpd_register_device);

void cpd_unregister_device(struct cpd_device *device)
{
	if (!device->registered)
		return;

	/* Drain control writes before dismantling the device. */
	sysfs_remove_group(&device->kobj, &cpd_admin_group);
	cpd_monitor_stop(device);
	if (device->enabled)
		cpd_targets_remove(&device->targets);
	cpd_free_buffers(device);
	kobject_del(&device->kobj);
	cpd_put_device(device);
}
EXPORT_SYMBOL_GPL(cpd_unregister_device);
