/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Test app of the web build (CONFIG_MULTIAPP_WEB_TEST) that never starts: it declares a stack (CMakeLists.txt) that
 * the host cannot give, so that the start fails after the load (entry_find() in src/apps.c). Tests that a failed start
 * is remembered and shown (/apps "error").
 */

#include <zephyr/sys/printk.h>

int main(void)
{
	printk("failtest: this line is never reached\n");
	return 0;
}
