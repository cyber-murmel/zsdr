# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/web/vrt_49_2.html (the page of the vrt_49_2 app in the web build) in headless Chromium (Playwright)
against a mock of the board's /apps and /vrt_49_2/info: the state, the board's address in the commands and the Copy
buttons, Exit, the start when the page is opened, the 409 question and a board that gives no state.

Run it like test_multiapp_web_page.py (its docstring has the command). Without Playwright the tests are skipped.
"""

import json
import re

import pytest

from conftest import REPO

pytest.importorskip("playwright")
from playwright.sync_api import sync_playwright  # noqa: E402

from test_multiapp_web_page import Board, app_entry  # noqa: E402

PAGE = (REPO / "apps/multiapp/web/vrt_49_2.html").read_text()
ORIGIN = "http://board.test"
WAIT_MS = 6000
ADDRESS = "192.0.2.10"

# what the page's copy button selects: the fallback of a page without a secure context is a textarea and execCommand
RECORD_COPIES = """
window.__copied = [];
HTMLTextAreaElement.prototype.select = function () { window.__copied.push(this.value); };
document.execCommand = function () { return true; };
"""


def info_body(**changes):
    body = {"address": ADDRESS, "control_port": 4992, "subscriber": None, "subscriber_port": 0, "rate_hz": 20000000,
            "frequency_hz": 2437000000, "gain": -1, "streaming": False, "dropped_samples": 0}
    body.update(changes)
    return body


class VrtBoard(Board):
    def __init__(self):
        super().__init__()
        self.apps = [app_entry("vrt_49_2", state="running"), app_entry("zsdr_web", url="/zsdr-web/")]
        self.info_status = 200
        self.info = info_body()
        self.requested = []

    def handle_info(self, route):
        if self.info_status != 200:
            route.fulfill(status=self.info_status, content_type="application/json", body="{}")
            return
        route.fulfill(status=200, content_type="application/json", body=json.dumps(self.info))


@pytest.fixture(scope="module")
def browser():
    with sync_playwright() as pw:
        try:
            chromium = pw.chromium.launch()
        except Exception as error:  # no browser in this environment
            pytest.skip(f"no Chromium for Playwright: {error}")
        yield chromium
        chromium.close()


@pytest.fixture
def make_board(browser):
    contexts = []

    def make(**app_changes):
        state = VrtBoard()
        state.get_by_name("vrt_49_2").update(app_changes)
        context = browser.new_context(viewport={"width": 360, "height": 640})
        contexts.append(context)
        page = context.new_page()
        page.add_init_script(RECORD_COPIES)
        page.on("request", lambda request: state.requested.append(request.url))
        page.route(f"{ORIGIN}/vrt_49_2/", lambda route: route.fulfill(status=200, content_type="text/html", body=PAGE))
        page.route(f"{ORIGIN}/vrt_49_2/info", state.handle_info)
        page.route(f"{ORIGIN}/apps", state.handle_apps)
        page.route(f"{ORIGIN}/apps/*", state.handle_post)
        page.route(f"{ORIGIN}/", lambda route: route.fulfill(status=200, content_type="text/html",
                                                              body="<title>list</title>"))
        state.page = page
        page.goto(f"{ORIGIN}/vrt_49_2/")
        return state

    yield make
    for context in contexts:
        context.close()


def command_texts(page):
    return page.locator(".command pre").all_inner_texts()


def test_state_is_shown_from_the_info_of_the_board(make_board):
    board = make_board()
    board.info = info_body(subscriber="192.0.2.99", subscriber_port=41000, dropped_samples=1440)
    page = board.page
    page.wait_for_selector("#i-subscriber:has-text('192.0.2.99 port 41000')", timeout=WAIT_MS)
    assert page.locator("#i-address").inner_text() == ADDRESS
    assert page.locator("#i-port").inner_text() == "4992"
    assert page.locator("#i-rate").inner_text() == "20 MS/s"
    assert page.locator("#i-frequency").inner_text() == "2.437 GHz"
    assert page.locator("#i-dropped").inner_text() == "1440"
    assert page.locator("#appstate").inner_text() == "Running"


def test_the_commands_carry_the_address_of_the_board(make_board):
    board = make_board()
    board.page.wait_for_selector(f".command pre:has-text('vrt={ADDRESS}')", timeout=WAIT_MS)
    texts = command_texts(board.page)
    assert not any("@ADDR@" in text or "<board address>" in text for text in texts)
    joined = "\n".join(texts)
    for wanted in (f"vrt_source(\"{ADDRESS}\"", f"vrt_pipe.py {ADDRESS} -r 40e6", f"soapy=0,driver=zsdr,vrt={ADDRESS}",
                   f"SoapySDRUtil --probe=\"driver=zsdr,vrt={ADDRESS}\"", "net.core.rmem_max=134217728"):
        assert wanted in joined


def test_without_an_address_the_commands_say_so_instead_of_inventing_one(make_board):
    board = make_board()
    board.info = info_body(address="")
    board.page.wait_for_selector("#i-address:has-text('none yet')", timeout=WAIT_MS)
    assert any("<board address>" in text for text in command_texts(board.page))


def test_copy_gives_the_text_of_its_command_and_says_so(make_board):
    board = make_board()
    page = board.page
    page.wait_for_selector(f".command pre:has-text('vrt={ADDRESS}')", timeout=WAIT_MS)
    texts = command_texts(page)
    index = next(k for k, text in enumerate(texts) if text.startswith("nix-shell") and "vrt_pipe.py" in text)
    page.get_by_role("button", name=f"Copy command {index + 1}").click()
    assert page.evaluate("window.__copied") == [texts[index]]
    page.wait_for_selector(f"button[aria-label='Copy command {index + 1}']:has-text('Copied')")


def test_every_command_has_its_own_copy_button(make_board):
    page = make_board().page
    page.wait_for_selector(".command pre")
    assert page.locator(".command button").count() == page.locator(".command").count() > 5


def test_exit_stops_the_app_with_the_header_and_goes_to_the_list(make_board):
    board = make_board()
    board.page.get_by_role("button", name="Exit vrt_49_2").click()
    board.page.wait_for_url(f"{ORIGIN}/", timeout=WAIT_MS)
    assert board.posts == [("stop", {"app": "vrt_49_2", "force": False}, "1")]


def test_exit_asks_when_another_host_is_subscribed(make_board):
    board = make_board()
    board.post_status = lambda body: 202 if body["force"] else 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.99"}}
    dialogs = []
    board.page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.accept()))
    board.page.get_by_role("button", name="Exit vrt_49_2").click()
    board.page.wait_for_url(f"{ORIGIN}/", timeout=WAIT_MS)
    assert len(dialogs) == 1 and "192.0.2.99" in dialogs[0]
    assert [post[1]["force"] for post in board.posts] == [False, True]


def test_exit_declined_stays_on_the_page(make_board):
    board = make_board()
    board.post_status = 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.99"}}
    board.page.on("dialog", lambda dialog: dialog.dismiss())
    board.page.get_by_role("button", name="Exit vrt_49_2").click()
    board.page.wait_for_selector("text=Left as it was")
    assert board.page.url == f"{ORIGIN}/vrt_49_2/"


def test_opening_the_page_starts_the_app_when_nothing_else_is_in_use(make_board):
    board = make_board(state="stopped")
    board.page.wait_for_selector("#appstate:has-text('Running')", timeout=WAIT_MS)
    assert board.posts == [("run", {"app": "vrt_49_2", "force": False}, "1")]


def test_opening_the_page_asks_first_when_another_app_is_in_use(make_board):
    board = make_board(state="stopped")
    board.get_by_name("zsdr_web").update(state="running", in_use=True, user="192.0.2.77")
    board.post_status = lambda body: 202 if body["force"] else 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.77"}}
    dialogs = []
    board.page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.accept()))
    board.page.wait_for_selector("#appstate:has-text('Running')", timeout=WAIT_MS)
    assert len(dialogs) == 1 and "192.0.2.77" in dialogs[0]
    assert [post[1]["force"] for post in board.posts] == [False, True]


def test_declining_the_question_leaves_the_other_app_and_asks_only_once(make_board):
    board = make_board(state="stopped")
    board.get_by_name("zsdr_web").update(state="running", in_use=True, user="192.0.2.77")
    board.post_status = 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.77"}}
    dialogs = []
    board.page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.dismiss()))
    board.page.wait_for_selector("text=Left as it was", timeout=WAIT_MS)
    board.page.wait_for_timeout(3500)
    assert len(dialogs) == 1 and len(board.posts) == 1
    assert board.page.get_by_role("button", name="Start vrt_49_2").is_visible()


def test_an_app_stopped_from_outside_is_not_started_again_by_the_open_page(make_board):
    board = make_board()
    board.page.wait_for_selector("#appstate:has-text('Running')", timeout=WAIT_MS)
    board.get_by_name("vrt_49_2")["state"] = "stopped"
    board.page.wait_for_selector("#start:visible", timeout=WAIT_MS)
    board.page.wait_for_timeout(3500)
    assert board.posts == []


def test_the_other_app_started_from_outside_does_not_bring_the_page_back_to_life(make_board):
    board = make_board()
    board.page.wait_for_selector("#appstate:has-text('Running')", timeout=WAIT_MS)
    board.get_by_name("vrt_49_2")["state"] = "stopped"
    board.get_by_name("zsdr_web")["state"] = "running"
    board.page.wait_for_selector("#start:visible", timeout=WAIT_MS)
    board.page.wait_for_timeout(3500)
    assert board.posts == []


def test_a_late_stopped_answer_during_exit_does_not_start_the_app(make_board):
    board = make_board(state="stopped", error="x")  # no automatic start: the page has not tried yet
    board.page.wait_for_selector("#appstate", timeout=WAIT_MS)
    board.page.evaluate("leaving = true; startTried = false; lastApp.error = ''; follow();")
    board.page.wait_for_timeout(1500)
    assert board.posts == []


def test_a_failed_start_is_shown_and_not_tried_again_by_itself(make_board):
    board = make_board(state="stopped", error="not enough memory to load the app")
    board.page.wait_for_selector("text=Last attempt failed: not enough memory to load the app.", timeout=WAIT_MS)
    board.page.wait_for_timeout(3500)
    assert board.posts == []


def test_a_busy_board_with_a_bare_409_is_asked_again_without_a_question(make_board):
    board = make_board(state="stopped")
    board.post_status = lambda body: 409 if len(board.posts) < 3 else 202
    board.post_body = {409: None}
    dialogs = []
    board.page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.dismiss()))
    board.page.wait_for_selector("#appstate:has-text('Running')", timeout=WAIT_MS)
    assert dialogs == [] and len(board.posts) == 3


@pytest.mark.parametrize("status", [503, 500])
def test_a_board_that_gives_no_state_is_said_so_and_asked_again(make_board, status):
    board = make_board()
    board.info_status = status
    page = board.page
    page.wait_for_selector("#noinfo:not([hidden])", timeout=WAIT_MS)
    assert page.locator("#i-rate").inner_text() == "-"
    board.info_status = 200
    page.wait_for_selector("#noinfo", state="hidden", timeout=WAIT_MS)
    assert page.locator("#i-rate").inner_text() == "20 MS/s"


def test_a_board_that_is_down_shows_the_notice_and_the_page_comes_back(make_board):
    board = make_board()
    page = board.page
    page.wait_for_selector("#i-address:has-text('192.0.2.10')", timeout=WAIT_MS)
    board.down = True
    page.wait_for_selector("#lost:not([hidden])", timeout=WAIT_MS)
    board.down = False
    page.wait_for_selector("#lost", state="hidden", timeout=WAIT_MS)


def test_the_page_loads_nothing_from_outside_the_board(make_board):
    board = make_board()
    board.page.wait_for_selector("#i-address:has-text('192.0.2.10')", timeout=WAIT_MS)
    assert all(url.startswith(ORIGIN + "/") for url in board.requested)
    assert not re.search(r"""(src|href)\s*=\s*["']https?://""", PAGE)


