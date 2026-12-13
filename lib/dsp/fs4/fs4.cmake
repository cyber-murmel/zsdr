# SPDX-License-Identifier: GPL-3.0-or-later

zdsp_module(fs4
  C fs4.c
  BACKEND S3PIE CAP ZDSP_CAP_PIE_S3 SOURCES fs4_s3pie.S
  BACKEND P4PIE CAP ZDSP_CAP_PIE_V2P1 SOURCES fs4_p4pie.S)
