# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(pack
  C pack.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES pack_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES pack_p4pie.S
  BACKEND S31PIE CAP ZDSP_CAP_PIE_V2P2 SOURCES pack_s31pie.c pack_s31pie.S)
