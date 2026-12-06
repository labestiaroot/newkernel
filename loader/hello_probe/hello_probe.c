// SPDX-License-Identifier: GPL-2.0-only
/*
 * hello_probe.c - Stage 0 vermagic and CONFIG_MODVERSIONS probe for SP-16
 *
 * Validates that an out-of-tree kernel module built against the reconstructed
 * 3.0.101 kbuild tree matches the stock TORAIZ SP-16 kernel vermagic,
 * __kcrctab symbol CRCs, and struct module ABI with zero peripheral I/O.
 */

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/cpumask.h>
#include <asm/page.h>

static int __init hello_probe_init(void)
{
	printk(KERN_INFO "sp16_hello_probe: loaded on 3.0.101 (online_cpus=%u, PAGE_OFFSET=0x%lx)\n",
	       num_online_cpus(), (unsigned long)PAGE_OFFSET);
	return 0;
}

static void __exit hello_probe_exit(void)
{
	printk(KERN_INFO "sp16_hello_probe: unloaded cleanly\n");
}

module_init(hello_probe_init);
module_exit(hello_probe_exit);

MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("newkernel");
MODULE_DESCRIPTION("TORAIZ SP-16 Stage 0 vermagic and modversions probe");
