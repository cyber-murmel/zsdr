#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Serve a page dist (web/zsdr-web/dist by default) from this PC and forward /info and the /iq WebSocket to a board.

Lets the page run against a real board without uploading it, e.g. when the board has no stick or no
/FLASH:/www. Needs aiohttp: nix-shell -p python3Packages.aiohttp --run 'python3 board_proxy.py 192.168.178.164'
"""
import argparse
import asyncio
from pathlib import Path

from aiohttp import ClientSession, WSMsgType, web

DIST = Path(__file__).resolve().parents[3] / "web" / "zsdr-web" / "dist"


async def forward_info(request):
    async with ClientSession() as session:
        async with session.get(f"http://{request.app['board']}/info") as reply:
            return web.Response(body=await reply.read(), content_type="application/json")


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
        async with session.ws_connect(f"ws://{request.app['board']}/iq", max_msg_size=0) as board:
            to_board = asyncio.create_task(pump_messages(browser, board))
            await pump_messages(board, browser)
            to_board.cancel()
    await browser.close()
    return browser


async def serve_index(request):
    return web.FileResponse(request.app["www"] / "index.html")


def build_app(board, www=DIST):
    app = web.Application()
    app["board"] = board
    app["www"] = Path(www).resolve()
    app.router.add_get("/info", forward_info)
    app.router.add_get("/iq", forward_iq)
    app.router.add_get("/", serve_index)
    app.router.add_static("/", app["www"])
    return app


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", help="board address, e.g. 192.168.178.164")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--www", default=str(DIST), help="page to serve, e.g. web/zsdr-qt/dist")
    args = parser.parse_args()
    web.run_app(build_app(args.board, args.www), port=args.port)