def test_the_instructions_name_what_the_extension_does(make_board):
    text = make_board().page.locator("body").inner_text()
    for wanted in ("vrt_source", "vrt_pipe.py", "soapy=0,driver=zsdr,vrt=", "2200 to 2900 MHz", "20000000", "40000000",
                   "net.core.rmem_max", "Hardware AGC"):
        assert wanted in text
    for refused in ("80 MS/s", "transmit", "Transmit"):
        assert refused not in text, refused


def test_no_horizontal_scrolling_on_a_phone(make_board):
    page = make_board().page
    page.wait_for_selector("#i-address:has-text('192.0.2.10')", timeout=WAIT_MS)
    assert page.evaluate("document.documentElement.scrollWidth <= window.innerWidth")


def test_every_command_works_from_the_one_start_folder_and_none_needs_the_failing_shell(make_board):
    page = make_board().page
    page.wait_for_selector(f".command pre:has-text('vrt={ADDRESS}')", timeout=WAIT_MS)
    joined = "\n".join(command_texts(page))
    assert "gnuradio.pythonEnv" not in joined and "cd " not in joined and "zsdr/apps" not in joined
    assert joined.count("apps/vrt_49_2/gnuradio/shell.nix") >= 2
    assert joined.index("export SOAPY_SDR_PLUGIN_PATH") < joined.index("\ngqrx")
