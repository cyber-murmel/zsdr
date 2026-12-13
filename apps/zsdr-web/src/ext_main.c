/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * zsdr-web as an extension of the multiapp host's web build (apps/multiapp, CONFIG_MULTIAPP_WEB): the host owns the
 * HTTP service, the port and the drive, and serves /zsdr-web/info and /zsdr-web/iq from the callbacks registered here
 * (multiapp/web.h). main.c is the standalone image's front end of the same app (app.h).
 */

#include <errno.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <multiapp/main_gate.h>
#include <multiapp/web.h>

#include "app.h"

LOG_MODULE_REGISTER(zsdr_web, LOG_LEVEL_INF);

static const struct multiapp_web_app web_app = {
	.name = "zsdr_web",
	.info = zsdr_web_info,
	.ws_accept = zsdr_web_accept,
	.in_use = zsdr_web_in_use,
};

/* main() has run to its end: a stop that came earlier would find nothing set up yet, and main() would then set it up */
static atomic_t main_finished;

static int bring_up(void)
{
	int ret;

	(void)zsdr_web_start();
	ret = multiapp_web_register(&web_app);
	if (ret != 0) {
		LOG_ERR("web callbacks: %d", ret);
		return ret;
	}
	LOG_INF("zsdr-web up as an extension");
	return 0;
}

int main(void)
{
	int ret = bring_up();

	multiapp_main_done(&main_finished);
	return ret;
}

/*
 * The host has removed the callbacks before this call and waited for the running ones, so unregistering returns 0 at
 * once; it stays for a host that does not (then it removes them and waits itself).
 */
int multiapp_app_stop(void)
{
	int ret = multiapp_main_wait(&main_finished);

	if (ret != 0) {
		return ret;
	}
	ret = multiapp_web_unregister(&web_app);

	if (ret != 0) {
		return ret;
	}
	return zsdr_web_stop();
}
