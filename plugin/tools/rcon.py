#!/usr/bin/env -S uv run --quiet --with websockets python3
"""Send console commands to BakkesMod via its RCON plugin.  Usage: rcon.py "cmd1" "cmd2" ...

NOTE: the BakkesMod config path below is hardcoded for Rocket League under Steam Proton on Linux
(default Steam library, app 252950). Edit CFG if your install lives elsewhere (e.g. on Windows:
%APPDATA%/bakkesmod/bakkesmod/cfg/config.cfg). Port and password are read from that config.
"""
import asyncio
import os
import re
import sys

import websockets

CFG = os.path.expanduser(
    "~/.local/share/Steam/steamapps/compatdata/252950/pfx/drive_c/users/steamuser/"
    "AppData/Roaming/bakkesmod/bakkesmod/cfg/config.cfg")


def setting(name, default):
    m = re.search(rf'^{name} "([^"]*)"', open(CFG, encoding="utf-8", errors="ignore").read(), re.M)
    return m.group(1) if m else default


async def main(cmds):
    async with websockets.connect(f"ws://127.0.0.1:{setting('rcon_port', '9002')}") as ws:
        await ws.send(f"rcon_password {setting('rcon_password', 'password')}")
        reply = await asyncio.wait_for(ws.recv(), 3)
        if reply != "authyes":
            sys.exit(f"auth failed: {reply}")
        for c in cmds:
            await ws.send(c)
            await asyncio.sleep(0.4)


asyncio.run(main(sys.argv[1:]))
