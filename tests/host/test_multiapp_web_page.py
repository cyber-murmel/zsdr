# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/web/index.html (the list page of the web build) in headless Chromium (Playwright) against a
mock of the board's /apps interface (apps/multiapp/src/webproto.h): Open, the 409 and its confirmation, errors in
words, the stop, and the wait and reconnect while the board restarts.

Working command (NixOS, from the repository root; Python and Chromium of the pin of the zsdr-qt tests):
  PLAYWRIGHT_BROWSERS_PATH=$(nix-build web/zsdr-qt/nix/test-browser.nix -A browsers --no-out-link) \\
  PLAYWRIGHT_SKIP_VALIDATE_HOST_REQUIREMENTS=true \\
  $(nix-build web/zsdr-qt/nix/test-browser.nix -A python --no-out-link)/bin/python3 -m pytest -q \\
  tests/host/test_multiapp_web_page.py
Without Playwright the tests are skipped.
"""

import json

import pytest

from conftest import REPO

pytest.importorskip("playwright")
from playwright.sync_api import sync_playwright  # noqa: E402

PAGE = (REPO / "apps/multiapp/web/index.html").read_text()
ORIGIN = "http://board.test"
WAIT_MS = 6000


def app_entry(name, state="stopped", user="", error="", url="/vrt_49_2/"):
    return {"name": name, "description": f"The app {name}", "url": url, "state": state,
            "in_use": bool(user), "user": user, "error": error}


class Board:
    """The state the mock answers from; the routes of one page read and change it."""

    def __init__(self):
        self.apps = [app_entry("vrt_49_2"), app_entry("hello", url="")]
        self.posts = []
        self.down = False
        self.post_status = None
        self.post_body = {}
        self.run_ends_as = "running"
        self.hang = False
        self.after_post = None

    def get_by_name(self, name):
        return next(entry for entry in self.apps if entry["name"] == name)

    def handle_apps(self, route):
        if self.down:
            route.abort()
            return
        if self.hang:
            return  # accepted and never answered: the board is restarting under the connection
        route.fulfill(status=200, content_type="application/json", body=json.dumps({"apps": self.apps}))

    def handle_post(self, route):
        request = route.request
        body = json.loads(request.post_data)
        self.posts.append((request.url.rsplit("/", 1)[1], body, request.headers.get("x-zsdr-request")))
        status = self.post_status(body) if callable(self.post_status) else (self.post_status or 202)
        payload = self.post_body.get(status, {"ok": True})
        if status in (200, 202) and request.url.endswith("/run"):
            self.get_by_name(body["app"])["state"] = self.run_ends_as
        if self.after_post is not None:
            self.after_post(request.url.rsplit("/", 1)[1], body)
        route.fulfill(status=status, content_type="application/json", body=json.dumps(payload))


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
def board(browser):
    state = Board()
    context = browser.new_context(viewport={"width": 360, "height": 640})
    page = context.new_page()
    page.route(f"{ORIGIN}/", lambda route: route.fulfill(status=200, content_type="text/html", body=PAGE))
    page.route(f"{ORIGIN}/apps", state.handle_apps)
    page.route(f"{ORIGIN}/apps/*", state.handle_post)
    page.route(f"{ORIGIN}/vrt_49_2/", lambda route: route.fulfill(status=200, content_type="text/html",
                                                                   body="<title>vrt page</title>"))
    state.page = page
    page.goto(f"{ORIGIN}/")
    yield state
    context.close()


def item(page, name):
    return page.locator("li", has=page.locator("h2", has_text=name))


def test_lists_every_app_with_description_and_state_in_words(board):
    page = board.page
    page.wait_for_selector("li")
    assert page.locator("li").count() == 2
    assert "Stopped" in item(page, "vrt_49_2").inner_text()
    assert "The app hello" in item(page, "hello").inner_text()
    assert page.locator("#lost").is_hidden()


def test_open_sends_the_header_starts_and_follows_to_the_app_page(board):
    page = board.page
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)
    assert board.posts == [("run", {"app": "vrt_49_2", "force": False}, "1")]


def test_a_running_app_opens_without_a_request_and_shows_its_user(board):
    board.get_by_name("vrt_49_2").update(state="running", in_use=True, user="192.0.2.9")
    page = board.page
    page.wait_for_selector("text=in use by 192.0.2.9")
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)
    assert board.posts == []


def test_409_asks_with_the_address_and_sends_force_only_after_yes(board):
    board.post_status = lambda body: 202 if body["force"] else 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.77"}}
    board.get_by_name("hello").update(state="running", in_use=True, user="192.0.2.77")
    page = board.page
    dialogs = []
    page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.accept()))
    page.wait_for_selector("text=in use by 192.0.2.77")
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)
    assert len(dialogs) == 1 and "192.0.2.77" in dialogs[0]
    assert [post[1]["force"] for post in board.posts] == [False, True]


def test_409_declined_leaves_everything_as_it_was(board):
    board.post_status = 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.77"}}
    page = board.page
    page.on("dialog", lambda dialog: dialog.dismiss())
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_selector("text=Left as it was")
    assert len(board.posts) == 1 and page.url == f"{ORIGIN}/"


@pytest.mark.parametrize("status,payload,words", [
    (404, {"error": "no such app"}, "Could not start vrt_49_2: no such app."),
    (403, {"error": "request header missing"}, "request header missing"),
    (429, None, "the board answered 429"),
    (500, {"error": "out of memory"}, "out of memory"),
])
def test_errors_of_the_board_are_shown_in_plain_words(board, status, payload, words):
    board.post_status = status
    board.post_body = {status: payload} if payload else {status: {}}
    board.page.get_by_role("button", name="Open vrt_49_2").click()
    board.page.wait_for_selector(f"#note:has-text('{words}')")
    assert board.page.url == f"{ORIGIN}/"


def test_a_failed_start_of_the_board_shows_the_last_error_and_does_not_navigate(board):
    board.run_ends_as = "stopped"

    def fail_after_post(route):
        board.handle_post(route)
        board.get_by_name("vrt_49_2")["error"] = "not enough memory to load the app"

    board.page.route(f"{ORIGIN}/apps/run", fail_after_post)
    board.page.get_by_role("button", name="Open vrt_49_2").click()
    board.page.wait_for_selector("text=Last attempt failed: not enough memory to load the app.")
    assert board.page.url == f"{ORIGIN}/"


def test_stop_asks_when_in_use_and_goes_through_with_force(board):
    board.post_status = lambda body: 202 if body["force"] else 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.5"}}
    board.get_by_name("hello").update(state="running", in_use=True, user="192.0.2.5")
    page = board.page
    page.on("dialog", lambda dialog: dialog.accept())
    page.get_by_role("button", name="Stop hello").click()
    page.wait_for_selector("#note:has-text('Stopping hello')")
    assert [post[0] for post in board.posts] == ["stop", "stop"]
    assert board.posts[1][1]["force"] is True


def test_the_page_waits_while_the_board_is_down_and_reconnects(board):
    page = board.page
    page.wait_for_selector("li")
    board.down = True
    page.wait_for_selector("#lost:not([hidden])", timeout=WAIT_MS)
    assert page.locator("#lost").get_attribute("role") == "alert"
    board.down = False
    page.wait_for_selector("#lost", state="hidden", timeout=WAIT_MS)
    assert page.locator("li").count() == 2


def test_a_start_survives_a_reboot_of_the_board_and_then_follows(board):
    page = board.page
    board.run_ends_as = "starting"
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_selector("#note:has-text('Starting vrt_49_2')")
    board.down = True
    page.wait_for_selector("#lost:not([hidden])", timeout=WAIT_MS)
    board.down = False
    board.get_by_name("vrt_49_2")["state"] = "running"
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)


def test_buttons_work_by_keyboard(board):
    page = board.page
    page.wait_for_selector("li")
    page.get_by_role("button", name="Open vrt_49_2").focus()
    page.keyboard.press("Enter")
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)


def test_no_horizontal_scrolling_on_a_phone(board):
    board.page.wait_for_selector("li")
    assert board.page.evaluate("document.documentElement.scrollWidth <= window.innerWidth")


def test_a_bare_409_of_the_http_server_means_try_again_and_asks_nothing(board):
    board.post_status = lambda body: 409 if len(board.posts) < 3 else 202
    board.post_body = {409: None}
    dialogs = []
    board.page.on("dialog", lambda dialog: (dialogs.append(dialog.message), dialog.dismiss()))
    board.page.get_by_role("button", name="Open vrt_49_2").click()
    board.page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)
    assert dialogs == []
    assert [post[1]["force"] for post in board.posts] == [False, False, False]


def test_a_bare_409_that_stays_says_the_board_is_busy(board):
    board.post_status = 409
    board.post_body = {409: None}
    board.page.get_by_role("button", name="Open vrt_49_2").click()
    board.page.wait_for_selector("#note:has-text('busy with another request')", timeout=WAIT_MS)
    assert board.page.url == f"{ORIGIN}/"


def test_rows_are_updated_in_place_and_keep_their_elements_and_focus(board):
    page = board.page
    page.wait_for_selector("li")
    page.evaluate("document.querySelector('li').dataset.mark = 'first'")
    page.get_by_role("button", name="Start hello").focus()
    board.get_by_name("hello")["state"] = "starting"
    page.wait_for_selector(".state.starting", timeout=WAIT_MS)
    assert page.evaluate("document.querySelector('li').dataset.mark") == "first"
    assert page.evaluate("document.activeElement.getAttribute('aria-label')") == "Start hello"
    assert page.get_by_role("button", name="Start hello").get_attribute("aria-disabled") == "true"


def test_a_click_across_a_refresh_is_not_lost(board):
    page = board.page
    page.wait_for_selector("li")
    page.get_by_role("button", name="Open vrt_49_2").hover()
    page.wait_for_timeout(1800)
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_url(f"{ORIGIN}/vrt_49_2/", timeout=WAIT_MS)


def test_stop_clears_the_wish_to_open_the_page(board):
    page = board.page
    board.run_ends_as = "starting"
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_selector("#note:has-text('Starting vrt_49_2')")
    board.down = True
    board.get_by_name("vrt_49_2")["state"] = "running"
    page.evaluate("wantOpen = 'vrt_49_2'; lastApps = [{name: 'vrt_49_2', state: 'running', description: '', url: ''}]; render(lastApps)")
    page.get_by_role("button", name="Stop vrt_49_2").click()
    page.wait_for_selector("#note:has-text('Stopping vrt_49_2')")
    assert page.evaluate("wantOpen") is None


def test_a_declined_confirmation_clears_the_wish_to_open_the_page(board):
    board.post_status = 409
    board.post_body = {409: {"error": "in use", "user": "192.0.2.77"}}
    page = board.page
    page.on("dialog", lambda dialog: dialog.dismiss())
    page.get_by_role("button", name="Open vrt_49_2").click()
    page.wait_for_selector("text=Left as it was")
    assert page.evaluate("wantOpen") is None


def test_a_request_the_board_never_answers_ends_after_a_few_seconds_with_the_notice(board):
    page = board.page
    page.wait_for_selector("li")
    board.hang = True
    page.wait_for_selector("#lost:not([hidden])", timeout=9000)
    board.hang = False
    page.wait_for_selector("#lost", state="hidden", timeout=WAIT_MS)


def test_a_stop_the_board_refused_for_a_client_shows_its_reason_and_ends_the_note(board):
    refused = "a client began to use the app while the change waited, nothing was changed"

    def refuse(path, body):
        if path == "stop":
            board.get_by_name("hello").update(state="running", error=refused)

    board.get_by_name("hello").update(state="running")
    board.after_post = refuse
    page = board.page
    page.wait_for_selector(".state.running")
    page.get_by_role("button", name="Stop hello").click()
    page.wait_for_selector("text=Last attempt failed", timeout=WAIT_MS)
    assert "nothing was changed" in item(page, "hello").inner_text()
    page.wait_for_selector("#note", state="hidden", timeout=WAIT_MS)
