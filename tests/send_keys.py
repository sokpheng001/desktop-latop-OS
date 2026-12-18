# Project: Wyrm OS
# Date: 2026-12-01
# Authors: kwan, oda, sokpheng001
#
# Types text on a running QEMU's keyboard through its QMP socket (QMP command
# "send-key", US layout: Shift is pressed for capitals and shifted symbols).
# Usage: send_keys.py SOCKET TEXT [slow]   ("\n" in TEXT is Enter, "\b" is Backspace)
# With "slow", every key is pressed and released on its own (QMP command
# "input-send-event") with a pause after each change, so a polled USB keyboard, which
# reports only the keys held at each poll, sees every change.

import json
import socket
import sys
import time

# Characters typed without Shift, and the key each needs (QEMU "qcode" names).
PLAIN = {" ": "spc", "\n": "ret", "\t": "tab", "\b": "backspace", "-": "minus", "=": "equal",
         "[": "bracket_left", "]": "bracket_right", ";": "semicolon",
         "'": "apostrophe", "`": "grave_accent", "\\": "backslash", ",": "comma",
         ".": "dot", "/": "slash"}
# Characters typed with Shift, and the key under them.
SHIFTED = {"!": "1", "@": "2", "#": "3", "$": "4", "%": "5", "^": "6", "&": "7",
           "*": "8", "(": "9", ")": "0", "_": "minus", "+": "equal",
           "{": "bracket_left", "}": "bracket_right", ":": "semicolon",
           '"': "apostrophe", "~": "grave_accent", "|": "backslash", "<": "comma",
           ">": "dot", "?": "slash"}


def keys_for(c):
    if c.islower() or c.isdigit():
        return [c]
    if c.isupper():
        return ["shift", c.lower()]
    if c in PLAIN:
        return [PLAIN[c]]
    if c in SHIFTED:
        return ["shift", SHIFTED[c]]
    sys.exit("send_keys: no key for %r" % c)


def main():
    sock_path, text = sys.argv[1], sys.argv[2].replace("\\n", "\n").replace("\\b", "\b")
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(sock_path)
    f = s.makefile("rw")
    f.readline()  # greeting
    slow = len(sys.argv) > 3 and sys.argv[3] == "slow"
    cmds = [{"execute": "qmp_capabilities"}]
    for c in text:
        keys = [{"type": "qcode", "data": k} for k in keys_for(c)]
        if not slow:
            cmds.append({"execute": "send-key", "arguments": {"keys": keys, "hold-time": 20}})
            # QEMU queues a key's press, hold and release and drops keys once its input
            # queue is full: wait about one hold before the next key, so long texts arrive
            cmds.append(None)
            continue
        # one change per event, then a pause of a few polling periods
        for down, order in ((True, keys), (False, keys[::-1])):
            for k in order:
                cmds.append({"execute": "input-send-event", "arguments": {
                    "events": [{"type": "key", "data": {"down": down, "key": k}}]}})
                cmds.append(None)
    for cmd in cmds:
        if cmd is None:
            time.sleep(0.05)
            continue
        f.write(json.dumps(cmd) + "\n")
        f.flush()
        while True:  # skip asynchronous events until the command's answer
            reply = json.loads(f.readline())
            if "return" in reply or "error" in reply:
                break
        if "error" in reply:
            sys.exit("send_keys: %s" % reply["error"].get("desc"))
    s.close()


if __name__ == "__main__":  # also imported by send_pointer.py for keys_for
    main()
