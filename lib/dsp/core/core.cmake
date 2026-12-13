# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(core
  C core.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES core_s3pie.c)
