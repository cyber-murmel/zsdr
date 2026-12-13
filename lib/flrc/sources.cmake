# SPDX-License-Identifier: GPL-3.0-or-later
#
# The FLRC / SX1280 GFSK framers' source, for the applications that compile it into their own
# target. It needs lib/gfsk's GFSK_RATE_SOURCES (and GFSK_MODX_SOURCES to transmit).

set(FLRC_SOURCES ${CMAKE_CURRENT_LIST_DIR}/flrc_phy.c ${CMAKE_CURRENT_LIST_DIR}/flrc_fec.c)

# The transmitter (flrc_tx.h): needs lib/gfsk's GFSK_MODX_SOURCES.
set(FLRC_TX_SOURCES ${CMAKE_CURRENT_LIST_DIR}/flrc_tx.c)
