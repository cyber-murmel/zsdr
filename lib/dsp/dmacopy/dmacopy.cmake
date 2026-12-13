# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(dmacopy
  C dmacopy.c
  BACKEND GDMA CAP ZDSP_DMACOPY_GDMA SOURCES dmacopy_gdma.c)
