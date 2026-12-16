// SPDX-License-Identifier: GPL-2.0-only
#include <linux/bits.h>
#include <linux/cpd.h>
#include <linux/log2.h>
#include <linux/mm.h>
#include <linux/overflow.h>
#include <linux/sizes.h>

#include "internal.h"

#define CPD_MAX_LOG_BYTES	SZ_16M

int cpd_update_windows(struct cpd_device *device, u64 mask, unsigned int entries)
{
	unsigned long start = device->requested_start_pfn;
	unsigned long granule, span, alignment, windows;
	unsigned long first, end, valid_start, valid_end;

	if (device->enabled)
		return -EBUSY;
	if (mask != GENMASK_ULL(63, 12) && mask != GENMASK_ULL(63, 21))
		return -EINVAL;
	if (!is_power_of_2(entries) || entries > CPD_MAX_LOG_BYTES * BITS_PER_BYTE)
		return -EINVAL;
	granule = (~mask + 1) >> PAGE_SHIFT;
	if (!granule)
		return -EOPNOTSUPP;
	if (check_mul_overflow(granule, entries, &span))
		return -EOVERFLOW;

	/*
	 * A bit spanning a device boundary cannot distinguish accesses
	 * on either side. Keep only complete granules, then round out
	 * to whole windows if the provider can log across the boundary.
	 */
	alignment = device->allow_edge_windows ? granule : span;
	valid_start = round_up(device->start_pfn, alignment);
	valid_end = round_down(device->end_pfn, alignment);
	if (valid_start < device->start_pfn)
		return -EOVERFLOW;
	if (valid_start >= valid_end)
		return -EINVAL;

	first = round_down(valid_start, span);
	end = round_up(valid_end, span);
	if (end < valid_end)
		return -EOVERFLOW;
	if (start == ULONG_MAX)
		start = first;
	if (start < first || start >= valid_end || !IS_ALIGNED(start, span))
		return -EINVAL;

	windows = (end - start) / span;
	if (windows > UINT_MAX)
		return -E2BIG;

	/* Free with the old slot size before committing a new layout. */
	cpd_free_buffers(device);
	device->valid_start_pfn = max(start, valid_start);
	device->valid_end_pfn = valid_end;
	device->log_entries = entries;
	device->page_mask = mask;
	device->log_buf_size = DIV_ROUND_UP(entries, BITS_PER_BYTE);
	device->nr_windows = windows;
	device->window_pfns = span;
	device->window_start_pfn = start;

	pr_debug("cpd: %s logs [%#lx, %#lx) in %u windows, valid PFNs [%#lx, %#lx)\n",
		 device->name, start, end, device->nr_windows,
		 device->valid_start_pfn, device->valid_end_pfn);
	return 0;
}

/* Allow a small device to register even if a default window cannot fit. */
int cpd_init_windows(struct cpd_device *device)
{
	unsigned int entries = SZ_1M * BITS_PER_BYTE;
	int ret;

	do {
		ret = cpd_update_windows(device, GENMASK_ULL(63, 12), entries);
		entries >>= 1;
	} while (ret == -EINVAL && entries);
	return ret;
}

void cpd_free_buffers(struct cpd_device *device)
{
	unsigned int slots = device->nr_slots;

	if (!slots)
		return;

	free_pages_exact(device->status_table, slots * sizeof(*device->status_table));
	free_contig_range(page_to_pfn(virt_to_page(device->log_buffer_array)),
			  PFN_UP(slots * device->log_buf_size));
	device->status_table = NULL;
	device->log_buffer_array = NULL;
	device->nr_slots = 0;
}

/* Reuse the allocation until a change of mode requires a different size. */
int cpd_alloc_buffers(struct cpd_device *device, unsigned int nr_slots)
{
	gfp_t gfp = GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN;
	unsigned long nr_pages;
	struct page *pages;

	if (!nr_slots || nr_slots > U16_MAX ||
	    nr_slots > CPD_MAX_LOG_BYTES / device->log_buf_size)
		return -E2BIG;
	if (nr_slots == device->nr_slots) {
		memset(device->status_table, 0, nr_slots * sizeof(*device->status_table));
		return 0;
	}

	cpd_free_buffers(device);
	nr_pages = PFN_UP(nr_slots * device->log_buf_size);
	pages = alloc_contig_pages(nr_pages, gfp, device->numa_node, NULL);
	if (!pages)
		return -ENOMEM;

	device->status_table = alloc_pages_exact(nr_slots * sizeof(*device->status_table),
						 gfp);
	if (!device->status_table) {
		free_contig_range(page_to_pfn(pages), nr_pages);
		return -ENOMEM;
	}
	device->log_buffer_array = page_address(pages);
	device->nr_slots = nr_slots;
	return 0;
}
