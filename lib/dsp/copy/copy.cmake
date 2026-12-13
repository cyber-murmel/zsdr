# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(copy
  C copy.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES copy_s3pie.S
  DEPENDS core)
