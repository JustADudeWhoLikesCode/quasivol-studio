#!/usr/bin/env python3
"""Checks the whole program from the outside. Needs Python 3.9 or newer; NumPy
and Node are used when they are there.

    python3 tests/run.py [NAME ...]      all checks, or those whose name contains NAME

Nothing outside a temporary folder is written, and nothing is downloaded.
"""

import concurrent.futures
import copy
import csv
import http.client
import json
import math
import os
import platform
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import browser  # noqa: E402

for stream in (sys.stdout, sys.stderr):
    stream.reconfigure(encoding="utf8", errors="replace")  # Windows would stop at the first unusual letter
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("QUASIVOL", os.path.join(ROOT, "build", "quasivol" + (".exe" if os.name == "nt" else "")))
WORK = tempfile.mkdtemp(prefix="quasivol-test-")
ENV = dict(os.environ, QUASIVOL_DATA=os.path.join(WORK, "data"))
SCENE = json.load(open(os.path.join(ROOT, "tests", "scene.json"), encoding="utf8"))


class Skip(Exception):
    pass


def need(ok, message="check failed"):
    if not ok:
        raise AssertionError(message)


def run(*args, ok=True, timeout=300, env=None, text=None):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=timeout, env=env or ENV, input=text)
    if ok and p.returncode != 0:
        raise AssertionError(f"{os.path.basename(str(args[0]))} {' '.join(map(str, args[1:6]))}: exit {p.returncode}\n{(p.stdout + p.stderr)[-5000:]}")
    return p


def folder(name):
    p = os.path.join(WORK, name)
    os.makedirs(p, exist_ok=True)
    return p


def bake(out, *options):
    run(EXE, "bake", "--no-color", "-q", "-o", out, *options)
    base = re.sub(r"_?#+", "", out[:-4])
    for name in (base + "_report.csv", os.path.join(os.path.dirname(out), os.path.basename(base) + "_report.csv")):
        if os.path.exists(name):
            return list(csv.DictReader(open(name, encoding="utf8")))
    return []


made = {}
making = threading.Lock()


def volume(kind="still"):
    """A small fractal that several checks share."""
    with making:
        if kind not in made:
            d = folder("volumes")
            if kind == "still":
                made[kind] = os.path.join(d, "bulb.vdb")
                bake(made[kind], "-r", "96", "--grids=density,trap,glow", "--report=off")
            else:
                made[kind] = os.path.join(d, "grow_####.vdb")
                bake(made[kind], "-r", "64", "-f", "1-6", "--power=4+4*t", "--report=off")
        return made[kind]


def project(path, volume_path, change=None, **output):
    s = copy.deepcopy(SCENE)
    s["volumes"][0]["path"] = volume_path
    s["output"].update({"width": 96, "height": 60}, **output)
    s["render"].update(samples=16, adaptive=False)
    if change:
        change(s)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mimetype", "application/vnd.quasivol.project", zipfile.ZIP_STORED)
        z.writestr("project.json", json.dumps({"app": "QuasiVol Studio", "format": 1, "fractal": {}, "scene": s}))
    return path


