# SPDX-License-Identifier: GPL-3.0-or-later

# Plain C: no backend. design_pfb.c and design_chancap.c are the callers' own flags: the code they came
# from was built with multiply-adds fused, the rest of the module is not.
zdsp_module(design
  C design.c design_pfb.c design_chancap.c
  OPTIONS design_pfb.c -O2 -ffp-contract=fast
  OPTIONS design_chancap.c -O3 -ffp-contract=fast)
