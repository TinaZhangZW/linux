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
#include <drm/drm.h>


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
	struct lkl_dir *dir = lkl_opendir("/dev", &err);

	lkl_test_logf("lkl_opendir(%s) = %d %s\n", "/dev", err, lkl_strerror(err));

	if (err != 0 || !dir)
		return TEST_FAILURE;

	// Ensure /dev/dri exists
	err = lkl_sys_mkdir("/dev/dri", 0755);
	if (err && err != -LKL_EEXIST) {
		lkl_test_logf("Failed to mkdir /dev/dri: %d %s\n", err, lkl_strerror(err));
		lkl_closedir(dir);
		return TEST_FAILURE;
	}

	// Create /dev/dri/card0 with major=226 (DRM), minor=0
	int major = 226, minor = 0;
	unsigned long dev = LKL_MKDEV(major, minor);
	err = lkl_sys_mknod("/dev/dri/card0", LKL_S_IFCHR | 0666, dev);
	if (err && err != -LKL_EEXIST) {
		lkl_test_logf("Failed to mknod /dev/dri/card0: %d %s\n", err, lkl_strerror(err));
		lkl_closedir(dir);
		return TEST_FAILURE;
	}

	// Dump all files in /dev
	struct lkl_linux_dirent64 *entry;
	while ((entry = lkl_readdir(dir)) != NULL) {
		lkl_test_logf("Found: %s\n", entry->d_name);
	}

	lkl_closedir(dir);

	// Test opening /dev/dri/card0
	long fd = lkl_sys_open("/dev/dri/card0", LKL_O_RDWR, 0);
	err = (fd < 0) ? fd : 0;
	lkl_test_logf("lkl_sys_open(%s) = %ld, err = %d %s\n",
		      "/dev/dri/card0", fd, err, lkl_strerror(err));
	if (err == 0 && fd >= 0) {
		lkl_sys_close(fd);
		return TEST_SUCCESS;
	}

	return TEST_FAILURE;
}

#define LKL_MAP_SHARED	0x01		/* Share changes */
static int lkl_test_draw(void)
{
    long fd = lkl_sys_open("/dev/dri/card0", LKL_O_RDWR, 0);
    int err = (fd < 0) ? fd : 0;
    lkl_test_logf("lkl_sys_open(%s) = %ld, err = %d %s\n",
                  "/dev/dri/card0", fd, err, lkl_strerror(err));
    if (err != 0)
        return TEST_FAILURE;

    // 1. Create dumb buffer
    struct drm_mode_create_dumb create = {0};
    create.width = 128;
    create.height = 128;
    create.bpp = 32; // 32 bits per pixel (RGBA)
    long ret = lkl_sys_ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, (unsigned long)&create);
    lkl_test_logf("DRM_IOCTL_MODE_CREATE_DUMB returned %ld\n", ret);
    if (ret < 0) {
        lkl_sys_close(fd);
        return TEST_FAILURE;
    }

    // 2. Map dumb buffer
    struct drm_mode_map_dumb map = {0};
    map.handle = create.handle;
    ret = lkl_sys_ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, (unsigned long)&map);
    lkl_test_logf("DRM_IOCTL_MODE_MAP_DUMB returned %ld, offset=%llx\n", ret, map.offset);
    if (ret < 0) {
        lkl_sys_close(fd);
        return TEST_FAILURE;
    }

    // 3. mmap the buffer
    void *buf = (void *)lkl_sys_mmap(NULL, create.size, LKL_PROT_READ | LKL_PROT_WRITE,
                                     LKL_MAP_SHARED, fd, map.offset);
    if ((long)buf < 0) {
        lkl_test_logf("lkl_sys_mmap failed: %ld\n", (long)buf);
        lkl_sys_close(fd);
        return TEST_FAILURE;
    }

    // 4. Fill buffer with a color (e.g., blue)
    uint32_t *pixels = (uint32_t *)buf;
    for (uint32_t i = 0; i < (create.size / 4); i++)
        pixels[i] = 0xff0000ff; // RGBA: blue
    sleep(3);
    lkl_test_logf("Filled dumb buffer with blue pixels\n");

    // 5. Unmap and cleanup
    lkl_sys_munmap((unsigned long)buf, create.size);
    lkl_sys_close(fd);
    return TEST_SUCCESS;
}

LKL_TEST_CALL(closedir, lkl_closedir, 0, dir);
LKL_TEST_CALL(start_kernel, lkl_start_kernel, 0, bootparams);
LKL_TEST_CALL(stop_kernel, lkl_sys_halt, 0);


struct lkl_test tests[] = {
	LKL_TEST(start_kernel),
	LKL_TEST(opendir),
	LKL_TEST(draw),
	LKL_TEST(closedir),
	LKL_TEST(stop_kernel),
};

int main(int argc, const char **argv)
{
	int ret;

	if (parse_args(argc, argv, args) < 0)
		return -1;

	snprintf(bootparams, sizeof(bootparams),
		 "mem=1024M loglevel=8 drm.debug=0x1ff lkl_pci=vfio%s", cla.pciname);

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

