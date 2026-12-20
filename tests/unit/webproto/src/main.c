/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The shared name and the redirect to the board's own name (apps/multiapp/src/webproto.h). */

#include <zephyr/ztest.h>

#include "webproto.h"

ZTEST_SUITE(webproto_shared, NULL, NULL, NULL, NULL, NULL);

ZTEST(webproto_shared, test_shared_name_matches)
{
	zassert_true(webproto_is_shared_name("zsdr.local"));
	zassert_true(webproto_is_shared_name("ZSDR.Local"));
	zassert_true(webproto_is_shared_name("zsdr.local:80"));
	zassert_true(webproto_is_shared_name("zsdr.local:8080"));
}

ZTEST(webproto_shared, test_renamed_shared_name_matches)
{
	zassert_true(webproto_is_shared_name("zsdr-2.local"));
	zassert_true(webproto_is_shared_name("ZSDR-12.local:8080"));
	zassert_true(webproto_is_shared_name("zsdr-99999.local"));
}

ZTEST(webproto_shared, test_look_alikes_do_not_match)
{
	static const char *const hosts[] = {
		"zsdr.local.evil", "zsdr.local.", "evil.zsdr.local", "xzsdr.local", "zsdr.locale",
		"zsdr", "zsdr.localx", "zsdr.local:", "zsdr.local:80x", "zsdr.local:1:2",
		"zsdr.local evil", "zsdr0123456789ab.local", "[zsdr.local]", " zsdr.local", "",
		"zsdr-.local", "zsdr-x.local", "zsdr-02.local", "zsdr--2.local", "zsdr-2.local.evil",
		"zsdr-2x.local", "zsdr-123456.local", "zsdr-0.local", "zsdr-2", "zsdr-2.local:x",
	};

	for (size_t i = 0; i < ARRAY_SIZE(hosts); i++) {
		zassert_false(webproto_is_shared_name(hosts[i]), "%s", hosts[i]);
	}
	zassert_false(webproto_is_shared_name(NULL));
}

ZTEST(webproto_shared, test_shared_name_is_not_an_own_name)
{
	/* Only "/" may be answered for it (a redirect); every other path stays a 403. The volatile keeps gcc from
	 * folding the call and warning about the branch it proves dead (host + own_len past this literal).
	 */
	static const char *volatile host = "zsdr.local";

	zassert_false(webproto_host_ok(host, "zsdr0123456789ab"));
}

ZTEST(webproto_shared, test_location_is_the_own_name)
{
	char location[64];

	zassert_equal(webproto_shared_location(location, sizeof(location), "zsdr0123456789ab"),
		      (int)strlen("http://zsdr0123456789ab.local/"));
	zassert_str_equal(location, "http://zsdr0123456789ab.local/");
}

ZTEST(webproto_shared, test_location_needs_room_for_its_end)
{
	char location[64];
	const int length = (int)strlen("http://zsdr0123456789ab.local/");

	zassert_equal(webproto_shared_location(location, length + 1, "zsdr0123456789ab"), length);
	zassert_equal(webproto_shared_location(location, length, "zsdr0123456789ab"), -ENOSPC);
	zassert_equal(webproto_shared_location(location, 0, "zsdr0123456789ab"), -ENOSPC);
}

ZTEST(webproto_shared, test_location_refuses_names_that_are_not_a_host_label)
{
	static const char *const names[] = {
		NULL, "", "zsdr\r\nSet-Cookie: a=b", "zsdr/evil", "zsdr evil", "zsdr:80", "zsdr.evil",
		"-zsdr", "zsdr@evil",
	};
	char location[64];

	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		zassert_equal(webproto_shared_location(location, sizeof(location), names[i]),
			      -EINVAL, "%s", names[i] != NULL ? names[i] : "NULL");
	}
}
