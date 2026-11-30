"""Local WebSocket server for cz_net_tests.

Listens on 127.0.0.1 (plain and TLS) and, if available, on ::1, each on a
random port, and prints "READY <port> <tls_port> <port6>" (0 = not listening).
The request path picks the behaviour; ?id=<x> records how that connection
closed, which /last_close?of=<x> reports back.
"""

import argparse
import asyncio
import json
import ssl
import sys
from urllib.parse import parse_qs, urlsplit

from websockets.asyncio.server import serve
from websockets.exceptions import ConnectionClosed

SUBPROTOCOL = "hermes-gadget.v1"
closes: dict[str, list] = {}


def select_subprotocol(connection, offered):
    # Accept clients that offer nothing (as the gadget plugin does).
    return SUBPROTOCOL if SUBPROTOCOL in offered else None


async def drain(ws):
    async for _ in ws:
        pass


async def handler(ws):
    url = urlsplit(ws.request.path)
    q = {k: v[0] for k, v in parse_qs(url.query).items()}
    cid = q.get("id")
    try:
        if url.path == "/echo":
            async for msg in ws:
                await ws.send(msg)
        elif url.path == "/proto":
            await ws.send(json.dumps({
                "subprotocol": ws.subprotocol or "",
                "offered": ws.request.headers.get("Sec-WebSocket-Protocol", ""),
                "user_agent": ws.request.headers.get("User-Agent", ""),
                "host": ws.request.headers.get("Host", ""),
                "target": ws.request.path,
            }))
            async for msg in ws:
                await ws.send(msg)
        elif url.path == "/fragment":
            await ws.send(["Hel", "lo, ", "wor", "ld"])
            await ws.send([b"\x00\x01", b"\x02", b"\x03\x04"])
            big = bytes(range(256)) * 2048  # 512 KiB in 8 fragments
            await ws.send([big[i:i + 65536] for i in range(0, len(big), 65536)])
            await drain(ws)
        elif url.path == "/ping":
            waiter = await ws.ping(b"probe-123")
            try:
                await asyncio.wait_for(waiter, 5)
                await ws.send("pong ok")
            except asyncio.TimeoutError:
                await ws.send("pong missing")
            await drain(ws)
        elif url.path == "/close":
            await ws.close(int(q.get("code", "1000")), q.get("reason", ""))
        elif url.path == "/send_big":
            n = int(q["n"])
            await ws.send(b"x" * n if q.get("kind") == "binary" else "x" * n)
            await drain(ws)
        elif url.path == "/last_close":
            await ws.send(json.dumps(closes.get(q.get("of", ""))))
            await drain(ws)
        else:  # /hold and anything else: keep the connection, read and drop
            await drain(ws)
    except ConnectionClosed:
        pass
    finally:
        if cid:
            try:
                await asyncio.wait_for(ws.wait_closed(), 5)
            except asyncio.TimeoutError:
                pass
            closes[cid] = [ws.close_code, ws.close_reason]


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cert")
    ap.add_argument("--key")
    args = ap.parse_args()
    common = dict(
        select_subprotocol=select_subprotocol,
        max_size=16 * 2**20,
        ping_interval=None,
        compression=None,
    )
    plain = await serve(handler, "127.0.0.1", 0, **common)
    port = plain.sockets[0].getsockname()[1]
    tls_port = 0
    if args.cert and args.key:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(args.cert, args.key)
        secure = await serve(handler, "127.0.0.1", 0, ssl=ctx, **common)
        tls_port = secure.sockets[0].getsockname()[1]
    port6 = 0
    try:
        v6 = await serve(handler, "::1", 0, **common)
        port6 = v6.sockets[0].getsockname()[1]
    except OSError:
        pass
    print(f"READY {port} {tls_port} {port6}", flush=True)
    await asyncio.Future()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        sys.exit(0)
