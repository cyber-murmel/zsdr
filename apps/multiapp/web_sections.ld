/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The resources of the HTTP service (src/web.c), an iterable section the server walks.
 */
#include <zephyr/linker/iterable_sections.h>

ITERABLE_SECTION_ROM(http_resource_desc_web_service, Z_LINK_ITERABLE_SUBALIGN)
