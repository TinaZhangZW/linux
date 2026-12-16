// SPDX-License-Identifier: GPL-2.0-only
#include <kunit/test.h>
#include <linux/bits.h>
#include <linux/mm.h>
#include <linux/sizes.h>

#include "internal.h"

/* Scale the [258, 322) GiB example down to one base page per GiB. */
static struct cpd_device cpd_test_device(void)
{
	return (struct cpd_device) {
		.name = "test",
		.start_pfn = 258,
		.end_pfn = 322,
		.requested_start_pfn = ULONG_MAX,
		.allow_edge_windows = true,
	};
}

static void cpd_test_edges(struct kunit *test)
{
	static const unsigned long pages[] = { 14, 16, 16, 16, 2 };
	struct cpd_device device = cpd_test_device();
	unsigned long next = device.start_pfn;
	unsigned int i;

	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), 0);
	KUNIT_ASSERT_EQ(test, device.nr_windows, ARRAY_SIZE(pages));
	KUNIT_EXPECT_EQ(test, device.window_start_pfn, 256UL);
	for (i = 0; i < device.nr_windows; i++) {
		unsigned long base = device.window_start_pfn + i * device.window_pfns;
		struct cpd_window window = cpd_window_range(&device, base);

		KUNIT_EXPECT_EQ(test, window.valid_start_pfn, next);
		KUNIT_EXPECT_EQ(test, cpd_window_bit(&window, next), i ? 0UL : 2UL);
		next += pages[i];
		KUNIT_EXPECT_EQ(test, window.valid_end_pfn, next);
	}
	KUNIT_EXPECT_EQ(test, next, device.end_pfn);
}

static void cpd_test_full_windows_only(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();

	device.allow_edge_windows = false;
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), 0);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 3U);
	KUNIT_EXPECT_EQ(test, device.window_start_pfn, 272UL);
	KUNIT_EXPECT_EQ(test, device.valid_start_pfn, 272UL);
	KUNIT_EXPECT_EQ(test, device.valid_end_pfn, 320UL);
}

static void cpd_test_explicit_base(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();

	device.requested_start_pfn = 240;
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), -EINVAL);
	device.requested_start_pfn = 258;
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), -EINVAL);
	device.requested_start_pfn = 336;
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), -EINVAL);

	device.requested_start_pfn = 256;
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), 0);
	KUNIT_EXPECT_EQ(test, device.valid_start_pfn, 258UL);
	device.requested_start_pfn = 320;
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), 0);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 1U);
	KUNIT_EXPECT_EQ(test, device.valid_start_pfn, 320UL);
}

static void cpd_test_partial_granules(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();
	unsigned long pages = SZ_2M >> PAGE_SHIFT;
	struct cpd_window window;

	device.start_pfn = pages + 1;
	device.end_pfn = 5 * pages - 1;
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 21), 16), 0);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 1U);
	window = cpd_window_range(&device, device.window_start_pfn);
	KUNIT_EXPECT_EQ(test, window.valid_start_pfn, 2 * pages);
	KUNIT_EXPECT_EQ(test, window.valid_end_pfn, 4 * pages);
	KUNIT_EXPECT_EQ(test, cpd_window_bit(&window, 4 * pages - 1), 3UL);

	device.end_pfn = 3 * pages - 1;
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 21), 16), -EINVAL);
}

static void cpd_test_aligned_end(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();

	device.start_pfn = 256;
	device.end_pfn = 320;
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), 0);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 4U);
	KUNIT_EXPECT_EQ(test, device.valid_start_pfn, device.start_pfn);
	KUNIT_EXPECT_EQ(test, device.valid_end_pfn, device.end_pfn);
}

static void cpd_test_end_overflow(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();

	device.end_pfn = ULONG_MAX;
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 12), 16), -EOVERFLOW);
}

static void cpd_test_reconfigure(struct kunit *test)
{
	struct cpd_device device = cpd_test_device();
	u64 mask = GENMASK_ULL(63, 12);

	/* A device smaller than the default window still has a usable log. */
	KUNIT_ASSERT_EQ(test, cpd_init_windows(&device), 0);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 1U);
	KUNIT_EXPECT_EQ(test, device.window_start_pfn, 0UL);

	/* Recompute the automatic base when the window size changes. */
	KUNIT_ASSERT_EQ(test, cpd_update_windows(&device, mask, 16), 0);
	KUNIT_EXPECT_EQ(test, device.window_start_pfn, 256UL);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 5U);

	/* No complete 2 MiB granule fits. Keep the previous layout. */
	KUNIT_EXPECT_EQ(test, cpd_update_windows(&device, GENMASK_ULL(63, 21), 16), -EINVAL);
	KUNIT_EXPECT_EQ(test, device.page_mask, mask);
	KUNIT_EXPECT_EQ(test, device.window_start_pfn, 256UL);
	KUNIT_EXPECT_EQ(test, device.valid_start_pfn, 258UL);
	KUNIT_EXPECT_EQ(test, device.valid_end_pfn, 322UL);
	KUNIT_EXPECT_EQ(test, device.nr_windows, 5U);
}

static struct kunit_case cpd_window_cases[] = {
	KUNIT_CASE(cpd_test_edges),
	KUNIT_CASE(cpd_test_full_windows_only),
	KUNIT_CASE(cpd_test_explicit_base),
	KUNIT_CASE(cpd_test_partial_granules),
	KUNIT_CASE(cpd_test_aligned_end),
	KUNIT_CASE(cpd_test_end_overflow),
	KUNIT_CASE(cpd_test_reconfigure),
	{}
};

static struct kunit_suite cpd_window_suite = {
	.name = "cpd-window",
	.test_cases = cpd_window_cases,
};

kunit_test_suite(cpd_window_suite);
