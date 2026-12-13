# SPDX-License-Identifier: GPL-3.0-or-later
"""Host plumbing shared by the capture tools of the radio apps (apps/lora/tools/lora_cap.py, later
apps/flrc/tools/flrc_cap.py): the serial shell of the S3's USB CDC-ACM console (shell), the RF
switch on the C5's REPL (rfswitch), capture files, PER counting and CSV (capture) and the
crystal calibration arithmetic (txcal). Nothing here knows an app's commands or frames: the shell
root (`slora`, `sflrc`) and the app's patterns are parameters.

A tool imports it with the path of its own file: sys.path.insert(0, <repo>/scripts)."""
