#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Serve a page dist (web/zsdr-qt/dist by default) from this PC and forward the board's own paths to a board: for the
web build of apps/multiapp (the default) the list at /, /apps, /vrt_49_2/, /zsdr-web/info and the WebSocket
/zsdr-web/iq, with the page's files at /zsdr-web/; with --standalone (the firmware apps/zsdr-web) /info and /iq, the
page at /.

Lets the page run against a real board without uploading it, e.g. when the board has no stick or no
/FLASH:/www. Needs aiohttp: nix-shell -p python3Packages.aiohttp --run 'python3 board_proxy.py 192.168.178.164'
"""
import argparse
import asyncio
from pathlib import Path

from aiohttp import ClientSession, WSMsgType, web

DIST = Path(__file__).resolve().parents[3] / "web" / "zsdr-qt" / "dist"


async def forward_request(request):
    """The same request to the board (GET, or the POST of run and stop with its header), the answer as it comes."""
    forwarded = {name: value for name, value in request.headers.items() if name.lower() == "x-zsdr-request"}
    async with ClientSession() as session:
        async with session.request(request.method, f"http://{request.app['board']}{request.path_qs}",
                                   data=await request.read() or None, headers={**forwarded,
                                   "Content-Type": request.content_type}, allow_redirects=False) as reply:
            return web.Response(body=await reply.read(), status=reply.status, content_type=reply.content_type,
                                headers={k: v for k, v in reply.headers.items() if k == "Location"})


async def pump_messages(source, sink):
    async for message in source:
        if message.type == WSMsgType.BINARY:
            await sink.send_bytes(message.data)
        elif message.type == WSMsgType.TEXT:
            await sink.send_str(message.data)
        else:
            break


async def forward_iq(request):
    browser = web.WebSocketResponse(max_msg_size=0)
    await browser.prepare(request)
    async with ClientSession() as session:
        async with session.ws_connect(f"ws://{request.app['board']}{request.path}", max_msg_size=0) as board:
            to_board = asyncio.create_task(pump_messages(browser, board))
            await pump_messages(board, browser)
            to_board.cancel()
    await browser.close()
    return browser


async def serve_index(request):
    return web.FileResponse(request.app["www"] / "index.html")


def build_app(board, www=DIST, standalone=False):
    app = web.Application()
    app["board"] = board
    app["www"] = Path(www).resolve()
    if standalone:
        app.router.add_get("/info", forward_request)
        app.router.add_get("/iq", forward_iq)
        app.router.add_get("/", serve_index)
        app.router.add_static("/", app["www"])
        return app
    for path in ("/", "/apps", "/vrt_49_2", "/vrt_49_2/", "/zsdr-web/info"):
        app.router.add_get(path, forward_request)
    app.router.add_post("/apps/run", forward_request)
    app.router.add_post("/apps/stop", forward_request)
    app.router.add_get("/zsdr-web/iq", forward_iq)
    app.router.add_get("/zsdr-web/", serve_index)
    app.router.add_static("/zsdr-web/", app["www"])
    return app


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", help="board address, e.g. 192.168.178.164")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--www", default=str(DIST), help="page to serve, e.g. web/zsdr-qt/dist")
    parser.add_argument("--standalone", action="store_true", help="the board runs apps/zsdr-web: page at /, no app list")
    args = parser.parse_args()
    web.run_app(build_app(args.board, args.www, args.standalone), port=args.port)
