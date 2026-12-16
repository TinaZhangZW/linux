// SPDX-License-Identifier: GPL-2.0-only
/* Run in the initial PID namespace with CPD administration enabled. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <sched.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest.h"

#define TARGETS "/sys/kernel/mm/cpd/cpd[0-9]*/targets"

static int update_pid(const char *dir, const char *op, pid_t pid)
{
	char path[PATH_MAX];
	char buf[32];
	int fd, len, ret;

	len = snprintf(buf, sizeof(buf), "%d", pid);
	snprintf(path, sizeof(path), "%s/%s", dir, op);
	fd = open(path, O_WRONLY);
	if (fd < 0)
		return -errno;

	ret = write(fd, buf, len);
	if (ret < 0)
		ret = -errno;
	else
		ret = ret == len ? 0 : -EIO;
	close(fd);
	return ret;
}

static int child_passed(pid_t child)
{
	int status;

	return child > 0 && waitpid(child, &status, 0) == child &&
	       WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static int target_exit(const char *dir)
{
	char path[PATH_MAX];
	pid_t child = fork();
	int i;

	if (!child) {
		if (update_pid(dir, "add_pid", getpid()))
			_exit(1);
		snprintf(path, sizeof(path), "%s/%d", dir, getpid());
		_exit(access(path, F_OK) != 0);
	}
	if (!child_passed(child))
		return 0;

	/* The notifier schedules asynchronous removal of the directory. */
	snprintf(path, sizeof(path), "%s/%d", dir, child);
	for (i = 0; i < 2000; i++) {
		if (access(path, F_OK))
			return errno == ENOENT;
		usleep(1000);
	}
	return 0;
}

static int target_isolation(const char *a, const char *b)
{
	pid_t pid = getpid();
	int ok = 0;

	if (update_pid(a, "add_pid", pid))
		return 0;
	if (!update_pid(b, "add_pid", pid)) {
		ok = !update_pid(a, "remove_pid", pid);
		ok &= update_pid(a, "remove_pid", pid) == -ENOENT;
		ok &= !update_pid(b, "remove_pid", pid);
		if (ok)
			return 1;
	}
	update_pid(a, "remove_pid", pid);
	return 0;
}

int main(void)
{
	glob_t devices = {};
	const char *dir;
	pid_t child;

	ksft_print_header();
	if (glob(TARGETS, 0, NULL, &devices) || access(devices.gl_pathv[0], W_OK))
		ksft_exit_skip("Enable a CPD device and run as root\n");

	dir = devices.gl_pathv[0];
	ksft_set_plan(3);
	if (devices.gl_pathc < 2)
		ksft_test_result_skip("Enable two CPD devices to check isolation\n");
	else
		ksft_test_result(target_isolation(dir, devices.gl_pathv[1]),
				 "Register and remove the same PID independently\n");
	ksft_test_result(target_exit(dir), "Remove a target on exit\n");

	if (unshare(CLONE_NEWPID)) {
		ksft_test_result_skip("Cannot create a PID namespace: %m\n");
	} else {
		child = fork();
		if (!child) {
			if (update_pid(dir, "add_pid", getpid()) != -EPERM)
				_exit(1);
			_exit(update_pid(dir, "remove_pid", getpid()) != -EPERM);
		}
		ksft_test_result(child_passed(child), "Reject namespace-local PIDs\n");
	}
	globfree(&devices);
	ksft_finished();
}
