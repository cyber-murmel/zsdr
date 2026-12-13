#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The web side of apps/multiapp as mock_server.py plays it with --multiapp: the list of apps at /, GET /apps,
POST /apps/run and /apps/stop (202 and the change happens later, as on the board's worker), the page of zsdr-web at
/zsdr-web/ with /zsdr-web/info and the WebSocket /zsdr-web/iq, the page of vrt_49_2 at /vrt_49_2/. Answers and words
follow apps/multiapp/src/web.c.

A front router takes the connections: it answers the plain HTTP requests itself (websockets parses GET only, and
the run and stop requests are POSTs) and hands a WebSocket upgrade of /zsdr-web/iq to the websockets server of
mock_server.py on a port of its own, passing the bytes through.

Faults for the page tests: --running APP starts the board with that app running, --in-use-by WHO makes it in use by
a client of that address (a run or stop without force then answers 409 with the user), --drive-busy makes every run
and stop answer 409 "busy" even with force (a command of the app is not finished), --fail-start lets a start end
stopped with an error, --start-ms and --stop-ms are the times the changes take, --slow-file NAME --slow-s SECONDS makes
the file NAME of the page stream for that long, and while it streams the board answers no other request (the one
HTTP server of the board serves one request at a time: a 7.4 MB wasm takes 6 to 7 s and GET /apps waits for it)."""
import asyncio
import json
import mimetypes
from http import HTTPStatus
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
LIST_WWW = REPO / "apps" / "multiapp" / "web"
APPS = [("vrt_49_2", "VITA 49.2 radio over UDP, 20 or 40 MS/s", "/vrt_49_2/"),
        ("zsdr_web", "Browser SDR: VITA 49.2 over a WebSocket to the page", "/zsdr-web/")]
PAGE_APP = "zsdr_web"
HEAD_BYTES_MAX = 1 << 16
SLOW_PIECES = 20
UNKNOWN_CLIENT = "10.0.0.7"
START_ERROR = "out of memory"
BUSY_TEXT = "busy: a command of the running app is not finished"


class AppBoard:
    def __init__(self, a, www, info_json):
        self.a, self.www, self.info_json = a, Path(www).resolve(), info_json
        self.state = {name: "stopped" for name, _, _ in APPS}
        self.error = {name: "" for name, _, _ in APPS}
        self.in_use_by = {}
        if a.running:
            self.state[a.running] = "running"
            if a.in_use_by:
                self.in_use_by[a.running] = a.in_use_by
        self.clients = {}            # writer of a live /zsdr-web/iq pipe -> the address of the client
        self.tasks = set()
        self.one_request_at_a_time = asyncio.Lock()   # the board's HTTP server: nothing else is answered meanwhile

    # ---- state ----

    def running_name(self):
        return next((name for name, state in self.state.items() if state == "running"), "")

    def user_of(self, name):
        if name in self.in_use_by:
            return self.in_use_by[name]
        return next(iter(self.clients.values()), "") if name == PAGE_APP else ""

    def apps_json(self):
        entries = [{"name": name, "description": text, "url": url, "state": self.state[name],
                    "in_use": bool(self.user_of(name)) and self.state[name] == "running",
                    "user": self.user_of(name) if self.state[name] == "running" else "",
                    "error": self.error[name]} for name, text, url in APPS]
        return {"apps": entries}

    def _spawn(self, coroutine):
        task = asyncio.create_task(coroutine)
        self.tasks.add(task)
        task.add_done_callback(self.tasks.discard)

    async def _stop_now(self, name):
        self.state[name] = "stopping"
        if name == PAGE_APP:
            for writer in list(self.clients):
                writer.close()
        await asyncio.sleep(self.a.stop_ms / 1000)
        self.state[name] = "stopped"
        self.in_use_by.pop(name, None)

    async def _switch_to(self, name):
        other = self.running_name()
        self.error[name] = ""
        if other:
            await self._stop_now(other)
        self.state[name] = "starting"
        await asyncio.sleep(self.a.start_ms / 1000)
        if self.a.fail_start:
            self.state[name], self.error[name] = "stopped", START_ERROR
        else:
            self.state[name] = "running"

    # ---- the requests ----

    def run(self, name, force):
        if self.state[name] in ("running", "starting"):
            return 200, {"ok": True}
        other = self.running_name()
        if other and self.user_of(other) and not force:
            return 409, {"error": "in use", "user": self.user_of(other)}
        if other and self.a.drive_busy:
            return 409, {"error": BUSY_TEXT}
        self._spawn(self._switch_to(name))
        return 202, {"ok": True}

    def stop(self, name, force):
        if self.state[name] in ("stopped", "stopping"):
            return 200, {"ok": True}
        if self.user_of(name) and not force:
            return 409, {"error": "in use", "user": self.user_of(name)}
        if self.a.drive_busy:
            return 409, {"error": BUSY_TEXT}
        self._spawn(self._stop_now(name))
        return 202, {"ok": True}

    def post_apps(self, action, headers, body):
        if headers.get("x-zsdr-request") != "1":
            return 403, {"error": "the request header is missing"}
        try:
            request = json.loads(body)
            name, force = request["app"], bool(request.get("force", False))
        except (ValueError, KeyError, TypeError):
            return 400, {"error": 'the request is not {"app":"NAME"}'}
        if name not in self.state:
            return 404, {"error": "no such app"}
        return (self.run if action == "run" else self.stop)(name, force)

    # ---- the files ----

    def static(self, root, relative):
        path = (root / relative).resolve()
        if root not in path.parents or not path.is_file():
            return 404, {"error": "not found"}
        return 200, path

    def get(self, path):
        """(status, body, extra headers) of a GET that is not a WebSocket upgrade; body is a dict (JSON) or a Path."""
        if path == "/":
            return (*self.static(LIST_WWW, "index.html"), {})
        if path == "/apps":
            return 200, self.apps_json(), {}
        if path in ("/vrt_49_2", "/vrt_49_2/"):
            return (*self.static(LIST_WWW, "vrt_49_2.html"), {})
        if path in ("/zsdr-web", "/zsdr-web/"):
            status, body = self.static(self.www, "index.html")
            return (302, {}, {"Location": "/zsdr-web/index.html"}) if status == 200 else (status, body, {})
        if path == "/zsdr-web/info" or path == "/zsdr-web/iq":
            return (*self.app_callback(path), {})
        if path.startswith("/zsdr-web/"):
            return (*self.static(self.www, path[len("/zsdr-web/"):]), {})
        return 404, {"error": "not found"}, {}

    def app_callback(self, path):
        if self.state[PAGE_APP] != "running":
            return 503, {"error": "the app is not running"}
        if path.endswith("/info"):
            return 200, self.info_json()
        return 400, {"error": "this is a WebSocket"}

    # ---- the connections ----

    async def serve(self, host, port, ws_port):
        self.ws_port = ws_port
        return await asyncio.start_server(self.handle, host, port)

    async def handle(self, reader, writer):
        try:
            head = await reader.readuntil(b"\r\n\r\n")
            if len(head) > HEAD_BYTES_MAX:
                return
            method, target, headers = parse_head(head)
            body = await reader.readexactly(int(headers.get("content-length", 0)))
            path = target.split("?")[0]
            if headers.get("upgrade", "").lower() == "websocket" and path == "/zsdr-web/iq":
                async with self.one_request_at_a_time:   # only the upgrade; the stream afterwards is not a request
                    pass
                await self.pipe_websocket(head, headers, reader, writer)
                return
            async with self.one_request_at_a_time:
                status, content, extra = self.answer(method, path, headers, body)
                data = response_bytes(status, content, extra)
                if self.is_slow(path):
                    await self.write_slowly(writer, data)
                else:
                    writer.write(data)
                    await writer.drain()
        except (asyncio.IncompleteReadError, asyncio.LimitOverrunError, ConnectionError, ValueError):
            pass
        finally:
            writer.close()

    def is_slow(self, path):
        return bool(self.a.slow_file) and path == "/zsdr-web/" + self.a.slow_file

    async def write_slowly(self, writer, data):
        """The data over --slow-s seconds, in SLOW_PIECES pieces."""
        size = -(-len(data) // SLOW_PIECES)
        for start in range(0, len(data), size):
            writer.write(data[start:start + size])
            await writer.drain()
            await asyncio.sleep(self.a.slow_s / SLOW_PIECES)

    def answer(self, method, path, headers, body):
        if method == "POST" and path in ("/apps/run", "/apps/stop"):
            status, content = self.post_apps(path.rsplit("/", 1)[1], headers, body)
            return status, content, {}
        if method != "GET":
            return 405, {"error": "method not allowed"}, {}
        return self.get(path)

    async def pipe_websocket(self, head, headers, reader, writer):
        if self.state[PAGE_APP] != "running":
            writer.write(response_bytes(503, {"error": "the app is not running"}, {}))
            await writer.drain()
            return
        upstream_reader, upstream_writer = await asyncio.open_connection("127.0.0.1", self.ws_port)
        self.clients[writer] = writer.get_extra_info("peername")[0]
        try:
            upstream_writer.write(head.replace(b"/zsdr-web/iq", b"/iq", 1))
            pumps = [asyncio.create_task(pump(reader, upstream_writer)),
                     asyncio.create_task(pump(upstream_reader, writer))]
            await asyncio.wait(pumps, return_when=asyncio.FIRST_COMPLETED)
            for task in pumps:
                task.cancel()
        finally:
            self.clients.pop(writer, None)
            upstream_writer.close()


async def pump(source, sink):
    try:
        while data := await source.read(1 << 16):
            sink.write(data)
            await sink.drain()
    except ConnectionError:
        pass


def parse_head(head):
    lines = head.decode("latin-1").split("\r\n")
    method, target, _ = lines[0].split(" ", 2)
    headers = {}
    for line in lines[1:]:
        name, _, value = line.partition(":")
        if name:
            headers[name.strip().lower()] = value.strip()
    return method, target, headers


def response_bytes(status, content, extra):
    if isinstance(content, Path):
        body = content.read_bytes()
        kind = "application/wasm" if content.suffix == ".wasm" else mimetypes.guess_type(content.name)[0]
    else:
        body, kind = json.dumps(content).encode() if content else b"", "application/json"
    headers = {"Content-Type": kind or "application/octet-stream", "Content-Length": str(len(body)),
               "Cache-Control": "no-store", "Connection": "close", **extra}
    lines = [f"HTTP/1.1 {status} {HTTPStatus(status).phrase}"] + [f"{name}: {value}" for name, value in headers.items()]
    return ("\r\n".join(lines) + "\r\n\r\n").encode() + body