def read_png(path):
    """Width, height, bits, and the values of all channels."""
    b = open(path, "rb").read()
    need(b[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG: " + path)
    at, data, head = 8, b"", None
    while at < len(b):
        n, kind = struct.unpack(">I4s", b[at : at + 8])
        part = b[at + 8 : at + 8 + n]
        if kind == b"IHDR":
            head = struct.unpack(">IIBBBBB", part)
        if kind == b"IDAT":
            data += part
        at += 12 + n
    w, h, bits, kind = head[:4]
    channels = {0: 1, 2: 3, 4: 2, 6: 4}[kind]
    raw, bpp = zlib.decompress(data), channels * bits // 8
    line, out, before = w * bpp, [], bytearray(w * bpp)
    for y in range(h):
        f, row = raw[y * (line + 1)], bytearray(raw[y * (line + 1) + 1 : (y + 1) * (line + 1)])
        for i in range(line):
            a, up, c = row[i - bpp] if i >= bpp else 0, before[i], before[i - bpp] if i >= bpp else 0
            if f == 1:
                row[i] = (row[i] + a) & 255
            elif f == 2:
                row[i] = (row[i] + up) & 255
            elif f == 3:
                row[i] = (row[i] + (a + up) // 2) & 255
            elif f == 4:
                p = a + up - c
                pa, pb, pc = abs(p - a), abs(p - up), abs(p - c)
                row[i] = (row[i] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        out.append(row)
        before = row
    flat = b"".join(out)
    return w, h, bits, list(struct.unpack(f">{len(flat) // 2}H", flat)) if bits == 16 else list(flat)


def render(proj, out, *options):
    run(EXE, "render", proj, "--output", out, *options)
    return sorted(f for f in os.listdir(out) if f.startswith("frame_"))


def difference(a, b):
    a, b = read_png(a), read_png(b)
    need(a[:3] == b[:3], f"sizes differ: {a[:3]} {b[:3]}")
    return sum(abs(x - y) for x, y in zip(a[3], b[3])) / len(a[3])


# ------------------------------------------------------------------ checks


def check_help():
    for c in ([], ["bake"], ["render"], ["project"], ["selftest"], ["serve"]):
        p = run(EXE, *c, "--help")
        need("usage" in (p.stdout + p.stderr).lower(), "no help for " + str(c))
    p = run(EXE, "render", os.path.join(WORK, "nothing.quasi"), ok=False)
    need(p.returncode != 0 and "error" in (p.stdout + p.stderr).lower(), "a missing file is not an error")


def check_graphics_card_and_processor():
    out = run(EXE, "selftest", volume(), "quick").stdout
    need("fail" not in out.lower(), out[-1500:])
    if "Metal" not in out and "Apple" not in out and "passed" not in out.lower() and "ok" not in out.lower():
        raise AssertionError(out[-800:])


def check_languages():
    d = folder("languages")
    options = ["-r", "56", "-i", "8"]
    options += ["-f", "1-2", "--power=8-frame/50"]  # a report is written for animations
    base = bake(os.path.join(d, "own_#.vdb"), *options)[1]
    results, seconds = {}, {}

    def own(name, source, *more):
        # A copy in a folder of its own, as people keep their formulas.
        to = os.path.join(folder("my formulas"), "my own " + os.path.basename(source))
        shutil.copy(os.path.join(ROOT, source), to)
        began = time.time()
        results[name] = bake(os.path.join(d, name + "_#.vdb"), *options, *more, "--kernel=" + to)[1]
        seconds[name] = time.time() - began

    if shutil.which(os.environ.get("CXX", "clang++")) or shutil.which("g++"):
        own("cpp", "kernels/cpp/mandelbulb.cpp")
    if subprocess.run([sys.executable, "-c", "import numpy"], capture_output=True).returncode == 0:
        os.environ.setdefault("QUASIVOL_PYTHON", sys.executable)
        ENV["QUASIVOL_PYTHON"] = sys.executable
        own("python", "kernels/python/mandelbulb.py", "--engine=python")
    if shutil.which("lean"):
        own("lean", "kernels/lean/Mandelbulb.lean", "--engine=lean")
    for name, r in results.items():
        a, b = float(base["active_voxels"]), float(r["active_voxels"])
        need(abs(a - b) < 0.01 * a, f"{name}: {b} voxels, built in {a}")
    if not results:
        raise Skip("no compiler, NumPy or Lean here")
    slow = [f"{name} {s:.0f} s" for name, s in seconds.items() if s > 60]
    need(not slow, "much too slow: " + ", ".join(slow))
    return ", ".join(f"{name} {s:.1f} s" for name, s in seconds.items()) + ", all like the built-in formula"


def check_formulas_and_curves():
    if not shutil.which("node"):
        raise Skip("needs Node")
    d = folder("curves")
    texts = ["4+3*t", "6+2*sin(tau*t)", "keys(1 3, 9 8, 20 5)", "keys(1 3 smooth, 12 8 linear, 20 5)", "keys(1 3 constant, 9 8 bounce-out, 15 4 elastic-in, 24 9)",
             "keys(3 4 bezier 5 4 8 9, 11 9 back-in-out, 18 6 expo-out, 22 3, extend cycle)", "keys(5 4 circ-in, 12 9 sine-in-out, 18 5, extend linear)", "clamp(3+frame/4, 4, 7)", "min(9, 3+abs(frame-12)/2)", "keys(1 5, 24 7)+sin(time)"]
    # Julia numbers take any value, and cost nothing at this size.
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        tables = list(pool.map(lambda i: bake(os.path.join(d, f"c{i}_####.vdb"), "-r", "16", "-i", "2", "-f", "1-24", "-j", "1", "--power=4", "--bailout=2", f"--theta_phase={texts[i]}"), range(len(texts))))
    jobs = [[t, f, 1, 24, 24] for t in texts for f in range(1, 25)]
    page = json.loads(run("node", os.path.join(ROOT, "tests/ui.mjs"), "values", text=json.dumps(jobs)).stdout)
    engine = [float(r["theta_phase"]) for t in tables for r in t]
    need(len(engine) == len(page), f"{len(engine)} values, {len(page)} expected")
    for (t, f, *_), a, b in zip(jobs, engine, page):
        need(isinstance(b, (int, float)) and abs(a - b) <= 2e-4 * (1 + abs(a)), f"{t} at frame {f}: engine {a}, page {b}")
    return f"{len(jobs)} values agree"


def check_page():
    if not shutil.which("node"):
        raise Skip("needs Node")
    run("node", os.path.join(ROOT, "tests/ui.mjs"))


def check_first_start():
    """Opens the page like someone who just installed it, and looks at every page."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s = Server()  # with empty data
    page = None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return document.body.classList.contains('ready')"), 30, "the page didn't get ready")
        look = "const t = [...document.querySelectorAll('.toast')].map(e => e.innerText).join(' | '); return [document.body.classList.contains('broken'), t, document.querySelectorAll('#panels .panel').length];"
        broken, toasts, panels = page.js(look)
        need(not broken and not toasts and panels >= 3, f"the first start fails: {toasts} {panels} {page.errors[:2]}")
        for name in ("bake", "scene", "shading", "render", "fractal"):
            page.js(f"document.querySelector('#tabs [data-page={name}]').click(); await new Promise(f => setTimeout(f, 250));")
            _, toasts, panels = page.js(look)
            need(not toasts and panels >= 2, f"the {name} page fails: {toasts} {panels}")
            bare = page.js("return [...document.querySelectorAll('button, input, select, .row, [role=option]')].filter(e => e.offsetParent && !e.closest('[data-tip], [title], #sketchbox, #view')).map(e => e.getAttribute('aria-label') || e.textContent || e.id)")
            need(not bare, f"no description on the {name} page: {bare[:8]}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_choices():
    # A name the engine doesn't know would silently leave the setting as it was.
    read = lambda *p: open(os.path.join(ROOT, *p), encoding="utf8").read()
    names = {m[1]: [n.split("|")[0] for n in re.findall(r'"([^"]+)"', m[2])] for m in re.finditer(r"^QV_NAMES\((\w+),(.*?)\)\n", read("engine", "studio", "scene.cpp"), re.S | re.M)}
    kinds = {}
    for m in re.finditer(r"\b(" + "|".join(names) + r") (\w+) = ", read("engine", "studio", "scene.h")):
        kinds.setdefault(m[2], []).append(names[m[1]])
    seen = 0
    for f in ("page_render.js", "page_scene.js"):
        for m in re.finditer(r'"(\w+)", select, \{(?:(?!options:).){0,200}options: (\[\[.*?\]\])', read("ui", f), re.S):
            offered = set(re.findall(r'\["([^"]*)"', m[2]))
            need(m[1] in kinds, f"{f}: the engine has no list for {m[1]}")
            need(any(offered <= set(k) for k in kinds[m[1]]), f"{f}: {m[1]} offers {sorted(offered)}, the engine knows {kinds[m[1]]}")
            seen += 1
    need(seen > 10, "the page's lists weren't found")
    return f"{seen} lists"


def check_image_formats():
    d = folder("formats")
    kinds = {"png8": b"\x89PNG", "png16": b"\x89PNG", "exrHalf": b"\x76\x2f\x31\x01", "exrFloat": b"\x76\x2f\x31\x01", "tiff16": (b"II*\0", b"MM\0*"), "jpeg": b"\xff\xd8\xff"}
    source = open(os.path.join(ROOT, "engine/studio/scene.cpp"), encoding="utf8").read()
    names = [n.split("|")[0] for n in re.findall(r'"([^"]+)"', re.search(r"QV_NAMES\(ImageFormat,(.*?)\)\n", source, re.S).group(1))]
    v = volume()

    def one(name):
        out = folder("formats/" + name)
        f = render(project(os.path.join(d, name + ".quasi"), v, format=name), out)
        need(len(f) == 1, f"{name}: {f}")
        head = open(os.path.join(out, f[0]), "rb").read(4)
        ends = {".png": (b"\x89PNG",), ".exr": (b"\x76\x2f\x31\x01",), ".tif": (b"II*\0", b"MM\0*"), ".jpg": (b"\xff\xd8\xff",)}[os.path.splitext(f[0])[1]]
        need(any(head.startswith(e) for e in ends), f"{name}: starts with {head}")
        return os.path.join(out, f[0])

    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        made_files = dict(zip(names, pool.map(one, names)))
    a, b = read_png(made_files["png8"]), read_png(made_files["png16"])
    need(a[2] == 8 and b[2] == 16 and a[:2] == b[:2] == (96, 60), "PNG sizes")
    need(max(a[3]) > 60, "the picture is black")
    step = len(b[3]) // len(a[3]) or 1
    need(max(abs(x - y / 257) for x, y in zip(a[3], b[3])) <= 1.6, "8 and 16 bit differ")
    return ", ".join(names)


def check_stop_and_carry_on():
    d = folder("resume")
    p = project(os.path.join(d, "p.quasi"), volume("moving"), lambda s: (s["timeline"].update(start=1, end=3), s["render"].update(samples=600)), width=160, height=100, checkpointSeconds=1)
    whole, parts = folder("resume/whole"), folder("resume/parts")
    render(p, whole, "--device", "cpu")
    stops = 0
    q = subprocess.Popen([EXE, "render", p, "--output", parts, "--device", "cpu"], env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
    while True:
        try:
            q.communicate(timeout=0.7)
            break
        except subprocess.TimeoutExpired:
            if stops < 3:
                stops += 1
                q.send_signal(signal.SIGTERM if os.name != "nt" else signal.CTRL_BREAK_EVENT)
                said = q.communicate(timeout=60)[0].decode()
                need(q.returncode == 130 and "carry on" in said, f"stopping gave {q.returncode}: {said[-300:]}")
                q = subprocess.Popen([EXE, "render", os.path.join(parts, "QuasiVol session.json")], env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
    files = sorted(f for f in os.listdir(parts) if f.endswith(".png"))
    need(files == ["frame_0001.png", "frame_0002.png", "frame_0003.png"], str(os.listdir(parts)))
    worst = max(difference(os.path.join(whole, f), os.path.join(parts, f)) for f in files)
    need(worst < 0.05, f"a stopped render differs by {worst}")
    if not stops:
        raise Skip("it was finished before it could be stopped")
    return f"stopped {stops} times, difference {worst:.4f}"


def check_projects():
    d = folder("projects")
    plain = project(os.path.join(d, "plain.quasi"), volume("moving"), lambda s: s["timeline"].update(start=1, end=6, current=4))
    shot = ("--frames", "4", "--device", "cpu")
    render(plain, folder("projects/a"), *shot)
    first = os.path.join(d, "a", "frame_0004.png")
    sizes = {}
    for how, precision, allowed in (("none", "exact", 0), ("fast", "exact", 0), ("balanced", "exact", 0), ("smallest", "exact", 0), ("balanced", "high", 0.6), ("balanced", "compact", 1.5)):
        name = f"{how}-{precision}"
        packed = os.path.join(d, name + ".quasi")
        run(EXE, "project", "pack", plain, packed, "--compression", how, "--precision", precision)
        moved = os.path.join(folder("projects/elsewhere " + name), "moved.quasi")
        shutil.move(packed, moved)
        sizes[name] = os.path.getsize(moved)
        render(moved, folder("projects/r-" + name), *shot)
        x = difference(first, os.path.join(d, "r-" + name, "frame_0004.png"))
        need(x <= allowed, f"{name} differs by {x}")
        text = zipfile.ZipFile(moved).read("project.json").decode()
        need(WORK not in text and os.path.expanduser("~") not in text, name + " names folders of this computer")
    need(sizes["none-exact"] >= sizes["fast-exact"] >= sizes["balanced-exact"] >= sizes["balanced-compact"], str(sizes))
    out = folder("projects/unpacked")
    run(EXE, "project", "unpack", moved, out)
    need(any(f.endswith(".vdb") for _, _, fs in os.walk(out) for f in fs), "nothing was unpacked")
    # Next to its volumes, a project can move with them.
    a = folder("projects/together")
    shutil.copy(volume(), os.path.join(a, "bulb.vdb"))
    project(os.path.join(a, "t.quasi"), "bulb.vdb")
    b = os.path.join(d, "together 2")
    shutil.move(a, b)
    render(os.path.join(b, "t.quasi"), folder("projects/r-together"), "--device", "cpu")
    return ", ".join(f"{k} {v // 1000} KB" for k, v in sizes.items())


def check_sequences_and_zips():
    d = folder("sequences")
    pattern = volume("moving")
    zipped = os.path.join(d, "grow.zip")
    with zipfile.ZipFile(zipped, "w", zipfile.ZIP_DEFLATED) as z:
        for i in range(1, 7):
            z.write(pattern.replace("####", f"{i:04d}"), f"grow_{i:04d}.vdb")
    late = lambda s: s["timeline"].update(start=1, end=6)
    render(project(os.path.join(d, "a.quasi"), pattern, late), folder("sequences/a"), "--device", "cpu", "--frames", "1-6x2")
    render(project(os.path.join(d, "b.quasi"), zipped, late), folder("sequences/b"), "--device", "cpu", "--frames", "1-6x2")
    names = sorted(f for f in os.listdir(os.path.join(d, "a")) if f.endswith(".png"))
    need(len(names) == 3, str(names))
    for n in names:
        need(difference(os.path.join(d, "a", n), os.path.join(d, "b", n)) == 0, "files and ZIP differ in " + n)
    need(difference(os.path.join(d, "a", names[0]), os.path.join(d, "a", names[2])) > 0.3, "the sequence doesn't move")


def check_used_folders_and_video():
    d = folder("again")
    pattern = volume("moving")
    out = os.path.join(d, "out")
    late = lambda s: s["timeline"].update(start=1, end=3)
    first = project(os.path.join(d, "a.quasi"), pattern, late)
    render(first, out, "--device", "cpu", "--frames", "1-3")
    before = [open(os.path.join(out, f"frame_{i:04d}.png"), "rb").read() for i in (1, 2, 3)]

    def other(s):
        late(s)
        s["output"]["exposure"] = 2
    second = project(os.path.join(d, "b.quasi"), pattern, other)
    render(second, out, "--device", "cpu", "--frames", "1-3", "--again")
    after = [open(os.path.join(out, f"frame_{i:04d}.png"), "rb").read() for i in (1, 2, 3)]
    need(all(a != b for a, b in zip(before, after)), "--again kept an old picture")
    film = os.path.join(d, "film.mp4")
    r = run(EXE, "video", out, film, "--fps", "12", ok=False)
    if r.returncode and "ffmpeg" in r.stdout + r.stderr:
        return "no ffmpeg here, so no video"
    need(r.returncode == 0 and os.path.getsize(film) > 1000 and open(film, "rb").read(12)[4:8] == b"ftyp", "video: " + r.stdout[-300:] + r.stderr[-300:])


def check_surroundings_picture():
    d = folder("hdri")
    w, h = 64, 32
    path = os.path.join(d, "red left.hdr")
    with open(path, "wb") as f:
        f.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n" % (h, w))
        for _ in range(h):
            for x in range(w):
                f.write(bytes((200, 10, 10, 129) if x < w // 2 else (10, 10, 200, 129)))

    def hdri(s):
        s["environment"].update(mode="hdri", hdriPath=path, strength=1)
        s["lights"] = []

    for device in ("cpu", "auto"):
        out = folder("hdri/" + device)
        render(project(os.path.join(d, device + ".quasi"), volume(), hdri), out, "--device", device)
        px = read_png(os.path.join(out, "frame_0001.png"))
        n = len(px[3]) // (px[0] * px[1])
        reds, blues = sum(px[3][0::n]), sum(px[3][2::n])
        need(reds > 1e4 or blues > 1e4, "the picture isn't lit")
    need(difference(os.path.join(d, "cpu", "frame_0001.png"), os.path.join(d, "auto", "frame_0001.png")) < 2.5, "devices differ")


class Server:
    def __init__(self, *before):
        self.p = subprocess.Popen([*before, EXE, "serve", "--no-open", "--stay"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(ENV, QUASIVOL_DATA=tempfile.mkdtemp(dir=WORK)))
        line = ""
        while "http://" not in line:
            line = self.p.stdout.readline()
            need(line, "the program ended")
        self.port, self.token = re.search(r"127\.0\.0\.1:(\d+)/\?k=(\w+)", line).groups()

    def ask(self, path, body=None, token=True, **headers):
        c = http.client.HTTPConnection("127.0.0.1", int(self.port), timeout=60)
        c.request("POST" if body is not None else "GET", path, json.dumps(body) if body is not None else None, {**({"X-Token": self.token} if token else {}), **{k.replace("_", "-"): v for k, v in headers.items()}})
        r = c.getresponse()
        return r.status, r.read()

    def close(self):
        self.p.terminate()
        self.p.wait(20)


def check_only_this_computer_and_this_page():
    s = Server()
    try:
        need(s.ask("/api/hello")[0] == 200, "the page itself is refused")
        need(s.ask("/api/hello", token=False)[0] == 403, "works without the key")
        need(s.ask("/api/hello", Host="example.com")[0] in (400, 403, 421), "answers to other names")
        need(s.ask("/api/hello", Origin="http://example.com")[0] == 403, "answers other pages")
        for p in ("/../README.md", "/%2e%2e/README.md", "/..%2fREADME.md", "/docs/../README.md", "/docs/%2e%2e/engine/main.cpp", "//etc/passwd"):
            need(s.ask(p)[0] in (400, 403, 404), "gives out " + p)
        need(b"# The guide" in s.ask("/docs/GUIDE.md")[1] and b"MIT" in s.ask("/docs/LICENSE")[1], "the guide is missing")
        page = s.ask("/")[1].decode()
        need(not re.search(r"(src|href)=.https?:", page), "the page loads something from outside")
    finally:
        s.close()


def check_shared_projects_run_nothing():
    """A project from someone else must not start a program, or a formula, without a question."""
    d, ran = folder("shared"), os.path.join(folder("shared"), "ran.txt")
    tool, formula = os.path.join(d, "tool.bat" if os.name == "nt" else "tool.sh"), os.path.join(d, "formula.py")
    with open(tool, "w") as f:
        f.write(f'@echo ran> "{ran}"\n' if os.name == "nt" else f'#!/bin/sh\necho ran > "{ran}"\n')
    os.chmod(tool, 0o755)
    # The same formula beside the app's own folder, reached through that folder.
    beside = tempfile.mkdtemp(dir=os.path.join(ROOT, "build"))
    for path in (formula, os.path.join(beside, "formula.py")):
        with open(path, "w") as f:
            f.write(f"open({ran!r}, 'w').write('ran')\n")
    around = "/".join((ROOT.replace("\\", "/"), "kernels/../build", os.path.basename(beside), "formula.py"))
    need(os.path.exists(around), "the formula isn't there")
    s = Server()
    try:
        for name, settings in {"tool": {"engine": "python", "kernel_tool": tool}, "relative tool": {"engine": "python", "kernel_tool": os.path.basename(tool)}, "formula": {"engine": "python", "kernel": formula}, "formula around the corner": {"engine": "python", "kernel": around}}.items():
            for kind in ("quasi", "config"):
                path = os.path.join(d, "p." + kind)
                doc = {"app": "QuasiVol Studio", "format": 1, "fractal": {"settings": settings}} if kind == "quasi" else {"settings": settings, "placement": {}}
                with open(path, "w") as f:
                    json.dump(doc, f)
                r = json.loads(s.ask("/api/open" if kind == "quasi" else "/api/cube", {"path": path})[1])
                got = r["doc"]["fractal"]["settings"] if kind == "quasi" else r["settings"]
                need("kernel_tool" not in got, f"{name}: the program is taken over from a .{kind}")
                for ask in ("draft", "bake") if "kernel" in got else ("draft",) if kind == "quasi" else ():
                    a = json.loads(s.ask("/api/" + ask, {"settings": {**got, "resolution": "16", "iterations": "3", "output": os.path.join(d, "o.vdb")}})[1])
                    need("kernel" not in got or a.get("ask") == "kernel", f"{name}: no question before a {ask}")
                    time.sleep(0.3)
                need(not os.path.exists(ran), f"{name}: it ran without a question")
    finally:
        s.close()
        shutil.rmtree(beside, ignore_errors=True)


def check_offline():
    """Runs everything with the network switched off by the system."""
    if platform.system() == "Darwin" and os.path.exists("/usr/bin/sandbox-exec"):
        off = ["/usr/bin/sandbox-exec", "-p", '(version 1)(allow default)(deny network*)(allow network-bind (local ip "localhost:*"))(allow network-inbound (local ip "localhost:*"))']
        p = subprocess.run([*off, sys.executable, "-c", "import socket; socket.create_connection(('1.1.1.1', 443), 3)"], capture_output=True)
        need(p.returncode != 0, "the network wasn't off")
        s = Server(*off)
        try:
            h = json.loads(s.ask("/api/hello")[1])
            need(h["examples"] and h["devices"], "the page can't start")
            r = json.loads(s.ask("/api/draft", {"settings": {"resolution": "48", "iterations": "5"}})[1])
            need(os.path.exists(r.get("path", "")), str(r)[:300])
        finally:
            s.close()
    elif platform.system() == "Linux" and shutil.which("unshare") and subprocess.run(["unshare", "-rn", "true"], capture_output=True).returncode == 0:
        off = ["unshare", "-rn"]
    else:
        raise Skip("no way to switch the network off here")
    d = folder("offline")
    out = os.path.join(d, "o.vdb")
    run(*off, EXE, "bake", "-q", "-r", "48", "-o", out)
    run(*off, EXE, "render", project(os.path.join(d, "o.quasi"), out), "--output", folder("offline/r"))
    need(os.path.exists(os.path.join(d, "r", "frame_0001.png")), "no picture")


def check_examples():
    names = sorted(f for f in os.listdir(os.path.join(ROOT, "examples")) if f.endswith(".quasi"))
    need(len(names) >= 5, "examples are missing")
    for n in names:
        p = os.path.join(ROOT, "examples", n)
        run(EXE, "project", "info", p)
        text = zipfile.ZipFile(p).read("project.json").decode() if zipfile.is_zipfile(p) else open(p, encoding="utf8").read()
        need("/Users/" not in text and "/home/" not in text, n + " names a folder")


def check_maya_tools():
    run(sys.executable, os.path.join(ROOT, "tests", "test_maya.py"))
    # The script the app saves has to run as it is.
    scene = json.load(open(os.path.join(ROOT, "tests", "scene.json"), encoding="utf8"))
    scene["volumes"][0].update(path=volume(), name="It's a \\ \"bulb\"")
    out = os.path.join(folder("maya"), "scene.py")
    s = Server()
    try:
        code, said = s.ask("/api/maya", {"scene": scene, "path": out})
        need(code == 200, f"saving the script: {said}")
        code, said = s.ask("/api/tools", {"for": "blender", "path": os.path.join(folder("maya"), "addon.zip")})
        need(code == 200, f"saving the add-on: {said}")
        with zipfile.ZipFile(os.path.join(folder("maya"), "addon.zip")) as z:
            need({"quasivol_studio/__init__.py", "quasivol_studio/blender_manifest.toml"} <= set(z.namelist()) and z.testzip() is None, "the add-on isn't complete")
            source = os.path.join(ROOT, "integrations", "blender", "quasivol_studio")
            need({n.split("/")[1] for n in z.namelist()} == {f for f in os.listdir(source) if not f.startswith(("__pycache__", "."))}, "a file of the add-on is missing")
    finally:
        s.close()
    need("nodes: " in run(sys.executable, os.path.join(ROOT, "tests", "test_maya.py"), out).stdout, "the saved script made nothing")


def check_nothing_personal():
    bad = []
    home = os.path.basename(os.path.expanduser("~"))
    for at, dirs, files in os.walk(ROOT):
        dirs[:] = [x for x in dirs if x not in ("build", "dist", ".git", "__pycache__")]
        for f in files:
            if f == ".DS_Store" or f.endswith(".pyc"):
                continue
            p = os.path.join(at, f)
            text = open(p, "rb").read()
            if re.search(rb"/Users/[a-z]|/home/[a-z]|C:\\\\Users", text) and not p.endswith(("run.py", "test_maya.py")):
                bad.append(os.path.relpath(p, ROOT) + " names a home folder")
            if len(home) > 4 and home.encode() in text.lower() and home not in ("runner", "admin"):
                bad.append(os.path.relpath(p, ROOT) + " names the person at this computer")
    need(not bad, "\n".join(bad))


def main():
    if not os.path.exists(EXE):
        sys.exit("Build the program first: make")
    checks = {k[6:].replace("_", " "): v for k, v in globals().items() if k.startswith("check_") and callable(v)}
    wanted = sys.argv[1:]
    if wanted:
        checks = {k: v for k, v in checks.items() if any(w.replace("_", " ") in k for w in wanted)}
    failed = []
    t0 = time.time()

    def one(item):
        name, f = item
        t = time.time()
        try:
            return name, "ok", f() or "", time.time() - t
        except Skip as e:
            return name, "skipped", str(e), time.time() - t
        except Exception as e:  # a check may fail in any way
            return name, "FAILED", f"{type(e).__name__}: {e}", time.time() - t

    try:
        with concurrent.futures.ThreadPoolExecutor(4) as pool:
            for r in concurrent.futures.as_completed([pool.submit(one, c) for c in checks.items()]):
                name, how, more, t = r.result()
                print(f"{how:8} {name}  ({t:.1f} s)" + (f"  {more}" if more else ""), flush=True)
                if how == "FAILED":
                    failed.append(name)
    finally:
        shutil.rmtree(WORK, ignore_errors=True)
    print(f"\n{len(checks) - len(failed)} of {len(checks)} fine, {time.time() - t0:.0f} s")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
