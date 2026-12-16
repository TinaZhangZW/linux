// SPDX-License-Identifier: GPL-2.0-only
#include <linux/atomic.h>
#include <linux/kobject.h>
#include <linux/list.h>
#include <linux/mm.h>
#include <linux/mmu_notifier.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/pid_namespace.h>
#include <linux/sched/mm.h>
#include <linux/slab.h>
#include <linux/sysfs.h>
#include <linux/workqueue.h>

#include "internal.h"

#define CPD_MAX_TARGETS 2000

struct cpd_target {
	struct kobject *dir;
	struct list_head list;
	struct pid *pid;
	struct cpd_targets *owner;
	struct mmu_notifier notifier;
	atomic_t dead;
};

static void cpd_detach_mm(struct cpd_target *target)
{
	/* Unregister can itself invoke ->release(). */
	atomic_set(&target->dead, 1);
	mmu_notifier_unregister(&target->notifier, target->notifier.mm);
}

static void cpd_remove_target(struct cpd_targets *targets, struct cpd_target *target)
{
	lockdep_assert_held(&targets->lock);
	list_del(&target->list);
	targets->count--;
	cpd_detach_mm(target);
	kobject_del(target->dir);
	kobject_put(target->dir);
	put_pid(target->pid);
	kfree(target);
}

/*
 * Scan the bounded list under the same lock as remove_pid. No pointer
 * to a target survives in queued work if userspace removes it first.
 */
static void cpd_reap_targets(struct work_struct *work)
{
	struct cpd_targets *targets = container_of(work, struct cpd_targets, reap_work);
	struct cpd_target *target, *next;

	mutex_lock(&targets->lock);
	list_for_each_entry_safe(target, next, &targets->list, list)
		if (atomic_read(&target->dead))
			cpd_remove_target(targets, target);
	mutex_unlock(&targets->lock);
}

static void cpd_release_mm(struct mmu_notifier *mn, struct mm_struct *mm)
{
	struct cpd_target *target = container_of(mn, struct cpd_target, notifier);

	/* Unregister waits for this callback with the target list locked. */
	if (!atomic_xchg(&target->dead, 1))
		schedule_work(&target->owner->reap_work);
}

static const struct mmu_notifier_ops cpd_notifier_ops = {
	.release = cpd_release_mm,
};

static struct cpd_target *cpd_find_target(struct cpd_targets *targets,
					  unsigned int number)
{
	struct cpd_target *target;

	lockdep_assert_held(&targets->lock);
	list_for_each_entry(target, &targets->list, list)
		if (pid_nr(target->pid) == number)
			return target;
	return NULL;
}

static int cpd_add_target(struct cpd_targets *targets, unsigned int number)
{
	struct cpd_target *target;
	struct task_struct *task;
	char name[11]; /* Decimal PID and terminating NUL. */
	struct mm_struct *mm;
	struct pid *pid;
	int ret;

	if (cpd_find_target(targets, number))
		return -EEXIST;
	if (targets->count == CPD_MAX_TARGETS)
		return -ENOSPC;

	pid = find_get_pid(number);
	task = get_pid_task(pid, PIDTYPE_TGID);
	if (!task) {
		put_pid(pid);
		return -ESRCH;
	}
	mm = get_task_mm(task);
	put_task_struct(task);
	if (!mm) {
		put_pid(pid);
		return -ESRCH;
	}

	/* Distinct process IDs can share the same VMM address space. */
	list_for_each_entry(target, &targets->list, list) {
		if (target->notifier.mm == mm) {
			ret = -EEXIST;
			goto out;
		}
	}

	target = kzalloc_obj(*target);
	if (!target) {
		ret = -ENOMEM;
		goto out;
	}

	/* The notifier pins the mm, but does not keep its mappings alive. */
	target->owner = targets;
	target->notifier.ops = &cpd_notifier_ops;
	ret = mmu_notifier_register(&target->notifier, mm);
	if (ret) {
		kfree(target);
		goto out;
	}

	/* The directory can outlive the module if kobject release is delayed. */
	snprintf(name, sizeof(name), "%u", number);
	target->dir = kobject_create_and_add(name, targets->dir);
	if (!target->dir) {
		cpd_detach_mm(target);
		kfree(target);
		ret = -ENOMEM;
		goto out;
	}

	target->pid = pid;
	list_add_tail(&target->list, &targets->list);
	targets->count++;
	/* The last mmput() can trigger ->release() immediately. */
	mmput(mm);
	return 0;
out:
	mmput(mm);
	put_pid(pid);
	return ret;
}

