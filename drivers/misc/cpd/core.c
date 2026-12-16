// SPDX-License-Identifier: GPL-2.0-only
#include <linux/kobject.h>
#include <linux/module.h>

#include "internal.h"

struct kobject *cpd_root;

static int __init cpd_init(void)
{
	struct kobject *root;

	if (!mm_kobj)
		return -ENODEV;

	root = kobject_create_and_add("cpd", mm_kobj);
	if (!root)
		return -ENOMEM;

	/* Publish the initialized parent to registering providers. */
	smp_store_release(&cpd_root, root);
	return 0;
}

static void __exit cpd_exit(void)
{
	kobject_del(cpd_root);
	kobject_put(cpd_root);
}

module_init(cpd_init);
module_exit(cpd_exit);

MODULE_DESCRIPTION("Cold page detection core");
MODULE_LICENSE("GPL");
