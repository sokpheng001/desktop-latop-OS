# Project: Wyrm OS
# Date: 2026-12-08
# Authors: kwan, oda, sokpheng001
#
# Moves the mouse of a running QEMU and presses its buttons through its QMP socket
# (QMP command "input-send-event"), one change at a time with a pause after each, so a
# polled USB mouse sees every one.
# Usage: send_pointer.py SOCKET STEP...   with STEP "move:DX,DY" (a mouse),
# "abs:X,Y" (a tablet: X and Y from 0 to 32767, QEMU's absolute range),
# "click:BUTTON" (BUTTON: left, right or middle), "down:BUTTON" and "up:BUTTON" (press or
# let go, as for a drag), "key:TEXT" (TEXT typed on the keyboard, %-escaped: %20 a space,
# %0a Enter) or "wait:SECONDS".
import json
import socket
import urllib.parse

from send_keys import keys_for
import sys
import time


def events_for(step):
    kind, _, arg = step.partition(":")
    if kind == "move":
        dx, dy = (int(v) for v in arg.split(","))
        return [[{"type": "rel", "data": {"axis": "x", "value": dx}},
                 {"type": "rel", "data": {"axis": "y", "value": dy}}]]
    if kind == "abs":
        x, y = (int(v) for v in arg.split(","))
        return [[{"type": "abs", "data": {"axis": "x", "value": x}},
                 {"type": "abs", "data": {"axis": "y", "value": y}}]]
    if kind in ("down", "up") and arg in ("left", "right", "middle"):
        return [[{"type": "btn", "data": {"down": kind == "down", "button": arg}}]]
    if kind == "key":
        return [("key", c) for c in urllib.parse.unquote(arg)]
    if kind == "wait":
        return [("wait", float(arg))]
    if kind == "click" and arg in ("left", "right", "middle"):
        return [[{"type": "btn", "data": {"down": down, "button": arg}}]
                for down in (True, False)]
    sys.exit("send_pointer: bad step %r" % step)


def main():
    sock_path, steps = sys.argv[1], sys.argv[2:]
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(sock_path)
    f = s.makefile("rw")
    f.readline()  # greeting
    cmds = [{"execute": "qmp_capabilities"}]
    for step in steps:
        for events in events_for(step):
            if isinstance(events, tuple) and events[0] == "wait":
                cmds.append(events)
            elif isinstance(events, tuple):
                keys = [{"type": "qcode", "data": k} for k in keys_for(events[1])]
                cmds.append({"execute": "send-key", "arguments": {"keys": keys,
                                                                  "hold-time": 20}})
            else:
                cmds.append({"execute": "input-send-event", "arguments": {"events": events}})
    for cmd in cmds:
        if isinstance(cmd, tuple):
            time.sleep(cmd[1])
            continue
        f.write(json.dumps(cmd) + "\n")
        f.flush()
        while True:  # skip asynchronous events until the command's answer
            reply = json.loads(f.readline())
            if "return" in reply or "error" in reply:
                break
        if "error" in reply:
            sys.exit("send_pointer: %s" % reply["error"].get("desc"))
        time.sleep(0.1)
    s.close()


main()
