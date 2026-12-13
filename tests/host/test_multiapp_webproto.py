# SPDX-License-Identifier: GPL-3.0-or-later
"""apps/multiapp/src/webproto.h: the wire format of the web build's list of apps. The header is pure C, so a
small driver is compiled with gcc and its output is checked here. Also static checks of web/index.html."""

import errno
import json
import re
import shutil
import subprocess
import textwrap

import pytest

from conftest import REPO

SRC = REPO / "apps/multiapp/src"
PAGE = REPO / "apps/multiapp/web/index.html"
EM_DASH = chr(0x2014)

PROGRAM = textwrap.dedent("""\
    #include <stdio.h>
    #include <stdlib.h>
    #include "webproto.h"
    int main(int argc, char **argv)
    {
        char out[512];
        size_t pos = 0;
        struct webproto_request r;

        if (argc < 2) {
            return 2;
        }
        if (argv[1][0] == 'p') {
            int ret = webproto_parse_request(argv[2], &r);
            printf("%d|%s|%d\\n", ret, ret ? "" : r.app, ret ? 0 : r.force);
        } else if (argv[1][0] == 'a') {
            size_t size = (size_t)atoi(argv[2]);
            char *buf = calloc(size + 8, 1);
            int ret;

            memset(buf + size, 0x5a, 8);
            ret = webproto_put_app(buf, size, &pos, true, argv[3], "d\\"esc\\\\\\n", "/u/", atoi(argv[4]),
                                   true, "192.0.2.1", atoi(argv[5]));
            for (int i = 0; i < 8; i++) {
                if (buf[size + i] != 0x5a) {
                    puts("OVERFLOW");
                }
            }
            printf("%d|%s\\n", ret, ret ? "" : buf);
        } else if (argv[1][0] == 'e') {
            int ret = webproto_error_body(out, sizeof(out), "in use", argv[2][0] ? argv[2] : NULL);
            printf("%d|%s\\n", ret, out);
        } else if (argv[1][0] == 'h') {
            printf("%d\\n", webproto_host_ok(argv[2][0] ? argv[2] : NULL, argv[3][0] ? argv[3] : NULL));
        } else if (argv[1][0] == 'q') {
            /* q HOST OWN DROPPED: a plain request. w ORIGIN HOST OWN DROPPED: a WebSocket upgrade. */
            printf("%d\\n", webproto_request_ok(argv[2][0] ? argv[2] : NULL, argv[3][0] ? argv[3] : NULL, atoi(argv[4])));
        } else if (argv[1][0] == 'w') {
            printf("%d\\n", webproto_upgrade_ok(argv[2][0] ? argv[2] : NULL, argv[3][0] ? argv[3] : NULL,
                                                argv[4][0] ? argv[4] : NULL, atoi(argv[5])));
        } else if (argv[1][0] == 'o') {
            printf("%d\\n", webproto_origin_ok(argv[2][0] ? argv[2] : NULL, argv[3][0] ? argv[3] : NULL));
        } else if (argv[1][0] == 'b') {
            /* The pieces of a body, then what the parser makes of the whole. */
            struct webproto_body body = {0};

            for (int i = 2; i < argc; i++) {
                webproto_body_append(&body, argv[i], strlen(argv[i]));
            }
            int ret = body.too_long ? -90 : webproto_parse_request(body.text, &r);
            printf("%d|%s|%d\\n", ret, ret ? "" : r.app, ret ? 0 : r.force);
        } else if (argv[1][0] == 's') {
            printf("%d %d %d %d\\n", webproto_stop_has_work(0), webproto_stop_has_work(1), webproto_stop_has_work(2),
                   webproto_stop_has_work(3));
        } else if (argv[1][0] == 't') {
            printf("%s\\n", webproto_error_text(atoi(argv[2])));
        } else if (argv[1][0] == 'r') {
            printf("%d %d %d %d\\n", webproto_run_status(0, 0), webproto_run_status(1, 0),
                   webproto_run_status(1, 1), webproto_run_status(0, 1));
        }
        return 0;
    }
""")


@pytest.fixture(scope="module")
def driver(tmp_path_factory):
    if shutil.which("gcc") is None:
        pytest.skip("needs gcc")
    work = tmp_path_factory.mktemp("webproto")
    src = work / "t.c"
    src.write_text(PROGRAM)
    exe = work / "t"
    subprocess.run(["gcc", "-Wall", "-Werror", "-I", str(SRC), str(src), "-o", str(exe)], check=True)

    def run(*args):
        return subprocess.run([str(exe), *args], check=True, capture_output=True, text=True).stdout.rstrip("\n")

    return run


