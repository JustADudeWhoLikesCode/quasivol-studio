# SPDX-License-Identifier: MIT
"""Reads a cube from a Maya ASCII file (.ma), without Maya. QuasiVol Studio runs it like this:

    python3 read_cube_ma.py FILE.ma --result-file OUT.txt [--object NAME] [--up y|z]

OUT.txt gets one line: "QUASIVOL_CUBE " and JSON, or "error: " and what is wrong.

It understands transforms with their parents and pivots, and keyframes. Expressions, constraints
and references need Maya itself: there, run quasivol_maya.py and use QuasiVol > Save the cube.
"""

import argparse
import bisect
import json
import math
import os
import re
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from quasivol_maya import cube_placement, matrix, multiply, placement  # noqa: E402

TOKEN = re.compile(r'"((?:[^"\\]|\\.)*)"|([^\s"]+)')
RATES = {"film": 24, "pal": 25, "ntsc": 30, "game": 15, "show": 48, "palf": 50, "ntscf": 60}
MAX_FRAMES = 20000


def statements(text):
    """The commands of a file, each as a list of words."""
    at, start, n = 0, 0, len(text)
    while at < n:
        c = text[at]
        if c == '"':
            at += 1
            while at < n and text[at] != '"':
                at += 2 if text[at] == "\\" else 1
        elif c == "/" and text[at:at + 2] == "//":
            end = text.find("\n", at)
            end = n if end < 0 else end
            text = text[:at] + " " * (end - at) + text[end:]
            at = end
        elif c == ";":
            words = [m.group(1) if m.group(1) is not None else m.group(2) for m in TOKEN.finditer(text, start, at)]
            if words:
                yield words
            start = at + 1
        at += 1


class Node:
    def __init__(self, kind, name, parent):
        self.kind, self.name, self.parent, self.attrs, self.inputs, self.children = kind, name, parent, {}, {}, []


def number(word):
    try:
        return float(word)
    except ValueError:
        return {"on": 1.0, "yes": 1.0, "true": 1.0, "off": 0.0, "no": 0.0, "false": 0.0}.get(word)


