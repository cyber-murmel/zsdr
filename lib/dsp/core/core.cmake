# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(core
  C core.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES core_s3pie.c core_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES core_p4pie.c core_p4pie.S
  BACKEND S31PIE CAP ZDSP_CAP_PIE_V2P2 SOURCES core_s31pie.c core_s31pie.S)
