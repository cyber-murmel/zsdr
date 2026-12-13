# SPDX-License-Identifier: GPL-3.0-or-later
"""Stdin-driven shell console of the zsdr-web board's UART0, run on the ROC (shipped there by zsdr_web_board.py).

Opens the port once (this POWERON-resets the board), waits for the shell prompt, prints READY, then for each stdin
line sends it as a shell command and prints its output followed by a line holding END. Not run on the host."""

import re
import select
import sys
import time

import serial

PORT = ("/dev/serial/by-id/usb-Silicon_Labs_CP2102N_USB_to_UART_Bridge_Controller_8669ee5bbcbcf01193570a7148e9de0f"
        "-if00-port0")
PROMPT = "uart:~$"
BOOT_S = 6.0
PROMPT_WAIT_S = 40.0
CMD_WAIT_S = 10.0
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


def read_until_prompt(port, wait_s, nudge=False):
    """Text received until it ends in the prompt (a CR is sent now and then when nudge is set), or after wait_s."""
    out, end, last_nudge = "", time.time() + wait_s, 0.0
    while time.time() < end:
        out += ANSI.sub("", port.read(4096).decode("utf-8", "replace")).replace("\r", "")
        if out.rstrip().endswith(PROMPT):
            break
        if nudge and time.time() - last_nudge > 2.0:
            port.write(b"\r")
            last_nudge = time.time()
    return out


def main():
    port = serial.Serial()
    port.port, port.baudrate, port.timeout, port.dtr, port.rts = PORT, 115200, 0.2, False, False
    port.open()
    time.sleep(BOOT_S)
    read_until_prompt(port, PROMPT_WAIT_S, nudge=True)
    print("READY", flush=True)
    while True:
        if not select.select([sys.stdin], [], [], 1.0)[0]:
            continue
        cmd = sys.stdin.readline()
        if not cmd:
            return
        port.reset_input_buffer()
        port.write(cmd.strip().encode() + b"\r")
        sys.stdout.write(read_until_prompt(port, CMD_WAIT_S) + "\nEND\n")
        sys.stdout.flush()


if __name__ == "__main__":
    main()