static int cpd_parse_pid(const char *buf, unsigned int *number)
{
	int ret;

	/* All target directories share the host PID namespace. */
	if (!task_is_in_init_pid_ns(current))
		return -EPERM;

	ret = kstrtouint(buf, 10, number);
	if (ret)
		return ret;
	if (!*number || *number > INT_MAX)
		return -EINVAL;
	return 0;
}

static ssize_t add_pid_store(struct kobject *kobj, struct kobj_attribute *attr,
			     const char *buf, size_t len)
{
	struct cpd_targets *targets = &cpd_from_kobj(kobj->parent)->targets;
	unsigned int number;
	int ret;

	ret = cpd_parse_pid(buf, &number);
	if (ret)
		return ret;
	if (!mutex_trylock(&targets->lock))
		return -EBUSY;

	ret = cpd_add_target(targets, number);
	mutex_unlock(&targets->lock);
	return ret ? ret : len;
}

static ssize_t remove_pid_store(struct kobject *kobj, struct kobj_attribute *attr,
				const char *buf, size_t len)
{
	struct cpd_targets *targets = &cpd_from_kobj(kobj->parent)->targets;
	struct cpd_target *target;
	unsigned int number;
	int ret;

	ret = cpd_parse_pid(buf, &number);
	if (ret)
		return ret;
	if (!mutex_trylock(&targets->lock))
		return -EBUSY;

	target = cpd_find_target(targets, number);
	if (target)
		cpd_remove_target(targets, target);
	else
		ret = -ENOENT;
	mutex_unlock(&targets->lock);
	return ret ? ret : len;
}

static struct kobj_attribute add_pid_attr = __ATTR_WO(add_pid);
static struct kobj_attribute remove_pid_attr = __ATTR_WO(remove_pid);

static struct attribute *cpd_targets_attrs[] = {
	&add_pid_attr.attr,
	&remove_pid_attr.attr,
	NULL
};

static const struct attribute_group cpd_targets_group = {
	.attrs = cpd_targets_attrs,
};

int cpd_targets_create(struct cpd_device *device)
{
	struct cpd_targets *targets = &device->targets;
	int ret;

	INIT_WORK(&targets->reap_work, cpd_reap_targets);
	/* Writers use trylock while sysfs is publishing the group. */
	guard(mutex)(&targets->lock);
	targets->dir = kobject_create_and_add("targets", &device->kobj);
	if (!targets->dir)
		return -ENOMEM;
	ret = sysfs_create_group(targets->dir, &cpd_targets_group);
	if (ret) {
		kobject_del(targets->dir);
		kobject_put(targets->dir);
		targets->dir = NULL;
	}
	return ret;
}

void cpd_targets_remove(struct cpd_targets *targets)
{
	struct cpd_target *target, *next;

	/* Stop new PID writes and drain existing callbacks before teardown. */
	sysfs_remove_group(targets->dir, &cpd_targets_group);
	mutex_lock(&targets->lock);
	list_for_each_entry_safe(target, next, &targets->list, list)
		cpd_remove_target(targets, target);
	kobject_del(targets->dir);
	kobject_put(targets->dir);
	targets->dir = NULL;
	mutex_unlock(&targets->lock);

	/* All notifiers are gone. Drain the worker outside its mutex. */
	cancel_work_sync(&targets->reap_work);
}
