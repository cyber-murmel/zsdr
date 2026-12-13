# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(rs
  C rs.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES rs_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES rs_p4pie.S
  DEPENDS core)
