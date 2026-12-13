# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(fe
  C fe.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES fe_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES fe_p4pie.S
  DEPENDS core)