@pytest.mark.parametrize("body,expect", [
    ('{"app":"vrt_49_2"}', (0, "vrt_49_2", 0)),
    ('  {"app" : "hello" , "force" : true}', (0, "hello", 1)),
    ('{"force":false,"app":"a-b.c"}', (0, "a-b.c", 0)),
    ('', (-22, "", 0)),
    ('[]', (-22, "", 0)),
    ('{}', (-22, "", 0)),
    ('{"app":""}', (-22, "", 0)),
    ('{"app":"a b"}', (-22, "", 0)),
    ('{"app":"../x"}', (-22, "", 0)),
    ('{"app":"' + "n" * 24 + '"}', (-22, "", 0)),
    ('{"app":"' + "n" * 23 + '"}', (0, "n" * 23, 0)),
    ('{"app":"x","force":1}', (-22, "", 0)),
    ('{"app":"x', (-22, "", 0)),
    ('{"app":5}', (-22, "", 0)),
])
def test_parse_request(driver, body, expect):
    ret, app, force = driver("p", body).split("|")
    assert (int(ret), app, int(force)) == expect


def test_a_start_refused_by_the_disk_gate_has_its_own_text(driver):
    text = driver("t", str(-errno.ETXTBSY))
    assert text != driver("t", "-9999")
    assert "disk" in text and EM_DASH not in text


def test_run_status(driver):
    assert driver("r") == "202 409 202 202"


@pytest.mark.parametrize("state,name", [(0, "stopped"), (1, "starting"), (2, "running"), (3, "stopping"),
                                         (9, "stopped")])
def test_app_entry_is_json_with_the_documented_fields(driver, state, name):
    ret, text = driver("a", "400", "vrt", str(state), "-16").split("|", 1)
    assert int(ret) == 0
    entry = json.loads(text)
    assert list(entry) == ["name", "description", "url", "state", "in_use", "user", "error"]
    assert entry["state"] == name and entry["description"] == 'd"esc\\\n'
    assert entry["in_use"] is True and entry["user"] == "192.0.2.1"
    assert entry["error"] == "something still uses the app, it did not end"


def test_app_entry_never_writes_past_the_buffer(driver):
    full = len(driver("a", "400", "vrt", "2", "0").split("|", 1)[1])
    for size in range(1, full + 2):
        out = driver("a", str(size), "vrt", "2", "0")
        assert "OVERFLOW" not in out
        ret = int(out.split("|")[0])
        assert (ret == 0) == (size > full)


def test_error_body(driver):
    assert json.loads(driver("e", "").split("|", 1)[1]) == {"error": "in use"}
    assert json.loads(driver("e", "192.0.2.7").split("|", 1)[1]) == {"error": "in use", "user": "192.0.2.7"}


# The page: static facts that the board tests cannot see.

def test_page_has_no_external_resources_and_no_em_dash():
    text = PAGE.read_text()
    assert EM_DASH not in text
    assert "https://" not in text and "http://" not in text
    assert 'name="viewport"' in text


def test_page_uses_the_interface_of_webproto_h():
    text = PAGE.read_text()
    proto = (SRC / "webproto.h").read_text()
    header = re.search(r'WEBPROTO_REQUEST_HEADER "([^"]+)"', proto).group(1)
    assert header in text
    for path in ("/apps", "/apps/run", "/apps/stop"):
        assert path in text
    for state in ("stopped", "starting", "running", "stopping"):
        assert state in text
    assert "confirm(" in text and "force" in text


def test_page_is_small_enough_for_the_image():
    assert PAGE.stat().st_size < 12 * 1024