class Scene:
    """The nodes of a Maya ASCII file, their attributes and their keyframes."""
    def __init__(self, text):
        self.nodes, self.fps, self.range = [], 24.0, None
        links, here = [], None
        for w in statements(text):
            if w[0] == "createNode":
                name = w[w.index("-n") + 1] if "-n" in w else "node"
                parent = self.find(w[w.index("-p") + 1]) if "-p" in w else None
                here = Node(w[1], name, parent)
                self.nodes.append(here)
                if parent:
                    parent.children.append(here)
            elif w[0] == "select":
                here = None
            elif w[0] == "setAttr" and here:
                self.set(here, w[1:])
            elif w[0] == "connectAttr":
                ends = [x for x in w[1:] if not x.startswith("-")]
                if len(ends) >= 2:
                    links.append(ends[:2])
            elif w[0] == "currentUnit" and "-t" in w:
                unit = w[w.index("-t") + 1]
                self.fps = float(RATES.get(unit) or re.sub(r"[^\d.]", "", unit) or 24)
        for a, b in links:
            (na, _, attr_a), (nb, _, attr_b) = a.partition("."), b.partition(".")
            source, target = self.find(na), self.find(nb)
            if source and target:
                target.inputs[attr_b] = (source, attr_a)

    def find(self, name):
        """A node by its name, or by the end of its path if the name isn't unique."""
        parts = name.strip("|").split("|")
        for n in reversed(self.nodes):
            q = n
            for p in reversed(parts):
                if q is None or q.name != p:
                    break
                q = q.parent
            else:
                return n
        return None

    def set(self, node, w):
        attr, values, i, text = None, [], 0, False
        while i < len(w):
            x = w[i]
            if re.match(r"^-[A-Za-z]", x):
                if x == "-type":
                    text = w[i + 1] == "string"
                i += 1 if x in ("-av", "-c", "-ca") else 2
                continue
            if attr is None:
                attr = x.lstrip(".")
            else:
                values.append(x)
            i += 1
        if attr is None:
            return
        if text:
            m = re.search(r"playbackOptions .*?-min (-?[\d.]+) -max (-?[\d.]+)", " ".join(values))
            if m:
                self.range = [int(float(m.group(1))), int(float(m.group(2)))]
            return
        numbers = [v for v in map(number, values) if v is not None]
        m = re.match(r"^(\w+)\[(\d+)", attr)
        if m:
            width = {"ktv": 2, "vt": 3}.get(m.group(1), 1)
            node.attrs.setdefault(m.group(1), {})
            for k in range(0, len(numbers), width):
                node.attrs[m.group(1)][int(m.group(2)) + k // width] = numbers[k:k + width]
        else:
            node.attrs[attr] = numbers

    def value(self, node, short, axis, default, frame):
        """One number of a transform on a frame: ".tx", part of ".t", or its animation curve."""
        for key in (short + axis, short):
            if key in node.inputs:
                source, attr = node.inputs[key]
                if source.kind.startswith("animCurve"):
                    return curve(source, frame)
        if short + axis in node.attrs:
            return node.attrs[short + axis][0]
        v = node.attrs.get(short)
        return v["xyz".index(axis)] if v and len(v) == 3 else default

    def moves(self, node):
        while node:
            if any(s.kind.startswith("animCurve") for s, _ in node.inputs.values()):
                return True
            node = node.parent
        return False

    def local(self, node, frame):
        get = lambda s, d: [self.value(node, s, a, d, frame) for a in "xyz"]
        shift = lambda v: matrix([[1, 0, 0], [0, 1, 0], [0, 0, 1]], v)
        minus = lambda v: [-x for x in v]
        order = ["xyz", "yzx", "zxy", "xzy", "yxz", "zyx"][int((node.attrs.get("ro") or [0])[0])]
        s, sh = get("s", 1.0), get("sh", 0.0)
        rp, sp = get("rp", 0.0), get("sp", 0.0)
        shear = matrix([[1, sh[0], sh[1]], [0, 1, sh[2]], [0, 0, 1]])
        size = matrix([[s[0], 0, 0], [0, s[1], 0], [0, 0, s[2]]])
        out = shift(get("t", 0.0))
        for part in (shift(get("rpt", 0.0)), shift(rp), turn(get("r", 0.0), order), turn(get("ra", 0.0), "xyz"), shift(minus(rp)),
                     shift(get("spt", 0.0)), shift(sp), shear, size, shift(minus(sp))):
            out = multiply(out, part)
        return out

    def world(self, node, frame):
        m = self.local(node, frame)
        while node.parent and (node.attrs.get("it") or [1])[0]:
            node = node.parent
            m = multiply(self.local(node, frame), m)
        return m

    def cubes(self):
        """(transform, center, size, is a plain cube) of every polygon object."""
        for n in self.nodes:
            if n.kind != "mesh" or not n.parent or (n.attrs.get("io") or [0])[0]:
                continue
            made = n.inputs.get("i", (None,))[0]
            while made is not None and made.kind != "polyCube":
                made = made.inputs.get("ip", (None,))[0]
            if made is not None:
                get = lambda k: (made.attrs.get(k) or [1])[0]
                yield n.parent, [0, 0, 0], [get("w"), get("h"), get("d")], get("sw") == get("sh") == get("sd") == 1
                continue
            points = list(n.attrs.get("vt", {}).values())
            if points:
                lo, hi = [min(p[i] for p in points) for i in range(3)], [max(p[i] for p in points) for i in range(3)]
                yield n.parent, [(a + b) / 2 for a, b in zip(lo, hi)], [(b - a) or 2 for a, b in zip(lo, hi)], len(points) == 8


def turn(degrees, order):
    """The matrix of a rotation whose axes are applied in the given order."""
    m = matrix([[1, 0, 0], [0, 1, 0], [0, 0, 1]])
    for axis in order:
        a = math.radians(degrees["xyz".index(axis)])
        c, s = math.cos(a), math.sin(a)
        m = multiply(matrix({"x": [[1, 0, 0], [0, c, -s], [0, s, c]], "y": [[c, 0, s], [0, 1, 0], [-s, 0, c]], "z": [[c, -s, 0], [s, c, 0], [0, 0, 1]]}[axis]), m)
    return m


def curve(node, frame):
    """The value of an animation curve. Smooth tangents are worked out so that they don't overshoot, like Maya's automatic ones."""
    keys = [v for _, v in sorted(node.attrs.get("ktv", {}).items())]
    if not keys:
        return 0.0
    times = [k[0] for k in keys]
    i = bisect.bisect_right(times, frame) - 1
    if i < 0 or len(keys) == 1:
        return keys[0][1]
    if i >= len(keys) - 1:
        return keys[-1][1]
    kind = lambda name, k: int((node.attrs.get(name, {}).get(k) or node.attrs.get("tan") or [18])[0])
    (t0, y0), (t1, y1) = keys[i], keys[i + 1]
    span = t1 - t0
    if kind("kot", i) == 5:  # step
        return y0
    if kind("kot", i) == 17:
        return y1 if frame > t0 else y0
    d, t = (y1 - y0) / span, (frame - t0) / span

    def slope(k, name):
        if kind(name, k) == 2:
            return d
        if kind(name, k) == 3 or k == 0 or k == len(keys) - 1:
            return 0.0
        a, b = times[k] - times[k - 1], times[k + 1] - times[k]
        u, v = (keys[k][1] - keys[k - 1][1]) / a, (keys[k + 1][1] - keys[k][1]) / b
        return 0.0 if u * v <= 0 else 3 * (a + b) / ((2 * b + a) / u + (b + 2 * a) / v)

    m0, m1 = slope(i, "kot"), slope(i + 1, "kit")
    return y0 * (2 * t ** 3 - 3 * t ** 2 + 1) + y1 * (3 * t ** 2 - 2 * t ** 3) + span * (m0 * (t ** 3 - 2 * t ** 2 + t) + m1 * (t ** 3 - t ** 2))


def read(path, name, up):
    """Finds the cube and returns its placement for every frame."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    if not text.startswith("//Maya ASCII"):
        raise RuntimeError("this isn't a Maya ASCII file")
    scene = Scene(text)
    found = list(scene.cubes())
    if not found:
        raise RuntimeError("there is no polygon cube in this file")
    found.sort(key=lambda c: (not c[3], "cube" not in c[0].name.lower()))
    if name:
        found.sort(key=lambda c: c[0].name != name)
        if found[0][0].name != name:
            raise RuntimeError("there is no polygon object named %s in this file" % name)
    node, center, size, plain = found[0]
    first, last = scene.range or [1, 1]
    if not scene.moves(node):
        last = first
    if last - first >= MAX_FRAMES:
        raise RuntimeError("the scene is %d frames long; %d is the most that can be read" % (last - first + 1, MAX_FRAMES))
    p = placement(node.name, first, last, scene.fps, lambda f, near: cube_placement(scene.world(node, f), center, size, up == "y", near))
    p["file"] = path
    if scene.range:
        p["last"] = scene.range[1]
    notes = [] if plain else [node.name + " isn't a plain cube, so the box around it was used"]
    return {"placement": p, "objects": [c[0].name for c in found][:200], "notes": notes}


def main():
    """Writes what was found, or the error, into the result file."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("file")
    ap.add_argument("--object")
    ap.add_argument("--up", choices=("y", "z"), default="y", help="Maya's up axis (it is a preference, not part of the file)")
    ap.add_argument("--result-file", required=True)
    a = ap.parse_args()
    try:
        line = "QUASIVOL_CUBE " + json.dumps(read(os.path.abspath(a.file), a.object, a.up), ensure_ascii=False)
    except (RuntimeError, OSError, ValueError, IndexError, KeyError) as e:
        line = "error: " + (str(e) or type(e).__name__)
    with open(a.result_file, "w", encoding="utf-8") as f:
        f.write(line + "\n")


main()
