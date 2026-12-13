# SPDX-License-Identifier: GPL-3.0-or-later
"""The tests that switch the running app (MicroPython's, test_multiapp_s31.py) run after all others in a
module: an app switch is a reboot, and the board's default app comes back with the last of them."""


def pytest_configure(config):
    config.addinivalue_line("markers", "resets: the watchdog resets the board on purpose; runs last")
    config.addinivalue_line("markers", "switches_app: reboots the board into another app; runs last")


def pytest_collection_modifyitems(config, items):
    marks = ("switches_app", "resets")
    plain = [i for i in items if all(i.get_closest_marker(m) is None for m in marks)]
    last = [i for i in items if any(i.get_closest_marker(m) is not None for m in marks)]
    items[:] = plain + last