@pytest.mark.parametrize("host,own,ok", [
    ("192.0.2.7", "zsdr", 1), ("192.0.2.7:80", "zsdr", 1), ("10.0.0.1:8080", "", 1),
    ("[fe80::1]", "zsdr", 1), ("[2001:db8::1]:80", "zsdr", 1), ("localhost", "", 1), ("LOCALHOST:80", "", 1),
    ("zsdr", "zsdr", 1), ("zsdr.local", "zsdr", 1), ("ZSDR.LOCAL:80", "zsdr", 1),
    ("evil.example", "zsdr", 0), ("zsdr.example", "zsdr", 0), ("zsdr.local.evil.example", "zsdr", 0),
    ("192.0.2.7.evil.example", "zsdr", 0), ("999.1.1.1", "zsdr", 0), ("192.0.2", "zsdr", 0),
    ("zsdr:notaport", "zsdr", 0), ("", "zsdr", 0), ("[::1", "zsdr", 0),
    ("zsdr", "", 0), ("a" * 90, "zsdr", 0),
])
def test_host_ok(driver, host, own, ok):
    assert driver("h", host, own) == str(ok)


@pytest.mark.parametrize("origin,host,ok", [
    ("", "192.0.2.7", 1), ("http://192.0.2.7", "192.0.2.7", 1), ("http://zsdr.local:80", "zsdr.local:80", 1),
    ("https://zsdr", "zsdr", 1), ("http://evil.example", "zsdr", 0), ("http://zsdr.evil.example", "zsdr", 0),
    ("null", "zsdr", 0), ("file://zsdr", "zsdr", 0), ("http://zsdr", "", 0), ("http://zsdr:81", "zsdr", 0),
])
def test_origin_ok(driver, origin, host, ok):
    assert driver("o", origin, host) == str(ok)


def test_a_body_in_pieces_is_the_same_as_in_one(driver):
    whole = '{"app":"vrt_49_2","force":true}'
    for cut in range(len(whole) + 1):
        assert driver("b", whole[:cut], whole[cut:]) == "0|vrt_49_2|1", cut
    assert driver("b", *whole) == "0|vrt_49_2|1"


def test_a_body_too_long_in_pieces_stays_too_long_and_does_not_overflow(driver):
    piece = "x" * 40
    assert driver("b", piece, piece, piece) == "-90||0"
    assert driver("b", piece * 2, "y") == "-22||0"  # 81 bytes fit; they are not JSON


def test_two_resources_keep_their_bodies_apart_in_the_source():
    # The server serialises per resource only: run and stop may be in the middle of a body together, so each
    # resource has its own post_state (user_data) and no file-scope buffer exists.
    web = (SRC / "web.c").read_text()
    assert "struct post_resource" in web and "user_data = &id##_post" in web
    assert "static struct post_state" not in web
    assert "POST_RESOURCE(run," in web and "POST_RESOURCE(stop," in web


def test_a_request_without_the_header_or_with_a_wrong_value_is_refused_in_the_source():
    web = (SRC / "web.c").read_text()
    begin = web[web.index("static void post_begin"):web.index("static const char *running_name")]
    assert "marker != NULL && strcmp(marker, WEBPROTO_REQUEST_HEADER_VALUE) == 0" in begin
    act = web[web.index("static void act_on_request"):web.index("static int post_handler")]
    assert act.index("host_ok") < act.index("header_ok") < act.index("too_long") < act.index("webproto_parse_request")
    assert "403" in act


def test_a_request_with_a_dropped_header_is_refused_whatever_its_host(driver):
    assert driver("q", "192.0.2.7", "zsdr", "0") == "1"
    assert driver("q", "192.0.2.7", "zsdr", "1") == "0"
    assert driver("q", "", "zsdr", "0") == "0"


def test_an_origin_the_capture_buffer_dropped_does_not_count_as_no_origin(driver):
    # The server drops a header that does not fit: the request then shows no Origin, as if it came from a native tool.
    assert driver("w", "", "192.0.2.7", "zsdr", "0") == "1"
    assert driver("w", "", "192.0.2.7", "zsdr", "1") == "0"
    assert driver("w", "http://192.0.2.7", "192.0.2.7", "zsdr", "0") == "1"
    assert driver("w", "http://192.0.2.7", "192.0.2.7", "zsdr", "1") == "0"
    assert driver("w", "http://evil.example", "192.0.2.7", "zsdr", "0") == "0"


def test_a_stop_has_work_while_the_app_runs_or_starts(driver):
    # stopped, starting, running, stopping: a stop in the start waits behind it (web.c act_stop)
    assert driver("s") == "0 1 1 0"


def test_act_stop_asks_the_helper_and_not_for_running_alone():
    text = (SRC / "web.c").read_text()
    body = text[text.index("static void act_stop"):]
    body = body[:body.index("\n}\n")]
    assert "webproto_stop_has_work(" in body and "MULTIAPP_RUNNING" not in body
