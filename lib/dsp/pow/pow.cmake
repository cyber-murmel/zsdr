# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(pow
  C pow.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES pow_s3pie.S
  DEPENDS core)
