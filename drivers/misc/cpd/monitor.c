// SPDX-License-Identifier: GPL-2.0-only
#include <linux/cpd.h>
#include <linux/export.h>
#include <linux/kthread.h>
#include <linux/wait.h>

#include "internal.h"

bool cpd_slot_ready(const struct cpd_device *device, unsigned int slot)
{
	/* Pair with publication and with the return of the slot. */
	return smp_load_acquire(&device->status_table[slot].ready);
}
EXPORT_SYMBOL_GPL(cpd_slot_ready);

void cpd_publish_slot(struct cpd_device *device, unsigned int slot)
{
	/* Publish all bitmap writes before transferring ownership. */
	smp_store_release(&device->status_table[slot].ready, 1);
	wake_up(&device->monitor.ready);
}
EXPORT_SYMBOL_GPL(cpd_publish_slot);

void cpd_report_overflow(struct cpd_device *device, unsigned int slot)
{
	WRITE_ONCE(device->status_table[slot].overflow, 1);
	WRITE_ONCE(device->monitor.overflow, true);
	wake_up(&device->monitor.ready);
}
EXPORT_SYMBOL_GPL(cpd_report_overflow);

void cpd_report_error(struct cpd_device *device)
{
	WRITE_ONCE(device->monitor.error, true);
	wake_up(&device->monitor.ready);
}
EXPORT_SYMBOL_GPL(cpd_report_error);

static int cpd_start_provider(struct cpd_device *device, unsigned long pfn, u32 cycles)
{
	const struct cpd_run_config *config = &device->monitor.config;
	int ret;

	ret = device->ops->start(device, config->mode, pfn, cycles);
	if (!ret)
		device->monitor.provider_started = true;
	return ret;
}

/* Called by the monitor thread or after it has been joined. */
static void cpd_stop_provider(struct cpd_device *device)
{
	if (device->monitor.provider_started) {
		device->ops->stop(device);
		device->monitor.provider_started = false;
	}
}

static int cpd_monitor_cycle(struct cpd_device *device)
{
	struct cpd_monitor *monitor = &device->monitor;
	bool loop = monitor->config.mode == CPD_MODE_LOOP;
	unsigned long pfn = device->window_start_pfn;
	unsigned int window;

	for (window = 0; window < device->nr_windows; window++) {
		unsigned int slot = loop ? window : 0;
		int ret;

		if (kthread_should_stop())
			return -EINTR;
		if (!loop && window) {
			ret = cpd_start_provider(device, pfn, 0);
			if (ret)
				return ret;
		}

		wait_event_idle(monitor->ready, kthread_should_stop() ||
				READ_ONCE(monitor->overflow) || READ_ONCE(monitor->error) ||
				cpd_slot_ready(device, slot));
		if (!loop)
			cpd_stop_provider(device);
		if (kthread_should_stop() || READ_ONCE(monitor->overflow) ||
		    READ_ONCE(monitor->error))
			return -EINTR;

		/* Pair with cpd_slot_ready() before the producer reuses this slot. */
		smp_store_release(&device->status_table[slot].ready, 0);
		pfn += device->window_pfns;
	}
	return 0;
}

static int cpd_monitor_thread(void *data)
{
	struct cpd_device *device = data;
	struct cpd_monitor *monitor = &device->monitor;
	enum cpd_run_state state = CPD_RUN_COMPLETE;
	u32 cycles = monitor->config.loop_num ?: 1;
	u32 cycle;

	for (cycle = 0; cycle < cycles; cycle++) {
		if (cpd_monitor_cycle(device)) {
			state = CPD_RUN_ERROR;
			break;
		}
	}
	cpd_stop_provider(device);
	if (monitor->overflow)
		state = CPD_RUN_OVERFLOW;
	else if (monitor->error)
		state = CPD_RUN_ERROR;
	WRITE_ONCE(monitor->state, state);

	/* Keep the task joinable until stop, restart or unregister. */
	wait_event_idle(monitor->ready, kthread_should_stop());
	return 0;
}

enum cpd_run_state cpd_monitor_state(struct cpd_device *device)
{
	return READ_ONCE(device->monitor.state);
}

void cpd_monitor_stop(struct cpd_device *device)
{
	struct cpd_monitor *monitor = &device->monitor;

	if (!monitor->task)
		return;

	kthread_stop(monitor->task);
	/* Stop can race the first wakeup of a newly created thread. */
	cpd_stop_provider(device);
	monitor->task = NULL;
	monitor->state = CPD_RUN_IDLE;
}

int cpd_monitor_start(struct cpd_device *device)
{
	struct cpd_monitor *monitor = &device->monitor;
	struct task_struct *task;
	unsigned int slots = 1;
	int ret;

	lockdep_assert_held(&device->lock);
	if (cpd_monitor_state(device) == CPD_RUN_RUNNING)
		return -EBUSY;
	cpd_monitor_stop(device);

	monitor->config = device->config;
	if (monitor->config.mode == CPD_MODE_LOOP)
		slots = device->nr_windows;
	else
		monitor->config.loop_num = 0;

	ret = cpd_alloc_buffers(device, slots);
	if (ret)
		return ret;

	task = kthread_create(cpd_monitor_thread, device, "cpd/%s", device->name);
	if (IS_ERR(task))
		return PTR_ERR(task);

	init_waitqueue_head(&monitor->ready);
	monitor->task = task;
	monitor->overflow = false;
	monitor->error = false;
	monitor->state = CPD_RUN_RUNNING;

	ret = cpd_start_provider(device, device->window_start_pfn, monitor->config.loop_num);
	if (ret) {
		cpd_monitor_stop(device);
		return ret;
	}
	wake_up_process(task);
	return 0;
}
