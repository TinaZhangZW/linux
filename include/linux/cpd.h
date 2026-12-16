/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CPD_H
#define _LINUX_CPD_H

#include <linux/completion.h>
#include <linux/kobject.h>
#include <linux/list.h>
#include <linux/log2.h>
#include <linux/minmax.h>
#include <linux/mutex.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

struct cpd_device;

enum cpd_mode {
	CPD_MODE_ONESHOT,
	CPD_MODE_LOOP,
};

/**
 * struct cpd_device_ops - access logging provider
 * @start: In oneshot mode, fill slot zero at the supplied PFN (loop_num
 *         is zero). In loop mode, fill all slots in order for loop_num
 *         cycles, restarting at the initial PFN after each cycle.
 *         Publication may precede return. Leave production stopped on
 *         failure.
 * @stop: Stop production and join all writers, including callbacks.
 *
 * Calls may sleep and are serialized per device. Neither callback may
 * enter the registration or administration paths. Use container_of()
 * to recover the provider's enclosing object from the device pointer.
 */
struct cpd_device_ops {
	int (*start)(struct cpd_device *device, enum cpd_mode mode,
		     unsigned long start_pfn, u32 loop_num);
	void (*stop)(struct cpd_device *device);
};

struct cpd_slot_status {
	u8 ready;
	u8 overflow;
};

/* Core-managed state embedded in each provider-owned device. */
enum cpd_run_state {
	CPD_RUN_IDLE,
	CPD_RUN_COMPLETE,
	CPD_RUN_RUNNING,
	CPD_RUN_ERROR,
	CPD_RUN_OVERFLOW,
};

struct cpd_run_config {
	enum cpd_mode mode;
	u32 loop_num;
};

struct cpd_monitor {
	struct task_struct *task;
	struct cpd_run_config config;
	wait_queue_head_t ready;
	enum cpd_run_state state;
	bool overflow;
	bool error;
	bool provider_started;
};

struct cpd_targets {
	struct mutex lock;	/* Protect the target list and its count. */
	struct kobject *dir;
	struct list_head list;
	unsigned int count;
	struct work_struct reap_work;
};

/**
 * struct cpd_device - physical memory range monitored by a CPD provider
 * @name: Device name used for the monitor thread.
 * @start_pfn: First PFN supported by the device.
 * @end_pfn: First PFN past the supported range.
 * @window_start_pfn: Requested start of the first window. Set to %ULONG_MAX
 *	to let the core select the first usable aligned window.
 * @numa_node: Online NUMA node associated with the device.
 * @allow_edge_windows: The provider can log full, aligned windows extending
 *	beyond the device range. Only entries wholly inside it are usable.
 * @ops: Provider callbacks to start and stop logging.
 * @page_mask: Physical address mask selecting the observation granule
 *	covered by one bitmap bit (4 KiB or 2 MiB).
 * @log_entries: Number of bitmap bits in a full window.
 * @window_pfns: Physical span of a full window in base pages.
 * @valid_start_pfn: First PFN covered by a usable log entry.
 * @valid_end_pfn: First PFN past the last usable log entry.
 * @period_ms: Observation time per window in milliseconds.
 * @nr_windows: Number of observation windows in the configured range.
 * @log_buf_size: Size of a full window's bitmap in bytes, including padding.
 * @nr_slots: Number of allocated slots, one per window in loop mode or
 *	one shared slot in one-shot mode.
 * @log_buffer_array: Physically contiguous array of access bitmaps. The
 *	least significant bit of byte zero maps to the first granule in
 *	each window.
 * @status_table: Physically contiguous table with separate ready and
 *	overflow bytes for each bitmap slot.
 *
 * Embed this object in the provider's allocation. Zero it before first
 * use and initialize @name through @ops. Keep the device, name and
 * callbacks alive until cpd_unregister_device() returns. Userspace may
 * change the layout and period while the device is disabled.
 * The core owns the access bitmaps and status table.
 * Providers may access them from start through the return of stop.
 *
 * R_BASE must be aligned to Log_Size, the physical span of a full window.
 * For example, 2^22 entries at 4 KiB require 16 GiB alignment. Unless
 * @allow_edge_windows is set, every window must fit in the device range.
 */
struct cpd_device {
	const char *name;
	unsigned long start_pfn;
	unsigned long end_pfn;
	unsigned long window_start_pfn;
	int numa_node;
	bool allow_edge_windows;
	const struct cpd_device_ops *ops;

	u64 page_mask;
	unsigned int log_entries;
	unsigned long window_pfns;
	unsigned long valid_start_pfn;
	unsigned long valid_end_pfn;
	u32 period_ms;
	unsigned int nr_windows;
	size_t log_buf_size;
	unsigned int nr_slots;
	u8 *log_buffer_array;
	struct cpd_slot_status *status_table;

	/* private: managed by the CPD core */
	struct kobject kobj;
	struct completion released;
	int id;
	struct mutex lock;	/* Serialize configuration and run transitions. */
	bool registered;
	bool enabled;
	struct cpd_targets targets;
	unsigned long requested_start_pfn;
	struct cpd_run_config config;
	struct cpd_monitor monitor;
};

struct cpd_window {
	unsigned long base_pfn;
	unsigned long valid_start_pfn;
	unsigned long valid_end_pfn;
	unsigned int order;
};

/*
 * Clip the usable range while preserving the bitmap offsets. Bit zero
 * always refers to the aligned base, even if the first entries fall
 * outside the device. Both ends can fall in the same window.
 */
static inline struct cpd_window cpd_window_range(const struct cpd_device *device,
						 unsigned long base_pfn)
{
	return (struct cpd_window) {
		.base_pfn = base_pfn,
		.valid_start_pfn = max(base_pfn, device->valid_start_pfn),
		.valid_end_pfn = min(base_pfn + device->window_pfns, device->valid_end_pfn),
		.order = ilog2(device->window_pfns / device->log_entries),
	};
}

static inline unsigned long cpd_window_bit(const struct cpd_window *window, unsigned long pfn)
{
	return (pfn - window->base_pfn) >> window->order;
}

/*
 * Registration and unregistration can sleep. Registration returns -ENODEV
 * if the CPD core has not initialized successfully. Serialize these calls
 * for the same device. After unregister returns, the provider may reuse
 * or free its enclosing object.
 */
int cpd_register_device(struct cpd_device *device);
void cpd_unregister_device(struct cpd_device *device);

/*
 * Only call between start and the return of stop. Publish slots in order,
 * after completing all bitmap writes. Never overwrite a ready slot.
 * Report overflow or error after halting production.
 */
bool cpd_slot_ready(const struct cpd_device *device, unsigned int slot);
void cpd_publish_slot(struct cpd_device *device, unsigned int slot);
void cpd_report_overflow(struct cpd_device *device, unsigned int slot);
void cpd_report_error(struct cpd_device *device);

#endif
