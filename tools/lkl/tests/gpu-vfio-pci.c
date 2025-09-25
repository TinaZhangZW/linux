// SPDX-License-Identifier: GPL-2.0
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <time.h>
#include <stdlib.h>
#include <stdint.h>
#include <lkl.h>
#include <lkl_host.h>
#include <sys/stat.h>
#include <fcntl.h>

#include "test.h"
#include "cla.h"

static struct {
	int printk;
	const char *pciname;
} cla;

struct cl_arg args[] = {
	{ "pciname", 'n', "PCI device name (as %x:%x:%x.%x format)", 1,
	  CL_ARG_STR, &cla.pciname },
	{ 0 },
};
static char bootparams[128];
struct lkl_dir *dir;

static int lkl_test_opendir(void)
{
	int err;

	dir = lkl_opendir("/dev/dri/card0", &err);

	lkl_test_logf("lkl_opendir(%s) = %d %s\n", "/dev/dri/card0", err,
		      lkl_strerror(err));

	if (err == 0)
		return TEST_SUCCESS;

	return TEST_FAILURE;
}

LKL_TEST_CALL(closedir, lkl_closedir, 0, dir);
LKL_TEST_CALL(start_kernel, lkl_start_kernel, 0, bootparams);
LKL_TEST_CALL(stop_kernel, lkl_sys_halt, 0);


struct lkl_test tests[] = {
	LKL_TEST(start_kernel),	
    LKL_TEST(opendir),
	LKL_TEST(closedir),
	LKL_TEST(stop_kernel),
};

int main(int argc, const char **argv)
{
	int ret;

	if (parse_args(argc, argv, args) < 0)
		return -1;

	snprintf(bootparams, sizeof(bootparams),
		 "mem=100M loglevel=8 lkl_pci=vfio%s", cla.pciname);

	lkl_host_ops.print = lkl_test_log;

	if (lkl_init(&lkl_host_ops) < 0) {
		printf("%s\n", lkl_test_get_log());
		return 1;
	}

	ret = lkl_test_run(tests, sizeof(tests) / sizeof(struct lkl_test),
			"gpu-vfio-pci");

	lkl_cleanup();

	return ret;
}