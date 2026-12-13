# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(pow
  C pow.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES pow_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES pow_p4pie.S
  BACKEND S31PIE CAP ZDSP_CAP_PIE_V2P2 SOURCES pow_s31pie.c pow_s31pie.S
  DEPENDS core)
