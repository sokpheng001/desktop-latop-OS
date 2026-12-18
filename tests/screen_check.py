# Project: Wyrm OS
# Date: 2026-12-01
# Authors: kwan, oda, sokpheng001
#
# Takes a screen dump of a running QEMU through its QMP socket and checks pixel colors.
# Usage: screen_check.py SOCKET DUMP.ppm WIDTH HEIGHT [--ref REF.ppm Y0 Y1] X,Y=RRGGBB...
# Exits 0 if the screen has that size, every listed pixel has that color and, with
# --ref, rows Y0 up to Y1 are exactly those of REF.ppm; otherwise prints what differs
# and exits 1. Used by tests/boot_test.sh.

import json
import socket
import sys


def qmp(sock_path, dump_path):
    """Ask QEMU for a screen dump in PPM format (QMP command "screendump")."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(10)
    s.connect(sock_path)
    f = s.makefile("rw")
    f.readline()  # greeting
    for cmd in ({"execute": "qmp_capabilities"},
                {"execute": "screendump", "arguments": {"filename": dump_path}}):
        f.write(json.dumps(cmd) + "\n")
        f.flush()
        while True:  # skip asynchronous events until the command's answer
            reply = json.loads(f.readline())
            if "return" in reply or "error" in reply:
                break
        if "error" in reply:
            sys.exit("screendump failed: %s" % reply["error"].get("desc"))
    s.close()


def read_ppm(path):
    """Width, height and RGB bytes of a binary PPM (P6, 8 bits per channel)."""
    data = open(path, "rb").read()
    fields, pos = [], 0
    while len(fields) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        if data[pos:pos + 1] == b"#":
            pos = data.index(b"\n", pos)
            continue
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        fields.append(data[pos:end])
        pos = end
    if fields[0] != b"P6" or fields[3] != b"255":
        sys.exit("not an 8-bit P6 PPM: %s" % path)
    return int(fields[1]), int(fields[2]), data[pos + 1:]


def main():
    sock_path, dump_path, width, height = sys.argv[1:5]
    args = sys.argv[5:]
    ref = None
    if args[:1] == ["--ref"]:
        ref = (args[1], int(args[2]), int(args[3]))
        args = args[4:]
    qmp(sock_path, dump_path)
    w, h, rgb = read_ppm(dump_path)
    bad = []
    if (w, h) != (int(width), int(height)):
        bad.append("screen is %dx%d, expected %sx%s" % (w, h, width, height))
    else:
        if ref:
            rw, rh, rrgb = read_ppm(ref[0])
            y0, y1 = ref[1], ref[2]
            if (rw, rh) != (w, h):
                bad.append("reference is %dx%d" % (rw, rh))
            else:
                for y in range(y0, y1):
                    row = slice(y * w * 3, (y + 1) * w * 3)
                    if rgb[row] != rrgb[row]:
                        x = next(i for i in range(w * 3) if rgb[row][i] != rrgb[row][i]) // 3
                        bad.append("row %d differs from %s from x=%d" % (y, ref[0], x))
                        break
        for spec in args:
            xy, want = spec.split("=")
            x, y = (int(v) for v in xy.split(","))
            i = (y * w + x) * 3
            got = "%02x%02x%02x" % (rgb[i], rgb[i + 1], rgb[i + 2])
            if got != want.lower():
                bad.append("pixel %d,%d is %s, expected %s" % (x, y, got, want))
    for line in bad:
        print(line)
    sys.exit(1 if bad else 0)


main()
