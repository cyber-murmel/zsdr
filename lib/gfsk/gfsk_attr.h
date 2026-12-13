/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Placement of the GFSK modem's code by usage category (zsdr_place.h; the application's rules in
 * its place.h). GFSK_HOT(cat, fn): a function placed by its category and never inlined into a
 * caller placed elsewhere; on the host, plain code. Same expansion as the Ubertooth app's UBT_HOT.
 */

#ifndef GFSK_ATTR_H_
#define GFSK_ATTR_H_

#include <zsdr/zsdr_place.h>

#if defined(__ZEPHYR__)
#define GFSK_HOT(cat, fn) ZSDR_CODE(cat, fn) __attribute__((noinline))
#else
#define GFSK_HOT(cat, fn)
#endif

#endif /* GFSK_ATTR_H_ */
