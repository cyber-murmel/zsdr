# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(pack
  C pack.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES pack_s3pie.S)
