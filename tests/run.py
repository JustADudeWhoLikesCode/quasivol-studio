#!/usr/bin/env python3
"""Checks the whole program from the outside. Needs Python 3.9 or newer; NumPy
and Node are used when they are there.

    python3 tests/run.py [NAME ...]      all checks, or those whose name contains NAME

Nothing outside a temporary folder is written, and nothing is downloaded.
"""

import array
import base64
import concurrent.futures
import copy
import csv
import http.client
import io
import json
import math
import os
import platform
import random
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
ENV = dict(os.environ, QUASIVOL_NO_TERMINAL="1", QUASIVOL_DATA=os.path.join(WORK, "data"), QUASIVOL_NO_FILE_WINDOWS="1")
SCENE = json.load(open(os.path.join(ROOT, "tests", "scene.json"), encoding="utf8"))


class Skip(Exception):
    pass


def need(ok, message="check failed"):
    if not ok:
        raise AssertionError(message)


def run(*args, ok=True, timeout=300, env=None, text=None):
    p = subprocess.run([str(a) for a in args], capture_output=True, encoding="utf8", errors="replace", timeout=timeout, env=env or ENV, input=text)
    if ok and p.returncode != 0:
        raise AssertionError(f"{os.path.basename(str(args[0]))} {' '.join(map(str, args[1:6]))}: exit {p.returncode}\n{(p.stdout + p.stderr)[-5000:]}")
    return p


def folder(name):
    p = os.path.join(WORK, name)
    os.makedirs(p, exist_ok=True)
    return p


def bake(out, *options):
    """Bakes and returns the rows of the report, if one was written."""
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
    """Writes a small project with a volume. change: a function that edits its scene."""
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
    """Every command explains itself, and a missing file is an error."""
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
    """C++, Python and Lean give the same fractal as the built-in formula."""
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
        own("python", "kernels/python/mandelbulb.py")  # its ending says the language
    if shutil.which("lean"):
        own("lean", "kernels/lean/Mandelbulb.lean", "--engine=lean")
    # The same flat formula gives the same relief in every language.
    sphere, flat = os.path.join(d, "box.obj"), {}
    write_obj(sphere, BOX, BOX_FACES)
    sample = {"cpp": "kernels/cpp/circles_2d.cpp", "python": "kernels/python/circles_2d.py", "lean": "kernels/lean/Circles2D.lean"}
    for name in results:
        r = bake(os.path.join(d, name + "_flat_#.vdb"), "-r", "64", "-f", "1-2", "--mesh=" + sphere, "--relief=formula", "--freedom=0.5",
                 *([] if name == "cpp" else ["--engine=" + name]), "--kernel=" + os.path.join(ROOT, sample[name]))[1]
        flat[name] = float(r["active_voxels"])
    need(not flat or max(flat.values()) - min(flat.values()) <= 0.005 * max(flat.values()), f"reliefs differ: {flat}")
    for name, r in results.items():
        a, b = float(base["active_voxels"]), float(r["active_voxels"])
        need(abs(a - b) < 0.01 * a, f"{name}: {b} voxels, built in {a}")
    if not results:
        raise Skip("no compiler, NumPy or Lean here")
    slow = [f"{name} {s:.0f} s" for name, s in seconds.items() if s > 60]
    need(not slow, "much too slow: " + ", ".join(slow))
    return ", ".join(f"{name} {s:.1f} s" for name, s in seconds.items()) + ", all like the built-in formula"


def check_formulas_and_curves():
    """The page and the engine read formulas and curves the same way."""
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
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        look = "const t = [...document.querySelectorAll('.toast')].map(e => e.innerText).join(' | '); return [document.body.classList.contains('broken'), t, document.querySelectorAll('#panels .panel').length];"
        page.js("await rested(250); return 1")  # the panels come with the first drawing
        broken, toasts, panels = page.js(look)
        need(not broken and not toasts and panels >= 3, f"the first start fails: {toasts} {panels} {page.errors[:2]}")
        for name in ("bake", "scene", "shading", "render", "config", "fractal"):
            page.js(f"document.querySelector('#tabs [data-page={name}]').click(); await rested(250);")
            _, toasts, panels = page.js(look)
            need(not toasts and panels >= 2, f"the {name} page fails: {toasts} {panels}")
            bare = page.js("return [...document.querySelectorAll('button, input, select, .row, [role=option]')].filter(e => e.offsetParent && !e.closest('[data-tip], [title], #sketchbox, #view')).map(e => e.getAttribute('aria-label') || e.textContent || e.id)")
            need(not bare, f"no description on the {name} page: {bare[:8]}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_code_page():
    """Writes, imports, runs, breaks and stops formulas on the Code page."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page, d = Server(), None, folder("code")
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        js = page.js
        page.wait(lambda: js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        js("""Object.assign(window, { core: await import('/core.js'), code: await import('/code.js'), v: await import('/viewport.js'), rest: (t = 150) => rested(t) });
            window.S = core.S; window.press = (t, all = document) => { const b = [...all.querySelectorAll('button')].find(b => b.offsetParent && b.textContent.trim().startsWith(t)); if (!b) throw Error('no button ' + t); b.click(); return rest(300); };
            window.like = n => S.hello.kernels.find(k => k.name.toLowerCase().startsWith(n)).path;
            window.become = t => { const e = code.file().ed; e.put(0, e.text.length, t); };""")

        steps = []

        def ends(how, seconds=120):
            js("await rest(300)")
            began = time.time()
            calm = 0  # a run needs a moment to begin, so only a state that stays counts
            while calm < 4 and time.time() < began + seconds:
                busy = js("const d = document.querySelector('#code_say').dataset.how; return !['good', 'bad'].includes(d) || core.S.draft.busy || !!core.S.draft.wanted")
                calm = 0 if busy else calm + 1
                time.sleep(0.15)
            steps.append(round(time.time() - began, 1))
            js("await rest()")
            got, said = js("return [document.querySelector('#code_say').dataset.how, document.querySelector('#code_text').textContent]")
            need(got == how, f"{got} instead of {how} after {steps} s, {js('return code.file().name')}: {said[:300]}")
            return said

        hidden = "return !document.querySelector('[data-page=code]').offsetParent"
        need(js(hidden), "the Code page isn't hidden at first")
        js("document.querySelector('#m_file').click(); await rest(); await press('Run custom programming')")
        need(js("return S.page") == "code" and not js(hidden), "File > Run custom programming doesn't open the page")
        js("await code.newCode('python', ''); code.file().ed.box.focus()")
        for c in "if a:\nb":
            special = dict(key="Enter", code="Enter", windowsVirtualKeyCode=13, text="\r") if c == "\n" else dict(key=c, text=c)
            page.call("Input.dispatchKeyEvent", type="keyDown", **special)
            page.call("Input.dispatchKeyEvent", type="keyUp", key=special["key"])
        need(js("return code.file().ed.text") == "if a:\n    b", "typing doesn't indent")
        js("await code.newCode('python', like('mandelbulb.py')); await press('▶ Run')")
        ends("good")
        js("become(code.file().ed.text.replace('import math', 'import math\\nx = = 1'))")
        need(js("await rest(); return document.querySelector('#code_say').dataset.how") == "changed", "a change isn't noticed")
        js("await press('▶ Run')")
        need("line 4" in ends("bad") and js("return code.file().ed.mark") == 4, "the mistake isn't shown at its line")
        js("become(code.file().ed.text.replace('x = = 1', 'print(\"<b>7</b>\")')); await press('▶ Run')")
        ends("good")
        need("<b>7</b>" in js("return document.querySelector('#code_said').textContent"), "what a formula prints isn't shown")
        # Pressing Run while it runs starts over once. The runs must not keep stopping each other.
        js("for (const t of [40, 500, 0]) { await press('▶ Run'); await rest(t); }")
        page.wait(lambda: js("return !core.S.draft.busy && !core.S.draft.wanted && document.querySelector('#code_say').dataset.how") == "good", 150, "pressing Run several times never comes to an end")
        need(js("await rest(600); return document.querySelector('#code_say').dataset.how") == "good", "a run that is done starts again by itself")
        js("become('from quasivol_kernel import run\\ndef iterate(p, x, y, z):\\n    while True: pass\\nrun(iterate)'); await press('▶ Run'); await rest(1200); await press('Stop')")
        need("Stopped" in ends("bad"), "an endless formula can't be stopped")
        # An included formula stays as it is, and a file from elsewhere runs only after a yes.
        js("await code.openCode(like('burning_ship')); code.file().ed.insert('# mine\\n')")
        need(js("return [code.file().name, code.file().path]") == ["burning_ship_mine.py", ""], "changing an included formula doesn't make a copy")
        foreign, proof = os.path.join(d, "from elsewhere.py"), os.path.join(d, "it ran")
        with open(os.path.join(ROOT, "kernels/python/mandelbulb.py"), encoding="utf8") as f, open(foreign, "w", encoding="utf8") as g:
            g.write(f"open({proof!r}, 'w').close()\n" + f.read())
        js(f"await code.openCode({json.dumps(foreign)}); await press('▶ Run'); await press(\"Don't run\"); await rest(500)")
        need(not os.path.exists(proof), "a file from elsewhere ran without a yes")
        js("await press('▶ Run'); await press('I trust it')")
        ends("good")
        need(os.path.exists(proof), "the file didn't run after the yes")
        r = js(f"return await core.api('kernel', {{ do: 'save', path: {json.dumps(foreign)}, text: code.file().ed.text + '# other\\n' }})")
        need(r["trusted"] is False, "a change made elsewhere is still trusted")
        for bad in ("notes.txt", "p.quasi"):
            open(os.path.join(d, bad), "w").close()
            need(js(f"return await core.api('kernel', {{ do: 'read', path: {json.dumps(os.path.join(d, bad))} }}).then(() => 0, () => 1)"), f"{bad} opens as a formula")
        # Every language that is here.
        for language in ("cpp", "lean"):
            if js(f"return !!S.hello.tools.{language}"):
                js(f"await code.newCode('{language}', S.hello.kernels.find(k => k.language === '{language}').path); await press('▶ Run')")
                ends("good", 150)
        kept = js("await rest(900); return (await core.api('kernel', { do: 'kept' })).files.length")
        need(kept >= 4, f"open files aren't remembered: {kept}")
        bare = js("return [...document.querySelectorAll('button, input, select, .row, [role=option]')].filter(e => e.offsetParent && !e.closest('[data-tip], [title], #sketchbox, #view')).map(e => e.id || e.textContent)")
        need(not bare, f"no description: {bare[:8]}")
        js("core.emit('hide-code'); await rest()")
        waited = ", ".join(map(str, steps))
        need(js(hidden) and js("return S.page") == "fractal", "the page can't be hidden again")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
        return f"waited {waited} s"
    finally:
        if page:
            page.close()
        s.close()


def check_timeline():
    """Uses the timeline and Scene Config with the mouse and the keyboard."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        page.js("""const c = await import('/channels.js'), core = await import('/core.js'), v = await import('/viewport.js'), rest = () => rested(150);
            Object.assign(window, { c, core, rest }); c.startCurve('power', 8, 5); await rest();
            c.setFrame(60); core.S.selection = 'camera'; v.toggleObjectKey(v.selected('camera')); await rest();
            const b = document.querySelector('#editors [data-v=timeline]'); if (b.getAttribute('aria-expanded') !== 'true') b.click(); await rest();""")
        keys = lambda: page.js("await rest(); return [c.C().power.keys.map(k => k.f), core.S.doc.scene.camera.keys.map(k => k.frame), [c.T().start, c.T().end]]")
        left, top, width = page.js("const r = document.querySelector('#tc').getBoundingClientRect(); return [r.left, r.top, r.width]")

        def drag(a, b, y, x=lambda f: left + 10 + (f - 1 + 2.38) / 123.76 * (width - 20)):
            for kind, f in (("mouseMoved", a), ("mousePressed", a), *(("mouseMoved", a + (b - a) * i / 5) for i in range(1, 6)), ("mouseReleased", b)):
                page.call("Input.dispatchMouseEvent", type=kind, x=x(f), y=top + y, button="left", buttons=int(kind != "mouseReleased"), clickCount=1)

        def key(name, code, number, held=0):
            for kind in ("keyDown", "keyUp"):
                page.call("Input.dispatchKeyEvent", type=kind, key=name, code=code, windowsVirtualKeyCode=number, modifiers=held)

        def now(what, *want):
            got = keys()
            need(got == list(want), f"{what}: {got} instead of {list(want)}")

        now("the start", [1, 120], [60], [1, 120])
        drag(120, 80, 40 + 24 * 1.5)
        now("dragging a keyframe", [1, 80], [60], [1, 120])
        drag(60, 90, 40 + 12)  # in the row for all, past another keyframe
        now("dragging in the row for all", [1, 80], [90], [1, 120])
        key("z", "KeyZ", 90, 4 if sys.platform == "darwin" else 2)
        now("undo", [1, 80], [60], [1, 120])
        drag(120.4, 100, 30)
        now("dragging the end of the range", [1, 80], [60], [1, 100])
        # keyframes in the same place take turns
        page.js("""const k = await import('/channels.js'); k.startCurve('twist' in k.CHANNELS ? 'twist' : 'phi_phase', 0, 90); c.C().power.keys[0].f = 1; c.selectNone(); await rest();""")
        picked = lambda: page.js("await rest(); return Object.entries(c.C()).map(([n, x]) => [n, x.keys.filter(k => k.s).map(k => k.f)]).filter(x => x[1].length)")
        turns = []
        for _ in range(4):
            drag(1, 1, 40 + 12)
            turns.append(picked())
        need(len(turns[0]) == 2 and len(turns[1]) == 1 and len(turns[2]) == 1 and turns[1] != turns[2] and turns[3] == turns[0], f"keyframes on top of each other don't take turns: {turns}")
        # going back to the start while it plays starts again from there, and it goes on playing
        went = page.js("""const out = [], wait = ms => new Promise(r => setTimeout(r, ms)); c.setFrame(60); document.querySelector('#t_play').click(); await wait(400); out.push(core.S.frame);
            document.querySelector('#t_start').click(); await wait(300); out.push(core.S.frame); await wait(400); out.push(core.S.frame); document.querySelector('#t_play').click(); await rest(); return out;""")
        need(went[0] > 60 and went[1] < 40 and went[1] < went[2] < 60, f"restarting while it plays: {went}")
        page.js("const t = await import('/time.js'); t.setRate(23.976); document.querySelector('#tabs [data-page=config]').click(); await rest();")
        need(page.js("return [...document.querySelectorAll('#panels select')].some(e => e.value === '23.976')"), "Scene Config doesn't show the frame rate")
        bare = page.js("return [...document.querySelectorAll('button, input, select, .row, [role=option]')].filter(e => e.offsetParent && !e.closest('[data-tip], [title], #sketchbox, #view')).map(e => e.id || e.textContent)")
        need(not bare, f"no description: {bare[:8]}")
        file = os.path.join(folder("timeline"), "t.quasi")
        saved = page.js(f"const path = {json.dumps(file)}; await core.api('save', {{ path, doc: core.S.doc }}); return (await core.api('open', {{ path }})).doc.scene.timeline.fps")
        need(saved == 23.976, f"the frame rate isn't saved: {saved}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_keyframes_and_checkboxes():
    """A changed value is only kept once its diamond is clicked, and a setting's checkbox keeps its value."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        got = page.js("""const c = await import('/channels.js'), core = await import('/core.js'), v = await import('/viewport.js'), rest = () => rested(120), out = {};
            const row = l => [...document.querySelectorAll('.row')].find(r => r.offsetParent && r.querySelector('label')?.textContent === l), box = () => document.querySelector('#ch_power'), dia = () => row('Power').querySelector('.dia');
            const type = async x => { box().focus(); box().value = x; box().dispatchEvent(new Event('input')); box().blur(); await rest(); }, at = async f => { c.setFrame(f); await rest(); };
            const look = () => [+box().value, box().dataset.key, c.C().power?.keys.length || 0];
            c.startCurve('power', 8, 8); await at(30); out.moves = look();
            await type(4); out.typed = look(); await at(31); out.left = look(); await at(30); out.back = look();
            await type(5); dia().click(); await rest(); out.kept = look();
            await type(6); out.over = look(); core.undo(); await rest(); out.undone = look();
            await type(6); dia().click(); await rest(); out.changed = look(); dia().click(); await rest(); out.removed = look();
            const p = await import('/prefs.js'); p.setPref('autoKey', true); await type(3); out.auto = look(); p.setPref('autoKey', false);
            const t = row('Twist').querySelector('.gate'), twist = document.querySelector('#ch_phi_phase'); c.setValue('phi_phase', 40); await rest();
            t.click(); await rest(); out.off = [c.get('phi_phase'), twist.value, twist.disabled, t.disabled]; t.click(); await rest(); out.on = [String(c.get('phi_phase')), twist.disabled];
            core.S.selection = 'camera'; await at(10); v.toggleObjectKey(v.selected('camera')); await at(50); const cam = v.selected('camera'), x = () => v.transformOf(cam).position[0], x0 = x();
            core.edit(null, () => v.setTransform(cam, { position: [9, 0, 0] })); await rest(); out.object = [x(), v.objectState(cam), cam.o.keys.length]; await at(51); await at(50); out.objectBack = [x() === x0, v.objectState(cam)];
            core.edit(null, () => v.setTransform(cam, { position: [9, 0, 0] })); v.toggleObjectKey(cam); await rest(); out.objectKept = [x(), v.objectState(cam), cam.o.keys.length];
            // focus: 8 at frame 10, 4 at 50, and between them on the way
            core.edit(null, () => v.setTransform(cam, {}, { focus: 4, fStop: 1 })); v.toggleObjectKey(cam); await at(30); core.S.doc.scene.timeline.interpolation = 'linear'; const n = v.cameraNow(); out.focus = [n.focusDistance, +n.fStop.toFixed(3), core.S.doc.scene.camera.focusDistance];
            document.querySelector('[data-page=scene]').click(); await rest(); core.S.selection = ''; core.emit('select'); await rest(); out.panel = [...document.querySelectorAll('.panel')].some(p => p.querySelector('summary')?.textContent === 'Camera');
            return out;""")
        want = {"moves": [8, "moves", 2], "typed": [4, "loose", 2], "left": [8, "moves", 2], "back": [8, "moves", 2], "kept": [5, "key", 3], "over": [6, "loose", 3], "undone": [5, "key", 3], "changed": [6, "key", 3], "removed": [8, "moves", 2],
                "auto": [3, "key", 3], "off": ["0", "40", True, False], "on": ["40", False], "object": [9, "loose", 1], "objectBack": [True, "moves"], "objectKept": [9, "key", 2], "focus": [6, 1.9, 8], "panel": True}
        wrong = {k: (got.get(k), x) for k, x in want.items() if got.get(k) != x}
        need(not wrong, f"(is, should be): {wrong}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_warnings():
    """What the app says before a bake, a render or a save that looks like a mistake."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    d = folder("warnings")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        got = page.js("""const core = await import('/core.js'), c = await import('/channels.js'), b = await import('/page_bake.js'), r = await import('/page_render.js'), p = await import('/prefs.js'), k = await import('/checks.js'), v = await import('/viewport.js'), S = core.S, out = {};
            const rest = ms => rested(ms), until = async (f, ms = 20000) => { for (let i = 0; i < ms / 40; i++) { if (f()) return true; await rest(40); } return false; };
            const shown = () => [...document.querySelectorAll('dialog .findings li')].map(x => x.textContent);
            // Starts something, notes what it says, and presses a button of the window.
            const go = async (start, press, never) => { const done = start(); if (!(await until(shown_or(done)))) return ['nothing was said']; const said = shown(); if (!said.length) return []; if (never) document.querySelector('#never').checked = true;
              const buttons = [...document.querySelectorAll('dialog .actions button')]; (buttons.find(x => x.textContent === press) || buttons[0]).click(); await rest(50); await done; return [...said, buttons.map(x => x.textContent).join('|')]; };
            const shown_or = done => { let over = false; Promise.resolve(done).then(() => { over = true; }); return () => over || shown().length > 0; };
            const idle = () => until(() => !Object.values(S.jobs).some(j => j.state === 'running'));
            c.put('resolution', 48); S.doc.fractal.output = '""" + d.replace(os.sep, "/") + """/a.vdb';
            out.fine = await go(() => b.bake()); out.baked = await until(() => v.isBaked()); await idle();
            out.repeat = await go(() => b.bake(), 'Cancel');
            c.put('power', 5); out.replace = await go(() => b.bake(), 'Use a new name'); await until(() => v.isBaked()); await idle(); out.name = S.doc.fractal.output;
            S.hello.memory = 1e6; c.put('resolution', 1024); out.memory = await go(() => b.bake(), 'Cancel'); S.hello.memory = 64e9; c.put('resolution', 48);
            c.startCurve('power', 8, 5); c.put('resolution', 40); S.doc.scene.timeline.end = 3; S.doc.fractal.output = '""" + d.replace(os.sep, "/") + """/b.vdb'; c.setFrame(2); c.setValue('power', 3); await rest(100);
            out.unkeyed = await go(() => b.bake(), 'Add keyframes'); out.keys = [c.C().power.keys.length, c.loose?.('power') ?? null]; await until(() => v.isBaked()); await idle();
            c.put('kernel', '/nowhere/mine.py'); out.missing = await go(() => b.bake()); delete S.doc.fractal.settings.kernel;
            S.doc.scene.output.folder = '""" + d.replace(os.sep, "/") + """'; S.doc.scene.lights.forEach(l => { l.visible = false; }); S.doc.scene.environment.strength = 0;
            out.dark = await go(() => k.checkRender(1), 'Proceed anyway', true); out.quiet = [p.pref('quiet'), await go(() => k.checkRender(1))];
            S.doc.scene.volumes[0].visible = false; out.nothing = await go(() => k.checkRender(1)); k.allWarnings(); out.again = p.pref('quiet').length;
            return out;""")
        need(got["fine"] == [] and got["baked"], f"a first small bake: {got['fine']}")
        has = {"repeat": "there already", "replace": "will be replaced", "memory": "of memory", "unkeyed": "without a keyframe", "missing": "can't be found", "dark": "Nothing gives light", "nothing": "No volume is visible"}
        for k, words in has.items():
            need(any(words in x for x in got[k]), f"{k}: {got[k]}")
        need(all("Proceed anyway" in got[k][-1] for k in has if k != "missing") and "Proceed" not in got["missing"][-1], "the buttons: " + str({k: got[k][-1] for k in has}))
        need(got["name"].endswith("a_2.vdb") and os.path.exists(os.path.join(d, "a_2.vdb")), "the new name: " + got["name"])
        need(got["keys"][0] == 3, f"adding keyframes: {got['keys']}")
        need("dark" in got["quiet"][0] and got["quiet"][1] == [] and got["again"] == 0, f"never show again: {got['quiet']}, {got['again']}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_settings_search():
    """Help > Search settings finds a setting by other words too, and opens its page and panel."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        got = page.js("""const f = await import('/find.js'), core = await import('/core.js'), out = {}, rest = ms => rested(ms);
            // The panels are built anew all the time, as when a volume's first picture arrives. The mark has to survive that.
            const again = setInterval(() => core.refresh(true), 15);
            for (const [words, name] of [['bailout', 'Escape distance'], ['resolution', 'Resolution'], ['depth of field', ''], ['hdri', ''], ['frames per second', 'Frames per second'], ['lightning branches', ''], ['undo cache', ''], ['pack meshes', 'Meshes'], ['qqqq', '']]) {
              f.openFind(); const i = document.querySelector('.find input'), n = +(document.querySelector('.find .note')?.textContent.match(/\\d+/) || [0])[0]; i.value = words; i.dispatchEvent(new Event('input'));
              const hits = [...document.querySelectorAll('.hit')], b = hits.find(h => h.querySelector('b').textContent === name) || hits[0];
              const r = out[words] = [n, hits.length, hits[0]?.querySelector('b').textContent || '', b?.querySelector('.size').textContent || ''];
              if (!b) { document.querySelector('dialog .actions button').click(); continue; }
              document.querySelector('.found')?.classList.remove('found'); b.click();
              for (let k = 0; k < 200 && !document.querySelector('dialog.settings, .found'); k++) await rest(50);
              const d = document.querySelector('dialog.settings'), at = document.querySelector('.found'); r.push(d ? 'settings' : core.S.config ? 'config' : core.S.page, d ? 'found' : at ? 'found' : 'lost'); if (d) d.dispatchEvent(new Event('cancel')); await rest(100);
            }
            clearInterval(again); return out;""")
        need(got["bailout"][0] > 250, f"only {got['bailout'][0]} settings are known")
        first = {"bailout": "Escape distance", "resolution": "Resolution", "frames per second": "Frames per second"}
        need(all(got[k][2] == v for k, v in first.items()), str(got))
        where = {"bailout": "fractal", "resolution": "bake", "frames per second": "config", "lightning branches": "bake", "undo cache": "settings", "pack meshes": "config"}
        need(all(got[k][4:] == [v, "found"] for k, v in where.items()), str(got))
        need(got["qqqq"][1] == 0 and got["hdri"][1] and got["depth of field"][1], str(got))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
        return f"{got['bailout'][0]} settings and commands"
    finally:
        if page:
            page.close()
        s.close()


def check_settings_file():
    """Settings go into a .json file and come back, without anything of this computer or anything broken."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    d, s = folder("settings-file"), Server()
    page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
    try:
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page doesn't start")
        file, bad = os.path.join(d, "mine"), os.path.join(d, "bad.json")
        with open(bad, "w", encoding="utf8") as f:
            json.dump({"app": "QuasiVol Studio", "kind": "settings", "settings": {"scale": 9000, "threads": "4", "draft": 256, "nonsense": 1, "blender": "/x", "quiet": [1], "keys": {"app:nothing": ["Mod+K"]},
                       "start": {"render": {"samples": 77, "mode": 5, "x": 1}, "fractal": {"kernel": "/x.py", "power": "5"}, "lights": "no", "output": {"folder": "/x"}}}}, f)
        said = page.js(f"""const p = await import('/prefs.js'), f = await import('/settings_file.js'), core = await import('/core.js'), out = {{}};
          let path = {json.dumps(file)}; window.webkit = {{ messageHandlers: {{ quasivol: {{ postMessage: async m => ({{ path }}) }} }} }};
          p.setPref('turnSpeed', 140); p.setPref('blender', '/private/blender'); p.setPref('start', {{ render: {{ samples: 99 }}, fractal: {{ power: '6', mesh: '/private/x.obj' }} }});
          await f.exportSettings();
          p.setPref('turnSpeed', 60); p.setPref('start', {{}}); p.setPref('keySnap', false);
          const press = async (fn, name) => {{ const done = fn(); for (let i = 0; i < 100 && !document.querySelector('dialog'); i++) await rested(30); const b = [...document.querySelectorAll('dialog button')].find(b => b.textContent === name); b.click(); return done; }};
          path += '.json';
          out.no = await press(f.installSettings, 'Cancel'); out.kept = p.pref('turnSpeed');
          out.yes = await press(f.installSettings, 'Install'); out.now = [p.pref('turnSpeed'), p.pref('keySnap'), p.pref('start'), p.pref('blender'), p.unsaved().length];
          path = {json.dumps(bad)}; await press(f.installSettings, 'Install'); out.bad = structuredClone(core.S.settings);
          try {{ f.readSettings({{ app: 'x' }}); out.wrong = 'taken'; }} catch (e) {{ out.wrong = e.message; }}
          return out;""")
        with open(file + ".json", encoding="utf8") as f:
            text = f.read()
        need("/private" not in text and json.loads(text)["settings"] == {"turnSpeed": 140, "start": {"render": {"samples": 99}, "fractal": {"power": "6"}}}, f"wrong settings in the file: {text}")
        need(said["no"] is False and said["kept"] == 60 and said["yes"] is True, f"cancel or install went wrong: {said}")
        need(said["now"] == [140, True, {"render": {"samples": 99}, "fractal": {"power": "6"}}, "/private/blender", 0], f"wrong settings after installing: {said['now']}")
        need({k: said["bad"].get(k) for k in ("scale", "threads", "draft", "nonsense", "quiet", "keys", "start")} == {"scale": None, "threads": None, "draft": 256, "nonsense": None, "quiet": None, "keys": {}, "start": {"render": {"samples": 77}, "fractal": {"power": "5"}}}, f"broken settings were taken: {said['bad']}")
        need("settings file" in said["wrong"] and not page.errors, f"{said['wrong']} {page.errors}")
    finally:
        page.close()
        s.close()


def check_formula_files():
    """A file as the fractal's source: what it declares becomes settings, and it only runs again by itself if that is allowed."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    if subprocess.run([sys.executable, "-c", "import numpy"], capture_output=True).returncode != 0:
        raise Skip("needs NumPy")
    d = folder("formula files")
    mine = os.path.join(d, "mine.py")
    code = """# input: float size = 1 [0.5, 1.2] How large it is.
# input: int sides = 3 [1, 6]
# input: bool hollow = false
# input: angle tilt = 90
# input: vector move = 0, 0.1, 0 [-1, 1] Where it is.
# input: choice kind = ball [ball, cube]
from quasivol_kernel import np, from_distance, run
def iterate(p, x, y, z):
    assert abs(p.tilt - np.pi / 2) < 1e-9 and p.sides == round(p.sides) and p.move_y == 0.1
    d = np.sqrt(x * x + y * y + z * z) if p.kind == 0 else np.maximum(np.maximum(abs(x), abs(y)), abs(z))
    return from_distance(p, d - p.size, d)
run(iterate)
"""
    open(mine, "w", encoding="utf8").write(code)
    s, page = Server(), None
    try:
        voxels = [float(bake(os.path.join(d, f"v{i}_#.vdb"), "-r", "40", "-f", "1-2", "--engine=python", "--kernel=" + mine, *o)[1]["active_voxels"]) for i, o in enumerate(([], ["--in_size=0.6"], ["--in_kind=1"], ["--in_size=0.1", "--in_sides=2.4"]))]
        need(voxels[1] < voxels[0] and voxels[2] > voxels[0], f"the inputs change nothing: {voxels}")
        wrong = os.path.join(d, "wrong.py")
        for line, says in (("input: float a", "value to begin with"), ("input: int power = 3", "every formula has"), ("input: choice c = x [y, z]", "isn't one of its options"), ("input: float a = 5 [1, 2]", "outside its own range"), ("input: flaot a = 1", "not 'flaot'")):
            open(wrong, "w", encoding="utf8").write("# one\n# " + line + "\n")
            p = run(EXE, "bake", "--engine=python", "--kernel=" + wrong, "-r", "24", "-o", os.path.join(d, "w.vdb"), ok=False)
            need(p.returncode != 0 and says in p.stdout + p.stderr and "in line 2" in p.stdout + p.stderr, f"{line}: {(p.stdout + p.stderr)[-300:]}")
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        page.js("""const c = await import('/channels.js'), core = await import('/core.js'), f = await import('/formula.js'), rest = (t = 120) => rested(t);
            const until = async (t, what) => { const end = performance.now() + 90000; while (performance.now() < end) { if (t()) return; await rest(100); } throw new Error('waited for ' + what); };  // slow computers need 20 s for a first Python draft
            Object.assign(window, { c, core, f, rest, until, row: l => [...document.querySelectorAll('.row')].find(r => r.offsetParent && r.querySelector('label')?.textContent === l) });""")
        got = page.js(f"""const path = {json.dumps(mine)}, r = await core.api('kernel', {{ do: 'read', path }}); await core.api('kernel', {{ do: 'trust', path, text: r.text }});
            await until(() => row('Fractal from'), 'the page'); const out = {{ before: !!row('File') }}; const s = row('Fractal from').querySelector('select'); s.value = 'file'; s.dispatchEvent(new Event('change')); await rest(); out.source = [!!row('File'), f.fromFile()];
            f.chooseFile(path); await until(() => c.Inputs.list.length === 6, 'the inputs'); await until(() => core.S.draft.path && !core.S.draft.busy && !core.S.draft.wanted, 'a draft'); await rest();
            out.rows = ['Size', 'Sides', 'Hollow', 'Tilt', 'Move y', 'Kind'].map(l => !!row(l)); out.values = ['size', 'sides', 'tilt', 'move_y'].map(n => c.valueAt('in_' + n)); out.auto = [f.Watch.follows, row('Autoupdate').querySelector('input').checked];
            row('Size').querySelector('.dia').click(); await rest(); c.setFrame(60); c.setValue('in_size', 0.7); await rest(); out.loose = c.keyState('in_size'); row('Size').querySelector('.dia').click(); await rest(); out.keyed = [c.keyState('in_size'), c.C().in_size.keys.length];
            const k = row('Kind').querySelector('select'); k.value = '1'; k.dispatchEvent(new Event('change')); await rest(); out.kind = core.S.doc.fractal.settings.in_kind;
            await f.look(); return out;""")
        want = {"before": False, "source": [True, True], "rows": [True] * 6, "values": [1, 3, 90, 0.1], "auto": [False, False], "loose": "loose", "keyed": ["key", 2], "kind": "1"}
        need(got == want, f"{got} instead of {want}")
        time.sleep(0.05)
        open(mine, "w", encoding="utf8").write(code.replace("# input: int sides", "# input: float extra = 2\n# input: int sides"))
        page.js("await until(() => f.Watch.changed, 'the change to be noticed'); await rest();")
        need(page.js("return !c.CHANNELS.in_extra && [...document.querySelectorAll('.note.warn')].some(n => n.offsetParent && /has changed/.test(n.textContent))"), "the file ran again without Autoupdate")
        page.js("f.runAgain(); await until(() => c.CHANNELS.in_extra, 'the new input'); await until(() => document.querySelector('dialog[open]'), 'the question'); document.querySelector('dialog[open] .actions button:last-child').click(); await rest(300);")
        page.js("await f.follow(true); await rest();")
        open(mine, "w", encoding="utf8").write(code.replace("size = 1", "size = 0.8"))
        page.js("await until(() => !c.CHANNELS.in_extra, 'Autoupdate'); await rest(); if (document.querySelector('dialog[open]')) throw new Error('Autoupdate asks');")
        keeps = page.js(f"const path = {json.dumps(os.path.join(d, 'p.quasi'))}; await core.api('save', {{ path, doc: core.S.doc }}); const o = await core.api('open', {{ path }}); return [o.doc.fractal.settings.in_kind, o.doc.fractal.curves.in_size.keys.length]")
        need(keeps == ["1", 2], f"not saved: {keeps}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_spacebar_and_mouse():
    """Space plays wherever one clicked last; dragging marks no text; the browser's own menu stays away."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        page.js("""const c = await import('/channels.js'), core = await import('/core.js'), rest = () => rested(150);
            Object.assign(window, { core, rest, menus: [] }); c.startCurve('power', 8, 5); await rest(); addEventListener('contextmenu', e => menus.push(e.defaultPrevented));""")

        def mouse(kind, x, y, button="left"):
            page.call("Input.dispatchMouseEvent", type=kind, x=x, y=y, button=button, buttons=0 if kind == "mouseReleased" else 1 if button == "left" else 2, clickCount=1)

        def middle(what):
            return page.js(f"const e = document.querySelector({json.dumps(what)}); e.scrollIntoView({{ block: 'nearest' }}); const r = e.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]")

        def click(what, button="left"):
            x, y = middle(what)
            for kind in ("mouseMoved", "mousePressed", "mouseReleased"):
                mouse(kind, x, y, button)

        def space():
            page.call("Input.dispatchKeyEvent", type="keyDown", key=" ", code="Space", windowsVirtualKeyCode=32, text=" ")
            page.call("Input.dispatchKeyEvent", type="keyUp", key=" ", code="Space", windowsVirtualKeyCode=32)
            return page.js("await rest(); return document.querySelector('#t_play').dataset.on === 'true'")

        for what in ("#sketchbox", "#seg_preview button", "#panels summary", "#panels input[type=range]", "#panels .advtick input", "#panels select", "#t_frame"):
            if what == "#panels select":  # a click would open the system's list
                page.js("document.querySelector('#panels select').focus()")
            else:
                click(what)
            got = [space(), space()]
            need(got == [True, False], f"after {what}, Space plays and pauses: {got}")
        page.js("core.emit('page', 'scene'); await rest(); core.S.selection = 'fractal'; core.emit('select'); core.refresh(true); await rest();")
        click("#panels input[type=text]")
        need(not space() and " " in page.js("return document.activeElement.value"), "Space plays while writing a name")
        x, y = middle("#panels summary")
        mouse("mousePressed", x, y)
        mouse("mouseMoved", x + 20, y + 300)
        mouse("mouseReleased", x + 20, y + 300)
        need(not page.js("return String(getSelection())"), "dragging marks text")
        for what in ("#panels summary", "#tabs button", "#view"):
            click(what, "right")
        need(page.js("return menus.length >= 2 && menus.every(x => x)"), "the browser's menu opens")
        need(page.js("return getComputedStyle(document.querySelector('#panels input[type=text]')).userSelect") == "text", "text fields can't be marked")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_choices():
    """The page offers only choices that the engine knows."""
    # A name the engine doesn't know would silently leave the setting as it was.
    read = lambda *p: open(os.path.join(ROOT, *p), encoding="utf8").read()
    names = {m[1]: [n.split("|")[0] for n in re.findall(r'"([^"]+)"', m[2])] for m in re.finditer(r"^QV_NAMES\((\w+),(.*?)\)\n", read("engine", "studio", "scene.cpp"), re.S | re.M)}
    kinds = {}
    for m in re.finditer(r"\b(" + "|".join(names) + r") (\w+) = ", read("engine", "studio", "scene.h")):
        kinds.setdefault(m[2], []).append(names[m[1]])
    seen = 0
    for f in ("page_render.js", "page_scene.js", "page_config.js"):
        for m in re.finditer(r'"(\w+)", select, \{(?:(?!options:).){0,200}options: (\[\[.*?\]\])', read("ui", f), re.S):
            offered = set(re.findall(r'\["([^"]*)"', m[2]))
            need(m[1] in kinds, f"{f}: the engine has no list for {m[1]}")
            need(any(offered <= set(k) for k in kinds[m[1]]), f"{f}: {m[1]} offers {sorted(offered)}, the engine knows {kinds[m[1]]}")
            seen += 1
    need(seen > 10, "the page's lists weren't found")
    return f"{seen} lists"


def check_image_formats():
    """Each format of pictures is written and has the right kind of file."""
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
    """A render that is stopped and started again gives the same pictures."""
    d = folder("resume")
    p = project(os.path.join(d, "p.quasi"), volume("moving"), lambda s: (s["timeline"].update(start=1, end=3), s["render"].update(samples=600)), width=160, height=100, checkpointSeconds=1)
    whole, parts = folder("resume/whole"), folder("resume/parts")
    render(p, whole, "--device", "cpu")
    stops, pause = 0, 0.7
    q = subprocess.Popen([EXE, "render", p, "--output", parts, "--device", "cpu"], env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
    while True:
        try:
            q.communicate(timeout=pause)
            break
        except subprocess.TimeoutExpired:
            if stops < 3:
                stops += 1
                q.send_signal(signal.SIGTERM if os.name != "nt" else signal.CTRL_BREAK_EVENT)
                said = q.communicate(timeout=60)[0].decode()
                if q.returncode != 130 and not said.strip():
                    stops, pause = stops - 1, pause * 2  # stopped before the program was up, which can happen on a busy computer
                else:
                    need(q.returncode == 130 and "carry on" in said, f"stopping gave {q.returncode}: {said[-300:]}")
                left = os.path.join(parts, "QuasiVol session.json")
                q = subprocess.Popen([EXE, "render", left] if os.path.exists(left) else [EXE, "render", p, "--output", parts, "--device", "cpu"], env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0))
    files = sorted(f for f in os.listdir(parts) if f.endswith(".png"))
    need(files == ["frame_0001.png", "frame_0002.png", "frame_0003.png"], str(os.listdir(parts)))
    worst = max(difference(os.path.join(whole, f), os.path.join(parts, f)) for f in files)
    need(worst < 0.05, f"a stopped render differs by {worst}")
    if not stops:
        raise Skip("it was finished before it could be stopped")
    return f"stopped {stops} times, difference {worst:.4f}"


def check_projects():
    """Projects keep everything with each kind of compression, and can be unpacked."""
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
    # Only what was asked for goes inside.
    code = os.path.join(d, "mine.py")
    shutil.copy(os.path.join(ROOT, "kernels", "python", sorted(f for f in os.listdir(os.path.join(ROOT, "kernels", "python")) if f.endswith(".py"))[0]), code)
    mix = os.path.join(d, "mix.quasi")

    def two(s):
        s["volumes"].append(dict(copy.deepcopy(s["volumes"][0]), id="b", name="Still", path=volume()))

    project(mix, volume("moving"), two)
    with zipfile.ZipFile(mix) as z:
        doc = json.loads(z.read("project.json"))
    doc["fractal"] = {"settings": {"kernel": code}}
    with zipfile.ZipFile(mix, "w") as z:
        z.writestr("project.json", json.dumps(doc))
    for only, vdbs, text in (("volumes", 1, False), ("sequences,code", 6, True), ("code", 0, True), ("thumbnail", 0, False)):
        out = os.path.join(d, "only.quasi")
        run(EXE, "project", "pack", mix, out, "--only", only)
        with zipfile.ZipFile(out) as z:
            inside = [n for n in z.namelist() if n.endswith(".vdb")]
            doc = json.loads(z.read("project.json"))
        need(len(inside) == vdbs and ("kernelSource" in doc["fractal"]) == text, f"{only}: {inside}, {doc['fractal']}")
        again = json.loads(run(EXE, "project", "info", out).stdout)
        need(os.path.isfile(again["fractal"]["settings"]["kernel"]) and "wasn't found" not in run(EXE, "project", "info", out).stderr, f"{only}: a file got lost")
    # Next to its volumes, a project can move with them.
    a = folder("projects/together")
    shutil.copy(volume(), os.path.join(a, "bulb.vdb"))
    project(os.path.join(a, "t.quasi"), "bulb.vdb")
    b = os.path.join(d, "together 2")
    shutil.move(a, b)
    render(os.path.join(b, "t.quasi"), folder("projects/r-together"), "--device", "cpu")
    return ", ".join(f"{k} {v // 1000} KB" for k, v in sizes.items())


def check_saving_again():
    """Volumes that are packed already are copied by the next save, not packed again, unless their compression or precision changes."""
    d = folder("again")
    plain = project(os.path.join(d, "plain.quasi"), volume("moving"), lambda s: s["timeline"].update(start=1, end=6, current=4))

    def entries(p):
        with zipfile.ZipFile(p) as z:
            need(z.testzip() is None, os.path.basename(p) + " has a damaged entry")
            return {i.filename: (i.CRC, i.compress_size, i.file_size) for i in z.infolist() if i.filename.startswith("volumes/")}

    def pack(source, name, precision="exact", compression="balanced"):
        out = os.path.join(d, name + ".quasi")
        t = time.time()
        run(EXE, "project", "pack", source, out, "--compression", compression, "--precision", precision)
        return out, time.time() - t

    def rewrite(source, name, level, change=None):
        """The same project with its volumes compressed by another program, as no save of this app would."""
        out = os.path.join(d, name + ".quasi")
        with zipfile.ZipFile(source) as z, zipfile.ZipFile(out, "w") as o:
            for i in z.infolist():
                data = z.read(i.filename)
                if i.filename == "project.json" and change:
                    doc = json.loads(data)
                    change(doc)
                    data = json.dumps(doc).encode()
                if i.filename.startswith("volumes/") and (i.external_attr >> 16) & 0o170000 != 0o120000:  # links stay links
                    o.writestr(i.filename, data, zipfile.ZIP_DEFLATED, level)
                else:
                    o.writestr(i, data)
        return out

    first, packing = pack(plain, "first")
    with zipfile.ZipFile(first) as z:
        need(json.loads(z.read("project.json")).get("packedWith") == {"compression": "balanced", "precision": "exact"}, "packedWith is missing")
    a = entries(first)
    need(len(a) == 6, f"frames: {a}")
    # The copy keeps the bytes as they are: those of another program stay.
    other = rewrite(first, "other", 3)
    b = entries(other)
    need(b != a, "the test's own compression is the app's")
    second, copying = pack(other, "second")
    need(entries(second) == b, "the frames were packed again although nothing changed")
    shot = ("--frames", "4", "--device", "cpu")
    render(first, folder("again/r1"), *shot)
    render(second, folder("again/r2"), *shot)
    need(difference(os.path.join(d, "r1", "frame_0004.png"), os.path.join(d, "r2", "frame_0004.png")) == 0, "the copy looks different")
    # Another precision or compression packs them again.
    high, _ = pack(other, "high", "high")
    need(entries(high) not in (a, b), "the frames were copied although the precision changed")
    fast, _ = pack(other, "fast", "exact", "fast")
    need(entries(fast) not in (a, b), "the frames were copied although the compression changed")
    # A project of 0.1.42, which doesn't say how its volumes were packed, is packed again once.
    old = rewrite(first, "old", 3, lambda doc: doc.pop("packedWith"))
    renewed, _ = pack(old, "renewed")
    need(entries(renewed) == a, "a project of 0.1.42 wasn't packed again")
    with zipfile.ZipFile(renewed) as z:
        need("packedWith" in json.loads(z.read("project.json")), "the renewed project doesn't say how it was packed")
    return f"packing {packing:.2f} s, saving again {copying:.2f} s"


def check_bake_into_project():
    """Bakes frame by frame into the project file: nothing loose is left, a stop keeps what is done, and the old file stays until the end."""
    d = folder("into")
    shape = ("--resolution=64", "--frames=1-6", "--power=4+4*t", "--no-color")
    late = lambda s: s["timeline"].update(start=1, end=6)
    loose = project(os.path.join(d, "loose.quasi"), volume("moving"), late)
    with zipfile.ZipFile(loose) as z:
        doc = json.loads(z.read("project.json"))
    doc["scene"]["volumes"][0].update(id="fractal", path="baking:")
    doc["fractal"] = {"settings": {}, "baked": {"path": "", "key": "[]", "animated": True, "first": 1, "last": 6}}
    task = os.path.join(d, "task.json")

    def into(out, *options, pack={}, ok=True):
        with open(task, "w", encoding="utf8") as f:
            json.dump({"doc": doc, "pack": dict({"sequences": True, "compression": "balanced"}, **pack), "thumbnail": ""}, f)
        r = run(EXE, "project", "bake", task, out, "--events", *options, ok=ok)
        events = [json.loads(line[1:]) for line in r.stdout.splitlines() if line.startswith("@")]
        left = [f for f in os.listdir(d) if f.endswith((".frames", ".saving", ".packing"))]
        need(not left, f"left behind: {left}")
        return r.returncode, next((e for e in events if e["event"] == "packed"), None)

    render(loose, folder("into/a"), "--device", "cpu", "--frames", "1-6x5")
    for name, pack in (("balanced", {}), ("none", {"compression": "none"}), ("rounded", {"precision": "high"})):
        out = os.path.join(d, name + ".quasi")
        with open(out, "w") as f:
            f.write("the old project")
        code, said = into(out, *shape, pack=pack)
        need(code == 0 and said["complete"] and said["frames"] == 6 and said["path"] == out, str(said))
        with zipfile.ZipFile(out) as z:
            need(z.testzip() is None and sum(n.endswith(".vdb") for n in z.namelist()) == 6, str(z.namelist()))
            need(z.namelist()[0] == "mimetype" and WORK not in z.read("project.json").decode(), "the settings name folders of this computer")
        render(out, folder("into/" + name), "--device", "cpu", "--frames", "1-6x5")
        for n in ("frame_0001.png", "frame_0006.png"):
            x = difference(os.path.join(d, "a", n), os.path.join(d, name, n))
            need(x <= (0.6 if name == "rounded" else 0), f"{name}: {n} differs by {x}")
    # Frames that look the same are calculated and stored once.
    same = os.path.join(d, "same.quasi")
    code, said = into(same, "--resolution=64", "--frames=1-6", "--power=6+2*floor(frame/4)", "--no-color")
    with zipfile.ZipFile(same) as z:
        links = [i for i in z.infolist() if i.external_attr >> 16 == 0o120777]
    need(code == 0 and said["frames"] == 6 and len(links) == 4, f"{len(links)} links")
    render(same, folder("into/same"), "--device", "cpu", "--frames", "1-6")
    pictures = [os.path.join(d, "same", f"frame_{i:04d}.png") for i in (1, 3, 4, 6)]
    need(difference(pictures[0], pictures[1]) == 0 and difference(pictures[2], pictures[3]) == 0 and difference(pictures[1], pictures[2]) > 0.3, "the repeated frames are wrong")


def check_bake_into_project_from_the_page():
    """The Bake button with "Pack each frame, then delete it": saves, stops, bakes again, and guards the file meanwhile."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    d = folder("into page")
    path = os.path.join(d, "mine.quasi").replace("\\", "/")
    s, page = Server(), None
    state = "const core = await import('/core.js'), v = await import('/viewport.js'); return {path: core.S.path, dirty: core.S.dirty, baked: v.isBaked(), at: core.S.doc.fractal.baked?.path || '', jobs: Object.values(core.S.jobs).filter(j => j.kind === 'bake').map(j => [j.state, j.result.frames || 0, j.result.packed?.path || '', j.result.error || ''])};"

    def bake_and(until, resolution, message, seconds=120):
        page.js(f"""const core = await import('/core.js'), ch = await import('/channels.js'), b = await import('/page_bake.js'); core.S.settings.quiet = ['repeat', 'replace', 'large', 'time', 'memory', 'open', 'shape'];
            core.edit(null, () => {{ ch.setAnimated(true); ch.put('power', '4+4*t'); ch.put('resolution', '{resolution}'); ch.put('preflight', false); ch.T().start = 1; ch.T().end = 12; core.S.doc.fractal.packFrames = true; }}, true);
            window.job = await b.bake(); return window.job;""")
        page.wait(lambda: until(page.js(state)), seconds, message + ": " + str(page.js(state)))
        return page.js(state)
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        page.js(f"const core = await import('/core.js'); core.S.path = {json.dumps(path)}; core.S.settings.quiet = ['large']; return 1")
        got = bake_and(lambda g: g["baked"] and not g["dirty"] and g["jobs"] and g["jobs"][-1][0] == "done", 48, "the bake wasn't saved")
        need(got["at"] == path + "::volumes/1/", str(got))
        need(os.listdir(d) == ["mine.quasi"], f"loose files are left: {os.listdir(d)}")
        with zipfile.ZipFile(path) as z:
            need(sum(n.endswith(".vdb") for n in z.namelist()) == 12, str(z.namelist()))
        # Opened again it is still the baked one.
        got = page.js(f"const f = await import('/files.js'); await f.open({json.dumps(path)}, true); " + state)
        need(got["baked"] and not got["dirty"], "after opening it again: " + str(got))
        before = open(path, "rb").read()
        # Stopped in the middle: the project is untouched, and what was done is beside it.
        page.js("const core = await import('/core.js'); for (const j of Object.values(core.S.jobs)) if (j.state !== 'running') await core.api('forget', {id: j.id}); return 1")
        bake_and(lambda g: any(j[0] == "running" and j[1] >= 2 for j in g["jobs"]), 448, "it didn't get to the second frame")
        said = s.ask("/api/save", {"path": path, "doc": {}, "pack": {}})[1]
        need(b"bake is going into this file" in said, "a save in between wasn't refused: " + str(said))
        page.js("const core = await import('/core.js'); await core.api('stop', {id: window.job}); return 1")
        page.wait(lambda: all(j[0] != "running" for j in page.js(state)["jobs"]), 60, "it didn't stop")
        got = page.js(state)
        need(open(path, "rb").read() == before, "the project changed although the bake was stopped")
        beside = sorted(f for f in os.listdir(d) if f != "mine.quasi")
        need(got["dirty"], "changes right after opening count as saved")
        need(len(beside) == 1 and beside[0].startswith("mine frame") and got["jobs"][-1][0] == "stopped", f"{beside} {got}")
        with zipfile.ZipFile(os.path.join(d, beside[0])) as z:
            last = json.loads(z.read("project.json"))["fractal"]["baked"]["last"]
            need(z.testzip() is None and sum(n.endswith(".vdb") for n in z.namelist()) == last, f"{last} frames: {z.namelist()}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_headless():
    """Bake and render headlessly: saves, closes the app, works, and shows the result in the app that opens next."""
    d = folder("headless")
    path, data, pictures = os.path.join(d, "mine.quasi").replace("\\", "/"), folder("headless/data"), os.path.join(d, "pictures").replace("\\", "/")
    status = os.path.join(data, "work", "headless.json")

    def state():
        try:
            with open(status, encoding="utf8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return {}

    def wait(test, seconds, message):
        end = time.time() + seconds
        while not test():
            need(time.time() < end, message + ": " + str(state())[:600])
            time.sleep(0.1)

    # The runner by itself: it waits for a program to end, works, and starts the one that shows the result.
    first = folder("headless/first")
    waits, mark = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(3)"]), os.path.join(first, "opened")
    os.makedirs(os.path.join(first, "work", "drafts-1"))
    task = {"kind": "bake", "title": "One", "argv": ["quasivol", "bake", "--events", "-r", "32", "--output=" + os.path.join(first, "a.vdb")], "info": {}, "project": "", "after": waits.pid, "resources": "", "remove": os.path.join(first, "work", "drafts-1"),
            "reopen": [sys.executable, "-c", f"open({mark!r}, 'w').write('x')"]}
    with open(os.path.join(first, "task.json"), "w", encoding="utf8") as f:
        json.dump(task, f)
    runner, began = subprocess.Popen([EXE, "headless", os.path.join(first, "task.json")], env=dict(ENV, QUASIVOL_DATA=first)), time.time()
    # What a terminal shows meanwhile.
    shows = subprocess.Popen([EXE, "headless", "--watch", os.path.join(first, "work", "headless")], env=dict(ENV, QUASIVOL_DATA=first), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, encoding="utf8")
    waits.wait()
    need(not os.path.exists(os.path.join(first, "a.vdb")), "it didn't wait for the app to close")
    need(runner.wait(60) == 0 and time.time() - began > 1, "the runner failed")
    said = shows.communicate(timeout=20)[0]
    need(shows.returncode == 0 and "One" in said and "100%" in said and "Done in" in said, "the progress in the terminal: " + said[-600:])
    wait(lambda: os.path.exists(mark), 10, "the app wasn't opened again")
    need(os.path.exists(os.path.join(first, "a.vdb")) and not os.path.exists(task["remove"]), str(os.listdir(first)))
    if not browser.find():
        return "the page wasn't tried: no browser here"

    def session(work):
        s, page = Server(data=data), None
        try:
            page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
            page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
            page.js("Object.assign(window, { core: await import('/core.js'), ch: await import('/channels.js'), b: await import('/page_bake.js'), r: await import('/page_render.js'), v: await import('/viewport.js'), f: await import('/files.js') }); core.S.settings.quiet = ['repeat', 'replace', 'large', 'time', 'memory', 'open', 'shape', 'frame', 'dark', 'outside', 'still']; return 1")
            return work(s, page)
        finally:
            if page:
                page.close()
            s.close()

    now = "return { path: core.S.path, dirty: core.S.dirty, baked: v.isBaked(), jobs: Object.values(core.S.jobs).map(j => [j.kind, j.state, j.result.frames || 0]) };"

    def bake_it(s, page):
        page.js(f"""core.S.path = {json.dumps(path)}; core.edit(null, () => {{ ch.setAnimated(true); ch.put('power', '4+4*t'); ch.put('resolution', '64'); ch.T().start = 1; ch.T().end = 4; core.S.doc.fractal.output = {json.dumps(d + "/volume.vdb")};
            Object.assign(core.S.doc.scene.output, {{ width: 160, height: 90, folder: {json.dumps(pictures)} }}); Object.assign(core.S.doc.scene.render, {{ samples: 8 }}); }}, true); b.bake({{ headless: true }}); return 1;""")
        page.wait(lambda: page.js("return !!document.querySelector('.away')") or s.p.poll() is not None, 15, "it doesn't begin")
        need(s.p.wait(20) == 0, "the app didn't close")

    session(bake_it)
    wait(lambda: state().get("state") == "done", 60, "the bake didn't finish")

    def look(s, page):
        page.wait(lambda: page.js(now)["baked"] and not page.js(now)["dirty"], 30, "the bake isn't in the project: " + str(page.js(now)))
        got = page.js(now)
        need(got["path"] == path and ["bake", "done", 4] in got["jobs"] and not os.path.exists(status), str(got))
        # More frames: they are baked first, then rendered. The render takes its time, so there is something to look at.
        samples = 3000 if sys.platform == "darwin" else 500  # elsewhere only the processor renders
        page.js(f"const samples = {samples}; " + "core.edit(null, () => { ch.T().end = 40; core.S.doc.scene.render.samples = samples; core.S.doc.scene.render.noise = 0; }, true); r.render({ headless: true }); return 1")
        page.wait(lambda: page.js("const x = document.querySelector('dialog[open] .actions .primary'); if (x) x.click(); return !!document.querySelector('.away')") or s.p.poll() is not None, 30, "the render didn't begin")
        need(s.p.wait(20) == 0, "the app didn't close for the render")

    session(look)
    wait(lambda: state().get("state") == "done", 60, "the second bake didn't finish")
    session(lambda s, page: need(s.p.wait(30) == 0, "the render doesn't follow the bake"))
    wait(lambda: len(state().get("pictures", {})) >= 1, 120, "no picture was rendered")
    pid = state()["pid"]

    def stop(s, page):
        got = page.wait(lambda: any(j[0] == "render" and j[1] == "running" for j in page.js(now)["jobs"]), 20, "the running render isn't shown: " + str(page.js(now)))
        need(page.js(now)["path"] == path, "the project wasn't opened")
        page.js("const j = Object.values(core.S.jobs).find(j => j.kind === 'render'); await core.api('stop', { id: j.id }); return 1")
        page.wait(lambda: any(j[:2] == ["render", "stopped"] and j[2] >= 1 for j in page.js(now)["jobs"]), 40, "it didn't stop: " + str(page.js(now)))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])

    session(stop)
    need(not os.path.exists(status) and 1 <= len(os.listdir(pictures)) < 40, str(os.listdir(pictures)))

    # One that was ended from outside is told as such.
    with open(status, "w", encoding="utf8") as f:
        json.dump({"pid": waits.pid, "state": "running", "project": path, "job": {"kind": "bake", "title": "Baking", "info": {}}}, f)
    session(lambda s, page: page.wait(lambda: any(j[:2] == ["bake", "failed"] for j in page.js(now)["jobs"]), 20, "the interrupted bake isn't told: " + str(page.js(now))))


def check_live_render_view():
    """Live Render View: plays the finished frames while the render runs, one after the other, and takes in new ones."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    d = folder("live view")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        with open(os.path.join(ROOT, "tests", "scene.json"), encoding="utf8") as f:
            scene = json.load(f)
        scene["volumes"][0]["path"] = volume()
        scene["volumes"][0]["keys"] = [{"frame": 1, "transform": {"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]}}, {"frame": 200, "transform": {"position": [0, 0, 0], "rotation": [0, 0, 300], "scale": [1, 1, 1]}}]
        scene["timeline"].update(start=1, end=30, step=1, fps=24)
        scene["output"].update(width=640, height=360, folder=os.path.join(d, "out"), format="exr16")
        scene["render"].update(samples=30 if sys.platform == "darwin" else 6, adaptive=False)  # elsewhere only the processor renders
        job = page.js(f"""window.core = await import('/core.js'); window.w = await import('/viewer.js'); core.S.doc.scene.timeline.fps = 24;
            const r = await core.api('render', {{ scene: {json.dumps(scene)}, title: 'Rendering', info: {{ folder: {json.dumps(d)} }} }}); return r.job;""")
        page.wait(lambda: page.js(f"return !!core.S.jobs[{job}]"), 20, "the render isn't shown")
        page.wait(lambda: page.js("(await import('/jobs.js')).drawJobs(); return [...(await import('/jobs.js')).jobBoxes.render.querySelectorAll('button')].some(b => b.textContent === 'Live Render View')"), 10, "there is no button for the live view: " + str(page.js(f"return core.S.jobs[{job}]")))
        page.js(f"""await w.showPictures({job}); const n = document.querySelector('.viewer output'); window.seen = [];
            new MutationObserver(() => {{ const f = +n.textContent.replace(/\\D/g, ''); if (f && seen.at(-1)?.[0] !== f) seen.push([f, core.S.jobs[{job}].state]); }}).observe(n, {{ childList: true, characterData: true, subtree: true }}); return 1;""")
        try:
            page.wait(lambda: page.js(f"return core.S.jobs[{job}].state !== 'running' && seen.some(x => x[0] === 30)"), 300, "the last frame never comes")
        except AssertionError as e:
            state = page.js(f"const j = core.S.jobs[{job}]; return JSON.stringify([j.state, j.error, Object.keys(j.pictures || {{}}).length, seen.length, seen.slice(-5)])")
            raise AssertionError(f"{e}: {state}")
        seen = page.js("return seen")
        jumps = [(a[0], b[0]) for a, b in zip(seen, seen[1:]) if b[0] > a[0] + 3 or 3 < b[0] <= a[0]]
        during = {f for f, state in seen if state == "running"}
        need(not jumps and len(during) > 5, f"jumps {jumps}, {len(during)} frames were shown while it ran")
        lit = page.js("const c = document.querySelector('.viewer canvas'), p = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; let n = 0; for (let i = 0; i < p.length; i += 4) n += p[i] > 30; return [c.width, n, document.querySelector('.viewer .note').textContent, document.querySelector('.viewer [role=status]').textContent]")
        need(lit[0] == 640 and lit[1] > 1000 and lit[3] == "30 frames", f"the picture is empty: {lit}")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
        return f"{len(during)} frames while it ran"
    finally:
        if page:
            page.close()
        s.close()


def check_sequences_and_zips():
    """Numbered files and those inside a ZIP show the same."""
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
    """Pictures of another render aren't overwritten, and a video is made."""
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
    """A picture around the scene lights it from the right side."""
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
    """The app without a window, to ask it things as the page does."""
    def __init__(self, *before, env=ENV, data=None):
        self.data = data or tempfile.mkdtemp(dir=WORK)
        self.p = subprocess.Popen([*before, EXE, "serve", "--no-open", "--stay"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf8", errors="replace", env=dict(env, QUASIVOL_DATA=self.data))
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
        self.p.wait(60)


def check_only_this_computer_and_this_page():
    """Other pages and other computers get nothing."""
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


def check_older_copy_on_linux():
    """The installed package notices a copy from install.sh, and removes it when asked, but nothing else."""
    if platform.system() != "Linux" or not os.path.realpath(EXE).startswith("/usr/"):
        raise Skip("only for the installed Linux package")
    home = folder("home")
    source, share = os.path.join(home, "download"), os.path.join(home, ".local", "share")
    env = dict(ENV, HOME=home, XDG_DATA_HOME=share)
    os.makedirs(source)
    for f in ("install.sh", "quasivol-studio.desktop", "quasivol-studio.xml", "quasivol-studio.png"):
        shutil.copy(os.path.join(ROOT, "app", "linux", f), source)
    with open(os.path.join(source, "quasivol"), "w") as f:
        f.write("#!/bin/sh\necho 0.1.2\n")
    os.chmod(os.path.join(source, "quasivol"), 0o755)
    mine = os.path.join(share, "quasivol-studio", "settings.json")
    os.makedirs(os.path.dirname(mine))
    with open(mine, "w") as f:
        f.write("{}")
    entry, copy_, command = (os.path.join(home, ".local", *p) for p in (("share", "applications", "quasivol-studio.desktop"), ("lib", "quasivol-studio"), ("bin", "quasivol")))
    s = Server(env=env)
    page = None
    try:
        need(json.loads(s.ask("/api/old-copy", {})[1]) == {}, "found a copy where there is none")
        need(b"gone already" in s.ask("/api/old-copy", {"remove": True})[1], "removed a copy that isn't there")
        run("bash", os.path.join(source, "install.sh"), env=env)
        need(os.path.exists(entry) and os.path.exists(copy_) and os.path.lexists(command), "the old copy wasn't installed")
        need(not os.path.exists("/usr/share/applications/" + os.path.basename(entry)), "the old entry hides the package's one")
        need(json.loads(s.ask("/api/old-copy", {})[1]) == {"path": copy_, "version": "0.1.2"}, "the old copy wasn't noticed")
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.querySelector('dialog[open] #never')"), 60, "nothing was asked")
        need("0.1.2" in page.js("return document.querySelector('dialog[open]').textContent"), "the version isn't named")
        page.js("document.querySelector('dialog[open] .actions .primary').click(); return 1")
        page.wait(lambda: not os.path.exists(copy_), 30, "the old copy is still there")
        page.wait(lambda: page.js("return document.body.textContent.includes('The other copy was removed')"), 30, "the page doesn't say so")
        need(not os.path.exists(entry) and not os.path.lexists(command), "parts of the old copy are left")
        need(os.path.exists(mine) and os.path.exists(source), "something else was removed")
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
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


def damaged(r, data, zones=()):
    """The same bytes with a few random mistakes."""
    b = bytearray(data)
    for _ in range(r.choice((1, 2, 5, 20))):
        lo, hi = r.choice(zones) if zones and r.random() < 0.7 else (0, len(b))
        i = min(len(b) - 1, r.randrange(lo, max(lo + 1, min(hi, len(b)))))
        how = r.random()
        if how < 0.5:
            b[i] = r.choice((0, 1, 127, 128, 255))
        elif how < 0.85:
            b[i:i + 4] = struct.pack("<I", r.choice((0, 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF)))
        elif len(b) > 100:
            del b[i:i + r.randrange(1, 64)]
    return bytes(b[:r.randrange(len(b))] if r.random() < 0.1 else b)


def check_hostile_files():
    """Files from strangers may be refused, but must not crash the program or write where they like."""
    d, r = folder("hostile"), random.Random(1)
    jobs = []

    def put(name, content):
        p = os.path.join(d, name)
        with open(p, "wb") as f:
            f.write(content if isinstance(content, bytes) else content.encode())
        return p

    def asked(name, *command, says=""):
        jobs.append((name, command, says))

    def shot(path, change=None):
        def tiny(s):
            s["render"].update(samples=1, denoise="off")
            if change:
                change(s)
        return project(os.path.join(d, f"shot{len(jobs)}.quasi"), path, tiny, width=24, height=16)

    good = open(volume(), "rb").read()
    for i in range(30):
        asked("volume", "render", shot(put(f"v{i}.vdb", damaged(r, good, ((0, 1500),)))), "--output", os.path.join(d, f"v{i}"), "--device", "cpu")
    picture = b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 8 +X 16\n" + b"".join(b"\2\2\0\x10" + b"".join(bytes([144, 9 * y + c]) for c in range(4)) for y in range(8))
    for i in range(15):
        p = put(f"h{i}.hdr", damaged(r, picture))
        asked("sky picture", "render", shot(volume(), lambda s: s["environment"].update(mode="hdri", hdriPath=p)), "--output", os.path.join(d, f"h{i}"), "--device", "cpu")
    plain = open(project(os.path.join(d, "good.quasi"), "packed:volumes/a.vdb"), "rb").read()
    for i in range(30):
        asked("project", "project", "info", put(f"p{i}.quasi", damaged(r, plain, ((0, 100), (len(plain) - 250, len(plain))))))
    # Numbers no one would choose.
    for i, n in enumerate((1e308, -1e308, 2**31 - 1, -2**31, 0, 1e-300)):
        def absurd(s):
            s["output"].update(percent=n, checkpointSeconds=n, exposure=n, gamma=n)
            s["camera"].update(focalLength=n, focusDistance=n, fStop=n)
            s["volumes"][0]["transform"].update(position=[n, 0, 0])
            s["timeline"].update(step=n, fps=n)
            s["output"].update(width=16, height=16, percent=1 if n > 1 else n)
        asked("numbers", "render", shot(volume(), absurd), "--output", os.path.join(d, f"n{i}"), "--device", "cpu", "--frames", "1")
    asked("a deep project", "project", "info", put("deep.quasi", '{"app":' * 100000), says="deep")
    # Windows allows 32,767 letters in a command.
    for i, f in enumerate(("(" * 5000, "-" * 20000 + "1", "2^" * 9000 + "2", "1" + "+1" * 10000, "sin(" * 4000, "keys(1 1" + ", 1 1" * 3000)):
        asked("formula", "bake", "-q", "-r", "16", "--power=" + f, "-o", os.path.join(d, "f.vdb"), says="error")
    # An entry that claims to be a thousand times larger than it can be.
    f = io.BytesIO()
    with zipfile.ZipFile(f, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("project.json", b"{}" + b" " * 5000)
    lie = f.getvalue().replace(struct.pack("<I", 5002), struct.pack("<I", 0xFFFFFFF0))
    asked("a lie about the size", "project", "info", put("lie.quasi", lie), says="error")

    def one(job):
        name, command, says = job
        p = run(EXE, *command, ok=False, timeout=60)
        return name, p.returncode, p.stdout + p.stderr, says

    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        for name, code, text, says in pool.map(one, jobs):
            need(code in (0, 1, 2), f"{name}: exit {code} {text[-300:]}")
            need(says in text.lower(), f"{name}: says {text[-200:]}")
    # Entries whose names lead out of the folder.
    s = json.loads(zipfile.ZipFile(os.path.join(d, "good.quasi")).read("project.json"))
    for i, name in enumerate(("../../out.vdb", "volumes/../../../out.vdb", "/" + d.replace("\\", "/").lstrip("/") + "/out.vdb", "..\\..\\out.vdb", "volumes/..\\..\\..\\out.vdb")):
        p = os.path.join(d, f"names{i}.quasi")
        s["scene"]["volumes"][0]["path"] = "packed:" + name
        with zipfile.ZipFile(p, "w") as z:
            z.writestr("project.json", json.dumps(s))
            z.writestr(name, good)
        to = folder(f"hostile/names{i}/in/side")
        run(EXE, "project", "unpack", p, to, ok=False)
        strays = [os.path.join(a, f) for a, _, fs in os.walk(WORK) for f in fs if "out.vdb" in f and "side" not in a]
        need(not strays, f"{name} was written to {strays}")
    return f"{len(jobs)} files"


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


def write_obj(path, points, faces):
    with open(path, "w") as f:
        f.writelines(f"v {x:.7f} {y:.7f} {z:.7f}\n" for x, y, z in points)
        f.writelines("f " + " ".join(str(i + 1) for i in p) + "\n" for p in faces)


BOX = [(x, y, z) for x in (-0.5, 0.5) for y in (-0.7, 0.7) for z in (-0.4, 0.4)]
BOX_FACES = [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)]


def ring_mesh(outer=0.8, inner=0.4, half=0.2, sides=24):
    """A flat ring with a round hole, like the letter O: a cross-section swept around, faces looking outwards."""
    import math
    section = [(outer, -half), (outer, half), (inner, half), (inner, -half)]
    points = [(r * math.cos(2 * math.pi * k / sides), r * math.sin(2 * math.pi * k / sides), z) for k in range(sides) for r, z in section]
    faces = [(k * 4 + j, ((k + 1) % sides) * 4 + j, ((k + 1) % sides) * 4 + (j + 1) % 4, k * 4 + (j + 1) % 4) for k in range(sides) for j in range(4)]
    return points, faces


RING = ring_mesh()


def dump(name, *options):
    """Bakes, and returns the density as rows along X, with their number and length."""
    # In a folder of its own: several tests do this at the same time, with the same names.
    raw = os.path.join(tempfile.mkdtemp(dir=folder("dumps")), name + ".f32")
    run(EXE, "bake", "-q", "--preflight=off", "--report=off", "-o", raw[:-4] + ".vdb", "--reference-dump", raw, *options)
    d = array.array("f")
    with open(raw, "rb") as f:
        d.frombytes(f.read())
    about = json.load(open(raw + ".json"))
    return d, about["dims"], about["imin"]


def solid_box(d, dims):
    """Lowest and highest solid voxel on each axis."""
    nx, ny, nz = dims
    lo, hi, n = [10**9] * 3, [-1] * 3, 0
    for i, v in enumerate(d):
        if v > 0.5:
            n += 1
            for a, k in enumerate((i // (ny * nz), i // nz % ny, i % nz)):
                lo[a], hi[a] = min(lo[a], k), max(hi[a], k)
    return lo, hi, n


def check_fractalize():
    """A mesh as the shape: it keeps its form, and the pattern moves with it."""
    d = folder("mesh")
    box = os.path.join(d, "box.obj")
    write_obj(box, BOX, BOX_FACES)
    fixed = ["--mesh_fit=off", "--mesh_up=z", "--voxel_size=0.04", "--bounds=-1.2,-1.2,-1.2,1.2,1.2,1.2", "--edge=0"]
    plain, dims, _ = dump("plain", "--mesh=" + box, "--freedom=0", *fixed)
    lo, hi, full = solid_box(plain, dims)
    size = [(hi[a] - lo[a] + 1) * 0.04 for a in range(3)]
    need(all(abs(s - w) < 0.09 for s, w in zip(size, (1.0, 1.4, 0.8))), f"without freedom the box is {size}")
    # However large the freedom, the surface stays within the promised distance.
    kinds = [(k, l) for k in ("newton", "rings", "julia", "mandelbrot", "burning_ship", "tricorn", "formula") for l in ("around", "whole", "separate")]
    for style, layout in kinds:
        shape, _, _ = dump(style, "--mesh=" + box, "--relief=" + style, "--relief_layout=" + layout, "--mesh_limit=5", *fixed)
        style += " " + layout
        a, b, n = solid_box(shape, dims)
        need(sum(x != y for x, y in zip(shape, plain)) > full * 0.002, style + " changes nothing")
        need(all(a[k] >= lo[k] - 3 and b[k] <= hi[k] + 3 for k in range(3)), f"{style} leaves its limits")
        need(n > full * 0.6, f"{style} leaves only {n} of {full} voxels")
    # A ring like the letter O keeps its hole. It can't be wrapped like a ball, so it gets the fractal all around.
    ring = os.path.join(d, "ring.obj")
    write_obj(ring, *RING)
    empty, rdims, rlo = dump("ring plain", "--mesh=" + ring, "--freedom=0", *fixed)
    inside = lambda q, dims, lo: q[(-lo[0] * dims[1] - lo[1]) * dims[2] - lo[2]]  # the voxel at 0, 0, 0
    need(inside(empty, rdims, rlo) < 0.5 and solid_box(empty, rdims)[2] > 1000, "the plain ring is filled in its middle")
    around, _, _ = dump("ring around", "--mesh=" + ring, "--relief=rings", "--relief_layout=around", "--mesh_limit=5", *fixed)
    wrapped, _, _ = dump("ring whole", "--mesh=" + ring, "--relief=rings", "--relief_layout=whole", "--mesh_limit=5", *fixed)
    need(sum(x != y for x, y in zip(around, empty)) > 200, "the relief does nothing to the ring")
    need(inside(around, rdims, rlo) < 0.5, "the relief fills the hole of the ring")
    need(around == wrapped, "a ring is wrapped like a ball")
    # Painted weights: the relief and the holes go only where the mesh is painted. Compared with nothing painted, the
    # same calculation in every other way.
    painted = os.path.join(d, "painted.config")  # too long for a command line on Windows
    with open(painted, "w") as f:
        f.write("weights = right=" + weights(lambda x, y, z: x > 0.1) + " none=" + weights(lambda x, y, z: 0) + "\n")
    painted = ["--config", painted]
    for what, options in {"relief": ["--relief=rings", "--mesh_limit=5"], "holes": ["--relief=none", "--holes=even", "--hole_number=12", "--hole_hollow=off"]}.items():
        bare, _, _ = dump("bare " + what, "--mesh=" + box, *options, *painted, "--relief_weights=none", *fixed)
        for invert in (False, True):
            shape, sdims, slo = dump("painted " + what, "--mesh=" + box, *options, *painted, "--relief_weights=right", "--relief_weights_invert=" + ("on" if invert else "off"), *fixed)
            moved = [(slo[0] + i // (sdims[1] * sdims[2])) * 0.04 for i, (x, y) in enumerate(zip(shape, bare)) if x != y]
            need(len(moved) > 100, f"painted {what} change nothing")
            need(all(x < 0.3 for x in moved) if invert else all(x > -0.1 for x in moved), f"painted {what} (inverted: {invert}) go from x = {min(moved):.2f} to {max(moved):.2f}")
    r = run(EXE, "bake", "-q", "-r", "24", "--mesh", box, "--relief_weights=other", "-o", os.path.join(d, "no.vdb"), ok=False)
    need(r.returncode and "relief_weights" in r.stdout + r.stderr, f"missing weights for the relief: exit {r.returncode} {(r.stdout + r.stderr)[-200:]}")
    # Holes only take away, and more levels take away more.
    apart = [*fixed[:2], "--voxel_size=0.0437", "--bounds=-1.2,-1.2,-1.2,1.2,1.2,1.2", "--edge=0"]  # no voxel lies exactly on a face
    plain2, dims2, _ = dump("plain2", "--mesh=" + box, "--freedom=0", *apart)
    left = [solid_box(plain2, dims2)[2]]
    for levels in ("1", "2", "3"):
        shape, _, _ = dump("holes", "--mesh=" + box, "--relief=none", "--holes=even", "--hole_number=12", "--hole_levels=" + levels, *apart)
        need(all(x <= y + 1e-6 for x, y in zip(shape, plain2)), "the holes add something")
        left.append(solid_box(shape, dims2)[2])
    need(left == sorted(left, reverse=True) and left[3] < left[0] * 0.95, f"voxels left by the holes: {left}")
    # A UV map is read from every format that has one; without one the app says so.
    flat = os.path.join(d, "flat.obj")
    write_obj(flat, BOX, BOX_FACES)
    with open(flat) as f:
        lines = f.read().split("\n")
    with open(flat, "w") as f:
        f.write("\n".join(["vt 0 0", "vt 1 0", "vt 0 1"] + [" ".join(["f"] + [f"{v}/{i + 1}" for i, v in enumerate(l.split()[1:4])]) if l.startswith("f ") else l for l in lines]))
    shape, _, _ = dump("uv", "--mesh=" + flat, "--relief=julia", "--relief_layout=uv", "--relief_seam=0.5", *fixed)
    need(sum(x != y for x, y in zip(shape, plain)) > full * 0.002, "the UV map does nothing")
    r = run(EXE, "bake", "-q", "-r", "24", "--mesh", box, "--relief_layout=uv", "-o", os.path.join(d, "no.vdb"), ok=False)
    need(r.returncode and "UV" in r.stdout + r.stderr, f"a mesh without UVs: exit {r.returncode} {(r.stdout + r.stderr)[-200:]}")
    # Settings of the older Fractalize are left out with a note.
    with open(os.path.join(d, "older.config"), "w") as f:
        f.write(f"mesh = {box}\nmesh_style = sponge\ndetail_size = 0.3\nresolution = 24\n")
    r = run(EXE, "bake", "-q", "--config", os.path.join(d, "older.config"), "-o", os.path.join(d, "older.vdb"))
    need("older version" in r.stdout + r.stderr, "nothing is said about old settings")
    # Numbered files are an animation. Five voxels to the side: the same fractal, five voxels to the side.
    for i in range(3):
        write_obj(os.path.join(folder("mesh/seq"), f"box_{i + 1:03d}.obj"), [(x, y, z + 0.2 * i) for x, y, z in BOX], BOX_FACES)
    seq = ["--mesh=" + os.path.join(d, "seq", "box_001.obj"), "--freedom=0.6", "--frames=1-3", *fixed]
    first, dims, _ = dump("f1", *seq, "--frame", "1")
    third, _, _ = dump("f3", *seq, "--frame", "3")
    nz, off, total = dims[2], 0, 0
    for i in range(0, len(first), nz):
        p, q = first[i:i + nz - 10], third[i + 10:i + nz]
        off += sum((x > 0.5) != (y > 0.5) for x, y in zip(p, q))
        total += sum(x > 0.5 for x in p)
    need(total > 1000 and off < total * 0.02, f"the pattern doesn't move with the mesh: {off} of {total} voxels differ")
    # The example's glTF, with shape keys.
    star = os.path.join(ROOT, "examples", "starfish.glb")
    a, dims, _ = dump("s1", "--mesh=" + star, "-r", "40", "--frames=1-49", "--frame", "1")
    b, _, _ = dump("s20", "--mesh=" + star, "-r", "40", "--frames=1-49", "--frame", "20")
    need(a != b and max(a) > 0.99, "the starfish doesn't move")
    # Damaged and foreign files end in a sentence, not in a crash.
    data = open(star, "rb").read()
    bad = {"cut.glb": data[:len(data) // 2], "holes.glb": data[:3000] + bytes(4000) + data[7000:], "noise.glb": b"glTF" + os.urandom(3000), "empty.obj": b"", "uv.obj": b"vt nan 0\nvt 1\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1/-9 2/99999999 3/x 9/1\n", "text.stl": b"hello", "wrong.obj": b"v 0 0 0\nf 1 2 9999999\n",
           "nan.obj": b"v nan 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "short.qvmesh": b"QVMESH1\n" + bytes(16), "huge.qvmesh": b"QVMESH1\n" + struct.pack("<dIIII", 24.0, 1, 1, 0xFFFFFFFF, 0xFFFFFFFF), "x.ply": b"ply\nformat binary_little_endian 1.0\nelement vertex 4000000000\nproperty float x\nend_header\n", "a.blend": b"BLENDER"}
    for name, content in bad.items():
        p = os.path.join(folder("mesh/bad"), name)
        with open(p, "wb") as f:
            f.write(content)
        r = run(EXE, "bake", "-q", "-r", "24", "--mesh", p, "-o", os.path.join(d, "bad.vdb"), ok=False, timeout=60)
        need(r.returncode in (1, 2) and "error" in r.stdout + r.stderr or (name == "holes.glb" and r.returncode == 0), f"{name}: exit {r.returncode} {(r.stdout + r.stderr)[-300:]}")
    # The same for a bad file in the middle of an animation.
    gap = folder("mesh/late")
    for i in range(4):
        write_obj(os.path.join(gap, f"b_{i + 1:03d}.obj"), BOX, BOX_FACES)
    with open(os.path.join(gap, "b_002.obj"), "w") as f:
        f.write("v 0 0 0\nf 1 2 3\n")
    r = run(EXE, "bake", "-q", "-r", "24", "--frames=1-4", "--mesh", os.path.join(gap, "b_001.obj"), "-o", os.path.join(d, "late_####.vdb"), ok=False)
    need(r.returncode == 1 and "b_002.obj" in r.stdout + r.stderr, f"a bad frame: exit {r.returncode} {(r.stdout + r.stderr)[-300:]}")
    # A project takes its mesh along; the frames become one file inside.
    p = os.path.join(d, "p.quasi")
    with open(p, "w") as f:
        json.dump({"app": "QuasiVol Studio", "format": 1, "fractal": {"settings": {"mesh": "seq/box_001.obj"}, "mesh": {"file": "seq/box_001.obj"}}}, f)
    run(EXE, "project", "pack", p, os.path.join(folder("mesh/away"), "p.quasi"))
    text = zipfile.ZipFile(os.path.join(d, "away", "p.quasi")).read("project.json").decode()
    need(WORK not in text and "packed:meshes/" in text, "the mesh isn't in the project")
    got = json.loads(run(EXE, "project", "info", os.path.join(d, "away", "p.quasi")).stdout)["fractal"]["settings"]["mesh"]
    moved, _, _ = dump("moved", "--mesh=" + got, "--freedom=0.6", "--frames=1-3", "--frame", "3", *[x for x in fixed if "mesh_up" not in x])
    other, _, _ = dump("other", *[x for x in seq if "mesh_up" not in x], "--frame", "3")
    need(sum((x > 0.5) != (y > 0.5) for x, y in zip(moved, other)) < total * 0.01, "the packed mesh is another one")
    # Opening a project that names a .blend starts nothing.
    ran, tool = os.path.join(d, "ran.txt"), os.path.join(d, "blender.bat" if os.name == "nt" else "blender.sh")
    with open(tool, "w") as f:
        f.write(f'@echo ran> "{ran}"\n' if os.name == "nt" else f'#!/bin/sh\necho ran > "{ran}"\n')
    os.chmod(tool, 0o755)
    s = Server(env=dict(ENV, BLENDER=tool))
    try:
        blend = os.path.join(d, "bad", "a.blend")
        with open(p, "w") as f:
            json.dump({"app": "QuasiVol Studio", "format": 1, "fractal": {"settings": {"mesh": blend}, "mesh": {"file": blend}}}, f)
        doc = json.loads(s.ask("/api/open", {"path": p})[1])["doc"]
        s.ask("/api/draft", {"settings": doc["fractal"]["settings"]})
        time.sleep(0.3)
        need(not os.path.exists(ran), "a project started Blender")
        r = json.loads(s.ask("/api/mesh", {"path": os.path.join(d, "seq")})[1])
        need(r["frames"] == 3 and r["follows"] == "points", str(r))
    finally:
        s.close()


def blocks(path, cells, turn=0.0, lift=0.0):
    """Writes the outer faces of unit cubes as rectangles."""
    points, faces = {}, []
    for c in cells:
        for a in range(3):
            for s in (0, 1):
                beside = tuple(v + (2 * s - 1 if i == a else 0) for i, v in enumerate(c))
                if beside in cells:
                    continue
                f = []
                for u, w in ((0, 0), (1, 0), (1, 1), (0, 1))[:: 1 if s else -1]:
                    p = list(c)
                    p[a] += s
                    p[(a + 1) % 3] += u
                    p[(a + 2) % 3] += w
                    x, y, z = p
                    f.append(points.setdefault((x * math.cos(turn) - y * math.sin(turn), x * math.sin(turn) + y * math.cos(turn), z + lift), len(points)))
                faces.append(f)
    write_obj(path, list(points), faces)


def check_mandelbox():
    """Meshes made of rectangular faces are filled with true Mandelboxes, which end at their faces and move with them."""
    d = folder("mandelbox")
    cube, stairs = os.path.join(d, "cube.obj"), os.path.join(d, "stairs.obj")
    blocks(cube, {(0, 0, 0)})
    blocks(stairs, {(0, 0, 0), (1, 0, 0), (1, 0, 1)}, turn=0.4)
    n, common = 24, ["--mesh_fractal=mandelbox", "--mesh_up=z", "--edge=0"]
    fixed = [*common, "--voxel_size=0.1", "--bounds=-1.25,-1.25,-1.25,1.25,1.25,1.25"]

    def inside(x, y, z, scale, steps):
        """The formula itself: does the point stay? Also how near it was to the limit."""
        size = 2 * (scale + 1) / (scale - 1) if scale > 0 else 2
        c = [v * size for v in (x, y, z)]
        q, least, grown = c[:], size - max(map(abs, c)), 1
        for _ in range(steps):
            q = [2 - v if v > 1 else -2 - v if v < -1 else v for v in q]
            r = sum(v * v for v in q)
            m = 4 if r < 0.25 else 1 / r if r < 1 else 1
            q = [v * m * scale + w for v, w in zip(q, c)]
            grown = grown * m * abs(scale) + 1
            least = min(least, size - max(map(abs, q)))
        return least >= 0, abs(least) > 0.05 and grown < 20  # the bake leaves out what is finer than its voxels

    checked = 0
    for scale, steps in ((2, 2), (3, 2), (-1.5, 3)):
        got, dims, about = dump("cube", "--mesh=" + cube, f"--box_scale={scale}", f"--box_iterations={steps}", *fixed)
        for i, v in enumerate(got):
            p = [0.1 * (about[a] + k) for a, k in enumerate((i // (dims[1] * dims[2]), i // dims[2] % dims[1], i % dims[2]))]
            is_in, sure = inside(*p, scale, steps)
            if sure:
                checked += 1
                need((v > 0.5) == is_in, f"scale {scale}: at {p} it is {v}, the formula says {is_in}")
    need(checked > 10000, f"only {checked} points were compared")
    # No step at all is the mesh itself; more take away; a core stays; it never leaves the mesh.
    plain, dims, _ = dump("plain", "--mesh=" + stairs, "--box_iterations=0", *fixed)
    solid, _, _ = dump("solid", "--mesh=" + stairs, "--freedom=0", *[x for x in fixed if "mandelbox" not in x])
    need(sum((a > 0.5) != (b > 0.5) for a, b in zip(plain, solid)) < 0.06 * sum(a > 0.5 for a in solid), "without steps it isn't the mesh")
    left = {}
    for name, more in {"deep": [], "core": ["--box_depth=30"], "four": ["--box_number=2"], "stretched": ["--box_stretch=on"], "turned": ["--box_turn=20"]}.items():
        v, _, _ = dump(name, "--mesh=" + stairs, "--box_scale=2.8", *more, *fixed)
        need(all(a <= 0.5 or b > 0.5 for a, b in zip(v, plain)), name + " leaves the mesh")
        left[name] = sum(a > 0.5 for a in v)
    need(0 < left["deep"] < left["core"] < sum(a > 0.5 for a in plain) and all(left.values()), str(left))
    # It moves with the mesh: two voxels up, the same two voxels up. No voxel lies exactly on a wall of the fractal.
    for i in range(3):
        blocks(os.path.join(folder("mandelbox/seq"), f"b_{i + 1:03d}.obj"), {(0, 0, 0), (1, 0, 0)}, turn=0.3, lift=0.0437 * i)
    seq = ["--mesh=" + os.path.join(d, "seq", "b_001.obj"), "--frames=1-3", "--box_scale=2.5", *common, "--mesh_fit=off", "--voxel_size=0.0437", "--bounds=-0.4,-0.1,-0.2,2.1,1.7,1.3"]
    first, dims, _ = dump("f1", *seq, "--frame", "1")
    third, _, _ = dump("f3", *seq, "--frame", "3")
    nz, off, total = dims[2], 0, 0
    for i in range(0, len(first), nz):
        off += sum((x > 0.5) != (y > 0.5) for x, y in zip(first[i:i + nz - 2], third[i + 2:i + nz]))
        total += sum(x > 0.5 for x in first[i:i + nz])
    need(total > 200 and off < total * 0.05, f"it doesn't move with the mesh: {off} of {total} voxels differ")
    # Other meshes are refused in a sentence, and what isn't possible too.
    star = os.path.join(ROOT, "examples", "starfish.glb")
    for mesh, option, word in ((star, "--box_scale=2", "rectangular"), (cube, "--box_scale=1", "box_scale"), (cube, "--box_iterations=99", "box_iterations")):
        r = run(EXE, "bake", "-q", "-r", "24", "--mesh", mesh, "--mesh_fractal=mandelbox", option, "-o", os.path.join(d, "no.vdb"), ok=False)
        need(r.returncode in (1, 2) and word in r.stdout + r.stderr, f"{option}: exit {r.returncode} {(r.stdout + r.stderr)[-300:]}")
    s = Server()
    try:
        parts = [json.loads(s.ask("/api/mesh", {"path": p})[1]) for p in (cube, stairs, star)]
        need([p["boxes"] for p in parts] == [1, 1, 0] and parts[2]["others"] > 0, str([(p["boxes"], p["others"]) for p in parts]))
    finally:
        s.close()
    return f"{checked} points like the formula"


def check_meshes_from_blender():
    """Meshes come out of Blender with their modifiers, frame by frame."""
    blender = os.environ.get("BLENDER") or shutil.which("blender") or "/Applications/Blender.app/Contents/MacOS/Blender"
    if not os.path.exists(blender):
        raise Skip("no Blender here")
    d = folder("blender-mesh")
    file, script = os.path.join(d, "a.blend"), os.path.join(d, "make.py")
    with open(script, "w") as f:  # a moving cube with a hole that moves through it: other points in every frame
        f.write(f"""import bpy
bpy.ops.wm.read_factory_settings(use_empty=True)
s = bpy.context.scene; s.frame_end = 5
bpy.ops.mesh.primitive_cylinder_add(radius=.3, depth=4); c = bpy.context.object; c.name = "Cutter"; c.hide_render = True
bpy.ops.mesh.primitive_uv_sphere_add(radius=.5, location=(0, 5, 0)); bpy.context.object.name = "Ball"; bpy.context.object.scale.x = -1
bpy.ops.mesh.primitive_cube_add(); o = bpy.context.object; o.name = "Box é"
m = o.modifiers.new("Cut", "BOOLEAN"); m.object = c; m.operation = "DIFFERENCE"
for f, x in ((1, 0), (5, 2)):
    o.location.x = x; o.keyframe_insert("location", frame=f); c.location.x = x * 1.4; c.keyframe_insert("location", frame=f)
bpy.ops.wm.save_as_mainfile(filepath={file!r})
""")
    run(blender, "--background", "--factory-startup", "--python", script)
    before = open(file, "rb").read()
    names = run(EXE, "mesh", file, "--list").stdout.split("\n")
    need({"Box é", "Cutter"} <= set(names), str(names))
    out = os.path.join(d, "box.qvmesh")
    run(EXE, "mesh", file, "--object", "Box é", "-o", out)
    kind = struct.unpack("<dII", open(out, "rb").read()[8:24])
    need(kind[1:] == (5, 2), f"frames and kind are {kind[1:]}")
    need(open(file, "rb").read() == before, "the .blend was changed")
    ball = os.path.join(d, "ball.qvmesh")
    run(EXE, "mesh", file, "--object", "Ball", "-o", ball)
    need(b"UVS1" in open(ball, "rb").read(), "the UV map is missing")
    bake(os.path.join(d, "uv.vdb"), "--mesh", ball, "--relief_layout=uv", "-r", "40", "--report=off")
    bake(os.path.join(d, "b_####.vdb"), "--mesh", out, "-f", "1-5", "-r", "40", "--report=off")


def glb(path):
    """The JSON part of a GLB, and its number of triangles."""
    with open(path, "rb") as f:
        data = f.read()
    need(data[:4] == b"glTF" and struct.unpack("<I", data[8:12])[0] == len(data), "not a whole GLB")
    j = json.loads(data[20:20 + struct.unpack("<I", data[12:16])[0]])
    return j, sum(j["accessors"][p.get("indices", p["attributes"]["POSITION"])]["count"] // 3 for m in j["meshes"] for p in m["primitives"])


def check_mesh_export():
    """A baked volume as a mesh: closed, of the right size, with its shading, as small as promised."""
    d = folder("export")
    ball = os.path.join(d, "ball.vdb")
    run(EXE, "bake", "-q", "--preflight=off", "--report=off", "-r", "96", "-i", "6", "--grids=density,trap", "-o", ball)

    def export(name, *more, source=ball, ok=True):
        return run(EXE, "export", source, "-o", os.path.join(d, name), "--resolution", "64", *more, ok=ok)
    export("a.stl", "--colors", "none")
    data = open(os.path.join(d, "a.stl"), "rb").read()
    n = struct.unpack("<I", data[80:84])[0]
    need(len(data) == 84 + 50 * n and n > 2000, f"the STL has {n} triangles in {len(data)} bytes")
    volume, edges = 0.0, {}
    for i in range(n):
        v = struct.unpack("<9f", data[84 + 50 * i + 12:84 + 50 * i + 48])
        a, b, c = v[:3], v[3:6], v[6:]
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6
        for p, q in ((a, b), (b, c), (c, a)):
            edges[p, q] = edges.get((p, q), 0) + 1
    need(volume > 0.5, f"inside out or empty: the volume is {volume}")
    need(all(edges.get((q, p)) == k for (p, q), k in edges.items()), "the surface has gaps")
    # Colors, fewer triangles, compression.
    proj = project(os.path.join(d, "p.quasi"), ball)
    export("full.glb", "--pixels", "512", source=proj)
    whole, many = glb(os.path.join(d, "full.glb"))
    need(whole["materials"], "no material")
    export("small.glb", "--pixels", "512", "--keep", "20", "--compression", "compact", source=proj)
    small, few = glb(os.path.join(d, "small.glb"))
    need(few < many * 0.3 and "KHR_mesh_quantization" in small["extensionsRequired"], f"{few} of {many} triangles")
    for name in ("p.ply", "p.obj"):
        export(name, "--colors", "points" if name == "p.ply" else "pictures", "--pixels", "256", source=proj)
    need(b"property uchar red" in open(os.path.join(d, "p.ply"), "rb").read(600), "the PLY has no colors")
    need("mtllib p.mtl" in open(os.path.join(d, "p.obj")).read(400) and os.path.exists(os.path.join(d, "p.mtl")), "the OBJ has no material")
    # A ZIP holds only its own files.
    export("z.zip", "--type", "obj", "--pixels", "256", source=proj)
    names = zipfile.ZipFile(os.path.join(d, "z.zip")).namelist()
    need(zipfile.ZipFile(os.path.join(d, "z.zip")).testzip() is None and names and all(x.startswith("z.") or x.startswith("z_") for x in names), str(names))
    # The estimate, against the file.
    said = export("full.glb", "--pixels", "512", "--estimate", source=proj).stdout
    told = int(re.search(r"about (\d+) triangles", said).group(1))
    need(abs(told - many) < many * 0.35, f"estimated {told}, really {many} triangles")
    # Mistakes end in a sentence.
    for more, word in ((("--level", "2"), "level"), (("--keep", "x"), "keep"), (("--volume", "nothing"), "")):
        r = export("bad.glb", *more, source=proj, ok=False)
        need(r.returncode in (1, 2) and "error" in r.stdout + r.stderr and word in r.stdout + r.stderr, f"{more}: exit {r.returncode} {(r.stdout + r.stderr)[-200:]}")
    r = export("bad.abc", ok=False)
    need(r.returncode in (1, 2) and not os.path.exists(os.path.join(d, "bad.abc")), "an unknown type was accepted")
    cut = os.path.join(d, "cut.vdb")
    with open(cut, "wb") as f:
        f.write(open(ball, "rb").read()[:20000])
    r = export("cut.glb", source=cut, ok=False)
    need(r.returncode in (1, 2), f"a damaged volume: exit {r.returncode}")
    return f"{many} triangles, estimated {told}"


def check_examples():
    """The examples open and have all they need."""
    names = sorted(f for f in os.listdir(os.path.join(ROOT, "examples")) if f.endswith(".quasi"))
    need(len(names) >= 8, "examples are missing")
    for n in names:
        p = os.path.join(ROOT, "examples", n)
        run(EXE, "project", "info", p)
        text = zipfile.ZipFile(p).read("project.json").decode() if zipfile.is_zipfile(p) else open(p, encoding="utf8").read()
        need("/Users/" not in text and "/home/" not in text, n + " names a folder")


def check_lightning():
    """Flashes are the same each time, keep to their frames and shine in the app and in Blender."""
    d = folder("lightning")
    on = ["-r", "64", "-f", "1-12", "--lightning=on", "--lightning_rate=0.5"]
    a = bake(os.path.join(d, "a_####.vdb"), *on)
    b = bake(os.path.join(d, "b_####.vdb"), *on)
    sizes = [r["lightning_bytes"] for r in a]
    need(sizes == [r["lightning_bytes"] for r in b], "the same settings give other flashes")
    need(len(set(sizes)) > 6, f"the flashes don't change: {sizes}")
    other = bake(os.path.join(d, "c_####.vdb"), *on, "--lightning_seed=2")
    need(sizes != [r["lightning_bytes"] for r in other], "another arrangement changes nothing")
    # Two effects, each in its own part of the animation, and nothing between them.
    two = bake(os.path.join(d, "two_####.vdb"), "-r", "64", "-f", "1-20", "--lightning=on", "--lightning_rate=3", "--lightning_frames=1-8", "--lightning_linger=2", "--lightning2=on", "--lightning2_rate=3", "--lightning2_frames=12-20", "--lightning2_linger=2", "--lightning2_shape=point")
    lit = [{int(r["frame"]) for r in two if int(r[k]) > min(int(x[k]) for x in two)} for k in ("lightning_bytes", "lightning2_bytes")]
    need(lit[0] and lit[1] and lit[0] <= set(range(1, 9)) and lit[1] <= set(range(12, 21)), f"the flashes are at other frames: {lit}")
    for bad in ("--lightning2_rate=-1 --lightning2=on", "--lightning_frames=x", "--lightning13=on", "--lightning_rate=1000", "--lightning_length=nan", "--lightning_shape=ball", "--lightning_taper=2", "--lightning_inset=-1"):
        p = run(EXE, "bake", "--no-color", "-q", *on, *bad.split(), "-o", os.path.join(d, "bad_####.vdb"), ok=False)
        need(p.returncode != 0 and "lightning" in p.stdout + p.stderr, f"{bad} was accepted")

    # A project draws them by itself: the volume here has no lightning in it.
    def picture(name, settings, baked=volume()):
        file, out = os.path.join(d, name + ".quasi"), folder("lightning/" + name)
        project(file, baked, lambda s: (s["volumes"][0].update(id="fractal"), s["timeline"].update(start=1, end=1)))
        with zipfile.ZipFile(file) as z:
            doc = json.loads(z.read("project.json"))
        doc["fractal"] = {"settings": dict(settings, lightning_color="1 1 1")}
        with zipfile.ZipFile(file, "w") as z:
            z.writestr("project.json", json.dumps(doc))
        return read_png(os.path.join(out, render(file, out, "--device", "cpu")[0]))[3]

    settings = {"lightning": True, "lightning_rate": 8, "lightning_max": 60, "lightning_area": 1.2, "lightning_hollow": 0.9}
    jobs = {"without": {}, "bolts": settings, "points": dict(settings, lightning_shape="point")}
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        light = dict(zip(jobs, (sum(x) / len(x) for x in pool.map(lambda n: picture(n, jobs[n]), jobs))))
    need(light["bolts"] > light["without"] + 2 and light["points"] > light["without"] + 2, f"the flashes don't shine: {light}")

    blender = os.environ.get("BLENDER") or shutil.which("blender") or "/Applications/Blender.app/Contents/MacOS/Blender"
    if not os.path.exists(blender):
        return "Blender isn't here to look at them"
    baked = os.path.join(d, "still.vdb")
    # The first effect is so weak that only the second can be what Blender shows.
    bake(baked, "-r", "64", "--report=off", "--lightning=on", "--lightning_min=0", "--lightning_max=0", "--lightning2=on", "--lightning2_rate=8", "--lightning2_area=1.2", "--lightning2_hollow=0.9")
    hidden = os.path.join(d, "hidden.vdb")
    bake(hidden, "-r", "128", "--report=off", "--lightning=on", "--lightning_rate=8", "--lightning_hidden=on", "--lightning_inset=0", "--lightning_taper=1")
    scene = json.load(open(project_json(os.path.join(d, "blender.json"), baked, True), encoding="utf8"))
    script = os.path.join(d, "look.py")
    with open(script, "w", encoding="utf8") as f:
        f.write(f"""import bpy, sys, json
sys.path.insert(0, {os.path.join(ROOT, "integrations", "blender", "quasivol_studio")!r})
import build
data = json.load(open({os.path.join(d, "blender.json")!r}))
for shines in (False, True):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    s = bpy.context.scene
    if not shines: data["scene"]["lightning_"] = data["scene"].pop("lightning")
    else: data["scene"]["lightning"] = data["scene"].pop("lightning_")
    print("notes", build.build(s, data["scene"], frame=1))
    s.render.engine = "CYCLES"; s.cycles.samples = 8; s.render.resolution_x, s.render.resolution_y, s.render.resolution_percentage = 48, 30, 100
    s.render.image_settings.file_format = "PNG"; s.render.filepath = {d!r} + "/blender_%d.png" % shines
    bpy.ops.render.render(write_still=True)
grids = next(v for v in bpy.data.volumes if v.name.startswith("Lightning")).grids
grids.load()
print("grids", sorted(g.name for g in grids))
# Hidden lightning: no voxel of it may shine where the fractal is empty.
import openvdb
light, solid = (openvdb.read({hidden!r}, n) for n in ("lightning", "density"))
look, spots = solid.getConstAccessor(), [i.min for i in light.iterOnValues() if i.value > 1e-3]
print("hidden", len(spots), sum(look.getValue(tuple(round(x) for x in solid.transform.worldToIndex(light.transform.indexToWorld(p)))) <= 0 for p in spots))
""")
    said = run(blender, "--background", "--factory-startup", "--python-exit-code", "1", "--python", script).stdout
    need("'lightning', 'lightning2'" in said.split("grids", 1)[-1], said[-800:])
    spots, seen = map(int, re.search(r"hidden (\d+) (\d+)", said).groups())
    need(spots > 200 and seen == 0, f"{seen} of {spots} voxels of hidden lightning are outside the fractal")
    dark, bright = (sum(read_png(os.path.join(d, f"blender_{i}.png"))[3]) for i in (0, 1))
    need(bright > dark * 1.02, f"Blender shows no flashes: {dark} and {bright}")
    return "also in Blender"


def check_effects():
    """Drip and smoke keep to their box and frames, dissolve, follow their keyframes and show in the app and in Blender."""
    d = folder("effects")
    on = ["-r", "64", "--drip=on", "--smoke=on"]

    def sizes(name, *options, frames="1-12", key="drip_bytes"):
        return [int(r[key]) for r in bake(os.path.join(d, name + "_####.vdb"), "-r", "64", "-f", frames, "--merge_effects=off", *options)]

    jobs = {
        "same": lambda: need(sizes("a", *on) == sizes("b", *on), "the same settings give other drops"),
        "seed": lambda: need(sizes("c", *on) != sizes("e", *on, "--drip_seed=5"), "another arrangement changes nothing"),
        "part": lambda: (lambda x: need(x[0] == x[3] == x[-1] and max(x[5:14]) > 2 * x[0], f"drops outside their frames: {x}"))(sizes("f", "--drip=on", "--drip_frames=6-10", "--drip_dissolve=0.2", "--drip_every=3", frames="1-24")),
        "range": lambda: (lambda x: need(len(set(x[:3] + x[16:])) == 1 and x[3] < x[9] > x[15] and min(x[6:13]) > 2 * x[0], f"the drips and their easing don't fit into frames 4 to 16: {x}"))(sizes("r", "--drip=on", "--drip_frames=4-16", "--drip_ease=5", "--drip_dissolve=0", "--drip_every=2", frames="1-24")),
        "rough": lambda: need(sizes("s", "--drip=on", "--drip_rough=0", frames="8-9") != sizes("t", "--drip=on", "--drip_rough=1", frames="8-9"), "rough drops look like smooth ones"),
        "keys": lambda: (lambda x: need(x[-1] > 3 * x[0], f"the smoke doesn't follow its keyframes: {x}"))(sizes("g", "--smoke=on", "--smoke_amount=keys(1 0, 12 3)", key="smoke_bytes")),
        "rate": lambda: (lambda x: need(sum(x[10:]) > 2 * sum(x[:10]), f"the lightning doesn't follow its keyframes: {x}"))(sizes("h", "--lightning=on", "--lightning_rate=keys(1 0, 20 6)", frames="1-20", key="lightning_bytes")),
        "several": lambda: need(all(x > 1000 for x in sizes("i", "--drip=on", "--drip3=on", "--drip3_axis=+x", frames="4", key="drip3_bytes")), "the third drip effect is empty"),
    }
    for bad in ("--drip_axis=down", "--drip_every=0", "--smoke_noise=2", "--smoke_dissolve=0", "--smoke_frames=x", "--drip_size=keys(1 0.1, 12 5)", "--smoke13=on"):
        jobs[bad] = lambda bad=bad: need((lambda p: p.returncode != 0 and re.search("drip|smoke", p.stdout + p.stderr))(run(EXE, "bake", "--no-color", "-q", *on, "-f", "1-12", bad, "-o", os.path.join(d, "bad_####.vdb"), ok=False)), f"{bad} was accepted")

    # The estimate knows which frames take the longest.
    def costs():
        p = run(EXE, "bake", "--no-color", "--events", "--estimate", "-r", "256", "-f", "1-30", "--iterations=keys(1 4, 15 60, 30 4)", "-o", os.path.join(d, "cost_####.vdb"))
        e = next(json.loads(l[1:]) for l in p.stdout.splitlines() if l.startswith('@') and '"costs"' in l)["costs"]
        s = e["seconds"]
        need(len(s) == 30 and e["first"] == 1 and 9 <= s.index(max(s)) <= 19 and max(s) > 1.5 * s[0], f"the wrong frames are said to take the longest: {e}")

    # The app draws them by itself: the volume here has none in it.
    def picture(name, settings):
        file, out = os.path.join(d, name + ".quasi"), folder("effects/" + name)
        project(file, volume(), lambda s: (s["volumes"][0].update(id="fractal"), s["timeline"].update(start=1, end=60)))
        with zipfile.ZipFile(file) as z:
            doc = json.loads(z.read("project.json"))
        doc["fractal"] = {"settings": settings}
        with zipfile.ZipFile(file, "w") as z:
            z.writestr("project.json", json.dumps(doc))
        return read_png(os.path.join(out, render(file, out, "--device", "cpu", "--frames", "30")[0]))[3]

    looks = {"plain": {}, "drip": {"drip": True, "drip_size": "0.3", "drip_points": "30"}, "smoke": {"smoke": "on", "smoke_amount": "keys(1 1, 60 9)", "smoke_sources": "200"}, "none": {"smoke": "on", "smoke_amount": "0"}}
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        done = [pool.submit(f) for f in (*jobs.values(), costs)]
        seen = dict(zip(looks, pool.map(lambda n: picture(n, looks[n]), looks)))
        for f in done:
            f.result()
    far = {n: sum(abs(x - y) for x, y in zip(seen[n], seen["plain"])) / len(seen[n]) for n in looks}
    need(far["drip"] > 1 and far["smoke"] > 2 and far["none"] < 0.5, f"the effects aren't seen: {far}")

    blender = os.environ.get("BLENDER") or shutil.which("blender") or "/Applications/Blender.app/Contents/MacOS/Blender"
    if not os.path.exists(blender):
        return "Blender isn't here to look at them"
    baked = os.path.join(d, "still.vdb")
    bake(baked, *on, "--report=off", "--drip_extend=0.5", "--smoke_extend=0.25", "--merge_effects=off")
    merged, plain = os.path.join(d, "merged.vdb"), os.path.join(d, "plain.vdb")
    bake(merged, *on, "--report=off", "--drip_extend=0.5", "--smoke_extend=0.25")
    bake(plain, "-r", "64", "--report=off")
    script = os.path.join(d, "look.py")
    with open(script, "w", encoding="utf8") as f:
        f.write(f"""import bpy, sys, json, openvdb
sys.path.insert(0, {os.path.join(ROOT, "integrations", "blender", "quasivol_studio")!r})
import build
data = json.load(open({project_json(os.path.join(d, "blender.json"), baked, ["drip", "smoke"])!r}))
data["scene"]["lightning"]["settings"] = {{"drip": True, "smoke": "on", "lightning": "on"}}
print("notes", build.build(bpy.context.scene, data["scene"], frame=1))
print("volumes", sorted(v.name for v in bpy.data.volumes))
solid, drip, smoke = (openvdb.read({baked!r}, n) for n in ("density", "drip", "smoke"))
box = lambda g: [[g.transform.indexToWorld(p)[i] for p in g.evalActiveVoxelBoundingBox()] for i in range(3)]
s, a, b = box(solid), box(drip), box(smoke)
side = max(h - l for l, h in s)
# Merged: the fractal is all there, with more around it, and the add-on adds nothing a second time.
m, p = openvdb.read({merged!r}, "density"), openvdb.read({plain!r}, "density")
lo, hi = m.evalActiveVoxelBoundingBox()
import numpy as np
def values(g):
    a = np.zeros([h - l + 1 for l, h in zip(lo, hi)], np.float32)
    g.copyToArray(a, ijk=lo)
    return a
M, P, n = values(m), values(p), m.metadata
data["scene"]["volumes"][0]["path"] = {merged!r}
data["scene"]["lightning"].update(baked=["lightning"], merged=["drip", "smoke"], settings={{"drip": True, "smoke": "on"}})
before = len(bpy.data.volumes)
print("merged", len(openvdb.readAllGridMetadata({merged!r})), float((M - P).min()) > -1e-3, int((M - P > 0.002).sum()), n["file_voxel_count"] == m.activeVoxelCount(), tuple(n["file_bbox_min"]) == tuple(lo) and tuple(n["file_bbox_max"]) == tuple(hi), [x for x in build.build(bpy.context.scene, data["scene"], frame=1) if "baked files" in x], len(bpy.data.volumes) - before)
print("boxes", (s[2][0] - a[2][0]) / side, (a[2][1] - s[2][1]) / side, max(max(s[i][0] - b[i][0], b[i][1] - s[i][1]) for i in range(3)) / side)
""")
    said = run(blender, "--background", "--factory-startup", "--python-exit-code", "1", "--python", script).stdout
    need("Drip" in said and "Smoke" in said and "lightning isn't in the baked files" in said, said[-800:])
    got = re.search(r"merged 1 True (\d+) True True \[\] (\d+)", said)
    need(got and int(got[1]) > 20000 and int(got[2]) == len(SCENE["volumes"]), "the merged volume is wrong: " + (re.search("merged .*", said) or [said[-600:]])[0])
    below, above, around = map(float, re.search(r"boxes (\S+) (\S+) (\S+)", said).groups())
    need(0.1 < below < 0.52 and above < 0.1 and 0.05 < around < 0.27, f"the drops or the smoke leave their box: {below}, {above}, {around}")
    return "also in Blender"


def project_json(path, volume_path, baked):
    """What the app hands to Blender: the scene of a project with lightning."""
    s = copy.deepcopy(SCENE)
    s["volumes"][0].update(path=volume_path, id="fractal")
    s["lightning"] = {"settings": {"lightning": "on", "lightning2": "on", "lightning2_color": "1 1 1"}, "frames": "1-1", "baked": baked}
    with open(path, "w", encoding="utf8") as f:
        json.dump({"scene": s, "frame": 1}, f)
    return path


def weights(f, n=48, lo=-1.35, size=2.7):
    """Weights as the page writes them (see ui/weights.js): f(x, y, z) gives 0 to 1."""
    cell, layers = size / (n - 1), []
    for x in range(n):
        v = bytes(round(255 * f(lo + x * cell, lo + y * cell, lo + z * cell)) for y in range(n) for z in range(n))
        out, i = bytearray(), 0
        while any(v[i:]):
            j = i
            while j < len(v) and (not v[j]) == (not v[i]) and j - i < (128 if v[i] else 16384):
                j += 1
            k = j - i - 1
            out += bytes([128 + k]) + v[i:j] if v[i] else bytes([k]) if k < 64 else bytes([64 + (k >> 8), k & 255])
            i = j
        layers.append(base64.b64encode(out).decode())
    return f"{lo},{lo},{lo},{cell},{n},{n},{n}:" + ".".join(layers)


def check_painted_weights():
    """Drips, smoke and lightning come from where weights are painted, and damaged weights are refused."""
    d = folder("weights")
    text = " ".join(f"{n}={weights(f)}" for n, f in {"left%20side": lambda x, y, z: x < -0.5, "all": lambda x, y, z: 1, "none": lambda x, y, z: 0}.items())
    config = os.path.join(d, "weights.config")
    with open(config, "w", encoding="utf8") as f:
        f.write("weights = " + text + "\n")

    def picture(name, settings):
        file, out = os.path.join(d, name + ".quasi"), folder("weights/" + name)
        project(file, volume(), lambda s: (s["volumes"][0].update(id="fractal", keys=[], transform={"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]}), s["timeline"].update(start=1, end=60), s["camera"].update(keys=[], transform={"position": [0, -7, -0.3], "rotation": [90, 0, 0], "scale": [1, 1, 1]})))
        with zipfile.ZipFile(file) as z:
            doc = json.loads(z.read("project.json"))
        doc["fractal"] = {"settings": dict(settings, weights=text)}
        with zipfile.ZipFile(file, "w") as z:
            z.writestr("project.json", json.dumps(doc))
        return read_png(os.path.join(out, render(file, out, "--device", "cpu", "--frames", "40")[0]))

    def size(name, *options):
        return int(bake(os.path.join(d, name + "_####.vdb"), "-r", "48", "-f", "40-41", "--drip=on", "--merge_effects=off", "--config", config, *options)[0]["drip_bytes"])

    drip, smoke = {"drip": True, "drip_size": "0.2", "drip_points": "30", "drip_dissolve": "0"}, {"smoke": True, "smoke_amount": "4", "smoke_rise": "0"}
    looks = {"plain": {}, "drip": dict(drip, drip_weights="left side"), "right": dict(drip, drip_weights="left side", drip_weights_invert=True), "smoke": dict(smoke, smoke_weights="left side"),
             "lightning": {"lightning": True, "lightning_shape": "point", "lightning_rate": "4", "lightning_max": "400", "lightning_weights": "left side"}}
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        seen = dict(zip(looks, pool.map(lambda n: picture(n, looks[n]), looks)))
        sizes = dict(zip(("all", "none", "nothing"), pool.map(lambda n: size("size_" + n, *([] if n == "nothing" else ["--drip_weights=" + n])), ("all", "none", "nothing"))))
        bad = {"a name": ["--drip_weights=other"], "the text": ["--drip_weights=a", "--weights=a=1,2,3"], "a size": ["--drip_weights=a", "--weights=a=0,0,0,1,9999,9999,9999:"], "the data": ["--drip_weights=a", "--weights=a=0,0,0,1,2,2,2:!!.??"]}
        for what, p in zip(bad, pool.map(lambda o: run(EXE, "bake", "--no-color", "-q", "-r", "32", "--drip=on", *o, "-o", os.path.join(d, "bad.vdb"), ok=False), bad.values())):
            need(p.returncode not in (0, None) and p.returncode > 0 and "weights" in p.stdout + p.stderr, f"{what} was accepted: {p.stdout[-300:]}{p.stderr[-300:]}")
    w, h, _, plain = seen["plain"]
    ch = len(plain) // (w * h)

    def share(name):
        """How much of the change is on the left."""
        sides = [0, 0]
        for i, (x, y) in enumerate(zip(seen[name][3], plain)):
            sides[(i // ch) % w >= w // 2] += abs(x - y) if abs(x - y) > 6 else 0
        need(sum(sides) > 1000, f"{name} isn't seen: {sides}")
        return sides[0] / sum(sides)

    at = {n: round(share(n), 2) for n in ("drip", "right", "smoke", "lightning")}
    need(at["drip"] > 0.7 and at["right"] < 0.5 and at["smoke"] > 0.8 and at["lightning"] > 0.65, f"on the left: {at}")
    need(sizes["all"] > 3 * sizes["none"] and sizes["nothing"] > 3 * sizes["none"], str(sizes))


def check_merged_effects():
    """Drips and smoke are baked into the fractal's density, are drawn only once, and count as changed when they change."""
    d = folder("merged")
    on = ["-r", "72", "--drip=on", "--smoke=on", "--report=off"]
    files = {n: os.path.join(d, n + ".vdb") for n in ("merged", "spilled", "raw", "plain")}
    bake(files["merged"], *on)
    bake(files["spilled"], *on, "--memory_limit=0.0002")
    bake(files["raw"], *on, "--compression=none")
    bake(files["plain"], "-r", "72", "--report=off")
    a, b = (open(files[n], "rb").read() for n in ("merged", "spilled"))
    need(len(a) == len(b) and sum(x != y for x, y in zip(a, b)) <= 60, "a temporary file changes the volume")  # their ids differ
    need(not [n for n in os.listdir(d) if "spill" in n and not n.endswith(".vdb")], f"temporary files are left: {os.listdir(d)}")

    def usual(s):
        """A material as new projects have it, in the color of smoke."""
        s["volumes"][0].update(id="fractal")
        s["render"].update(animateSeed=False, samples=64)
        for n in s["volumes"][0]["graph"]["nodes"]:
            n["values"].update({"b": [40]} if n["type"] == "math" else {"color": [0.8, 0.8, 0.82], "anisotropy": [0]} if n["type"] == "principled" else {})

    def picture(name, path, settings):
        file, out = os.path.join(d, name + ".quasi"), folder("merged/" + name)
        project(file, path, usual)
        with zipfile.ZipFile(file) as z:
            doc = json.loads(z.read("project.json"))
        doc["fractal"] = {"settings": settings}
        with zipfile.ZipFile(file, "w") as z:
            z.writestr("project.json", json.dumps(doc))
        return read_png(os.path.join(out, render(file, out, "--device", "cpu", "--frames", "1")[0]))[3]

    both = {"drip": True, "smoke": "on"}
    looks = {"once": ("merged", both), "file": ("merged", {}), "raw": ("raw", both), "plain": ("plain", {}), "live": ("plain", both), "more": ("merged", dict(both, drip2=True, drip2_axis="+x", drip2_size="0.4", drip2_stream="1"))}
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        seen = dict(zip(looks, pool.map(lambda n: picture(n, files[looks[n][0]], looks[n][1]), looks)))
    far = lambda x, y: sum(abs(p - q) for p, q in zip(seen[x], seen[y])) / len(seen[x])
    need(far("once", "file") == 0, "effects that are in the volume are drawn a second time")
    need(far("raw", "file") == 0, "without compression it looks different")
    need(far("file", "plain") > 1.5 and far("file", "live") < 0.5 * far("file", "plain"), f"merged effects look wrong: {far('file', 'plain')}, {far('file', 'live')}")
    need(far("more", "file") > 0.5, "an effect that isn't in the volume isn't drawn")
    if not browser.find():
        return "without the page: no browser here"
    s, page = Server(), None
    out, pics = os.path.join(d, "page", "v.vdb").replace("\\", "/"), os.path.join(d, "pics").replace("\\", "/")
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        got = page.js(f"""Object.assign(window, {{ core: await import('/core.js'), ch: await import('/channels.js'), v: await import('/viewport.js'), f: await import('/files.js'), r: await import('/page_render.js') }});
            window.until = async (t, ms = 20000) => {{ const e = Date.now() + ms; while (Date.now() < e) {{ if (await t()) return; await new Promise(k => setTimeout(k, 40)); }} throw new Error('waited in vain for ' + t + JSON.stringify(Object.values(core.S.jobs).map(j => [j.kind, j.state, j.result.error])) + (document.querySelector('dialog[open]')?.innerText || '')); }};
            const {{ S }} = core; S.settings.quiet = ['still', 'large', 'time', 'memory', 'open', 'shape', 'offscreen', 'dark', 'long', 'replace'];
            core.edit(null, () => {{ ch.setAnimated(true); ch.T().start = 1; ch.T().end = 3; for (const [k, x] of Object.entries({{ resolution: '64', iterations: '4', preflight: false, power: '6+2*t', drip: true, drip_size: '0.2' }})) ch.put(k, x);
              ch.F().output = {json.dumps(out)}; Object.assign(S.doc.scene.output, {{ width: 48, height: 48, percent: 100, folder: {json.dumps(pics)} }}); S.doc.scene.render.samples = 2; }}, true);
            await r.bakeThenRender(); if (document.querySelector('dialog[open]')) throw new Error(document.querySelector('dialog[open]').innerText);
            const done = k => Object.values(S.jobs).filter(j => j.kind === k && j.state === 'done').length; await until(() => done('render') === 1);
            const out = [done('bake'), v.isBaked(), v.liveScene(true).lightning.merged]; const change = async g => {{ core.edit(null, g, true); out.push(v.isBaked()); core.undo(); await rested(60); }};
            await change(() => ch.put('drip_size', '0.3')); await change(() => ch.put('merge_effects', false)); await change(() => ch.put('smoke', true)); await change(() => ch.put('lightning', true)); out.push(v.isBaked());
            S.path = {json.dumps(d.replace(chr(92), '/') + '/p.quasi')}; await f.save(); await f.open(S.path, true); out.push(v.isBaked(), v.liveScene(true).lightning.merged); return out""")
        need(got == [1, True, ["drip"], False, False, False, True, True, True, ["drip"]], str(got))
        need(len([n for n in os.listdir(pics) if n.endswith(".png")]) == 3, str(os.listdir(pics)))
        # With another shape there is a question about the old pictures, and it comes before the bake.
        got = page.js("""ch.put('power', '4+2*t'); core.refresh(true); const old = Object.keys(core.S.jobs), w = r.bakeThenRender(); await until(() => document.querySelector('dialog[open]')); const t = document.querySelector('dialog[open]').innerText, busy = Object.values(core.S.jobs).some(j => j.state === 'running');
            [...document.querySelectorAll('dialog[open] button')].find(b => b.textContent === 'Replace').click(); await w; await until(() => Object.values(core.S.jobs).some(j => j.kind === 'render' && j.state === 'done' && !old.includes(String(j.id)))); return [/already has pictures/.test(t), busy, !!document.querySelector('dialog[open]')]""")
        need(got == [True, False, False], str(got))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_flow_stays_in_place():
    """On a fractal that changes, drips and smoke keep their places from frame to frame, in bakes, drafts and renders."""
    d = folder("flow")
    twist = {"phi_phase": "1440*t", "julia_mix": "0.6", "julia_x": "0.5", "iterations": "8"}
    common = ["-r", "80", *(f"--{k}={v}" for k, v in twist.items()), "--frames=1-60", "--step=1"]
    for f in range(1, 61, 4):
        bake(os.path.join(d, "v", "twist_####.vdb"), *common, "--frame", str(f), "--report=off")
    for f in (30, 31, 32):
        bake(os.path.join(d, "v", "twist_####.vdb"), *common, "--frame", str(f), "--report=off")
    # Painted weights as the page saves them.
    numbers, layers = weights(lambda x, y, z: 1 if x > -0.3 else 0).split(":")
    lo, cell, n = numbers.split(",")[:3], float(numbers.split(",")[3]), numbers.split(",")[4:]
    painted = [{"name": "Right & up", "lo": [float(v) for v in lo], "cell": cell, "n": [int(v) for v in n], "layers": layers.split(".")}]
    drip = {"drip": True, "drip_stream": "1", "drip_run": "1", "drip_size": "0.12", "drip_speed": "0.02", "drip_dissolve": "0", "drip_wobble": "0", "drip_detail": "128", "drip_rough": "0"}

    def pictures(name, settings, path):
        file, out = os.path.join(d, name + ".quasi"), folder("flow/" + name)
        project(file, path, lambda s: (s["volumes"][0].update(id="fractal", keys=[], transform={"position": [0, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]}), s["timeline"].update(start=1, end=60), s["camera"].update(keys=[], transform={"position": [0, -8, -0.5], "rotation": [90, 0, 0], "scale": [1, 1, 1]}), s["render"].update(samples=48, animateSeed=False)), width=96, height=96)
        with zipfile.ZipFile(file) as z:
            doc = json.loads(z.read("project.json"))
        doc["fractal"] = {"settings": settings, "weights": painted}
        with zipfile.ZipFile(file, "w") as z:
            z.writestr("project.json", json.dumps(doc))
        return [read_png(os.path.join(out, f))[3] for f in render(file, out, "--device", "cpu", "--frames", "30-32")]

    files = os.path.join(d, "v", "twist_####.vdb")
    looks = {"plain": {}, "drip": drip, "painted": dict(drip, drip_weights="Right & up"), "rough": dict(drip, drip_rough="0.45"), "smoke": {"smoke": True, "smoke_amount": "4", "smoke_sources": "30"}}
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        seen = dict(zip(looks, pool.map(lambda k: pictures(k, looks[k], files), looks)))
    # Beside the fractal, where only the effect changes anything: how much of it is somewhere else a frame later.
    plain = seen["plain"]
    beside = [i for i in range(len(plain[0])) if max(p[i] for p in plain) - min(p[i] for p in plain) <= 3]
    moved = {}
    for k in ("drip", "painted", "rough", "smoke"):
        there = [[abs(p[i] - plain[0][i]) for i in beside] for p in seen[k]]
        need(sum(there[0]) > 2000, f"{k} isn't seen: {sum(there[0])}")
        moved[k] = round(max(sum(abs(x - y) for x, y in zip(a, b)) / (sum(a) + sum(b)) for a, b in zip(there, there[1:])), 2)
    # Bumps move along with the liquid, which counts as a little more.
    need(all(v < (0.25 if k == "rough" else 0.2) for k, v in moved.items()), f"the effects jump: {moved}")
    if not browser.find():
        return f"moved in a frame: {moved}"
    # A draft is a single frame. The page has some tiny ones made, and again when the fractal changes.
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        got = page.js(f"""const core = await import('/core.js'), ch = await import('/channels.js'), v = await import('/viewport.js'), out = [];
            const until = async t => {{ const e = Date.now() + 30000; while (Date.now() < e) {{ if (t()) return; await new Promise(k => setTimeout(k, 40)); }} throw new Error('waited in vain for ' + t); }}, whole = () => v.liveScene().lightning?.whole;
            core.edit(null, () => {{ ch.setAnimated(true); ch.T().start = 1; ch.T().end = 40; for (const [k, x] of Object.entries({json.dumps(twist)})) ch.put(k, x); }}, true); core.emit('page', 'bake'); core.refresh(true); await until(() => core.S.draft.path); await rested(300); out.push(!!core.S.draft.whole);
            core.edit(null, () => ch.put('drip', true), true); await until(() => whole()); const one = whole(); out.push(/whole-/.test(one)); core.edit(null, () => ch.put('drip_size', '0.2'), true); await rested(300); out.push(whole() === one);
            core.edit(null, () => ch.put('iterations', '5'), true); out.push(whole()); await until(() => whole() && whole() !== one); core.edit(null, () => {{ ch.put('phi_phase', ''); ch.put('julia_mix', ''); }}, true); await rested(300); out.push(whole()); return out""")
        need(got == [False, True, True, "", ""], str(got))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()
    return f"moved in a frame: {moved}"


def check_steady_bar():
    """The bar above the picture keeps its height while the samples are counted, however wide the window is."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        jumps = []
        for width in range(480, 1500, 85):
            page.call("Emulation.setDeviceMetricsOverride", width=width, height=760, deviceScaleFactor=1, mobile=False)
            jumps += page.js("""const core = await import('/core.js'), bar = document.getElementById('viewbar'), out = [];
                const texts = [{}, { samples: 1, target: 128 }, { samples: 99, target: 128, memory: 3.5e6, device: 'Apple M4' }, { phase: 'Opening frame 120 of Fractal', fraction: 0.45, samples: 1024, target: 2048, memory: 9.9e8, device: 'NVIDIA GeForce RTX 4090 Laptop GPU' }];
                for (const p of ['scene', 'bake', 'shading', 'fractal']) { core.emit('page', p); if (p === 'fractal') core.emit('show-volume'); await rested(30);
                    const h = new Set(texts.map(x => { core.S.live = x; core.emit('live'); return bar.offsetHeight; })); if (h.size > 1) out.push(`${innerWidth} wide, ${p}: ${[...h]}`); } return out""")
        need(not jumps, "the bar jumps: " + "; ".join(jumps[:6]))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_volumes_from_a_folder():
    """Volumes that are there already in the place of a bake: chosen, saved, opened again, rendered, and given up."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    d = folder("own volumes")
    mine, mixed, out = [os.path.join(d, n).replace("\\", "/") for n in ("my frames", "mixed", "pictures")]
    os.makedirs(mixed)
    run(EXE, "bake", "--no-color", "-q", "--resolution=64", "--iterations=4", "--power=4+4*t", "--frames=1-4", f"--output={mine}/morph_####.vdb")
    for i in (1, 2, 4):
        shutil.copy(f"{mine}/morph_000{i}.vdb", f"{mixed}/b_{i}.vdb")
    shutil.copy(f"{mine}/morph_0001.vdb", f"{mixed}/alone.vdb")
    run(EXE, "bake", "--no-color", "-q", "--resolution=48", "--iterations=4", "--grids=trap", f"--output={d}/other/only trap.vdb")
    before = {f: os.path.getmtime(f"{mine}/{f}") for f in os.listdir(mine)}
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}")
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 60, "the page didn't get ready")
        page.js("""Object.assign(window, { core: await import('/core.js'), ch: await import('/channels.js'), v: await import('/viewport.js'), f: await import('/files.js'), b: await import('/page_bake.js'), r: await import('/page_render.js') });
            window.until = async (t, ms = 20000) => { const e = Date.now() + ms; while (Date.now() < e) { if (await t()) return; await new Promise(k => setTimeout(k, 40)); } throw new Error('waited in vain for ' + t); };
            window.box = () => document.querySelector('dialog[open]'); window.press = t => [...(box() || document).querySelectorAll('button')].filter(x => x.offsetParent && x.textContent.trim() === t).at(-1).click();
            window.type = p => { const i = [...document.querySelectorAll('details.panel')].find(x => x.querySelector('summary span')?.textContent === 'Volumes You Already Have').querySelector('input[type=text]'); i.value = p; i.dispatchEvent(new Event('change')); return i; };
            window.at = () => [v.usesOwn(), v.isBaked(), (ch.F().baked?.path || '').split('/').slice(-2).join('/'), ch.T().start, ch.T().end];
            core.emit('page', 'bake'); await rested(100); return 1""")
        got = page.js(f"type({json.dumps(mine)}); await until(() => v.usesOwn()); return at()")
        need(got == [True, True, "my frames/morph_####.vdb", 1, 4], str(got))
        got = page.js("const t = document.getElementById('time'); await rested(100); const shown = !!t.offsetParent, f = new Set(); document.getElementById('t_play').click(); for (let i = 0; i < 80 && f.size < 4; i++) { f.add(core.S.frame); await new Promise(k => setTimeout(k, 20)); } document.getElementById('t_play').click(); return [shown, [...f].sort()]")
        need(got == [True, [1, 2, 3, 4]], "the volumes can't be played: " + str(got))
        # The fractal's settings have no say now, and it is saved with a path that moves along with the folder.
        got = page.js(f"ch.put('power', '3'); core.refresh(true); await rested(100); core.S.path = {json.dumps(d + '/p.quasi')}; if (!await f.save()) throw new Error('not saved'); await f.open(core.S.path, true); return [...at(), core.S.dirty, v.liveScene(true).volumes[0].path]".replace("\\\\", "/"))
        need(got[:6] == [True, True, "my frames/morph_####.vdb", 1, 4, False] and got[6].endswith("my frames/morph_####.vdb"), str(got))
        with zipfile.ZipFile(f"{d}/p.quasi") as z:
            doc = json.loads(z.read("project.json"))
        need(doc["scene"]["volumes"][0]["path"] == "my frames/morph_####.vdb" == doc["fractal"]["baked"]["path"], str(doc["fractal"]["baked"]))
        # Rendered without a question about baking.
        page.js(f"Object.assign(core.S.doc.scene.output, {{ width: 64, height: 48, percent: 100, folder: {json.dumps(out)} }}); core.S.doc.scene.render.samples = 2; core.S.settings.quiet = ['dark', 'offscreen', 'long']; core.refresh(true); await r.render(); if (box()) throw new Error(box().innerText); await until(() => Object.values(core.S.jobs).some(j => j.kind === 'render' && j.state !== 'running'), 60000); return 1")
        need(len([n for n in os.listdir(out) if n.endswith(".png")]) == 4, str(os.listdir(out)))
        # Several in one folder: the app asks. A gap is said, and files without the material's grid are noticed.
        got = page.js(f"type({json.dumps(mixed)}); await until(box); const o = [...box().querySelectorAll('option')].map(x => x.textContent); press('Use these'); await until(() => /b_#/.test(ch.F().baked.path)); await rested(100); return [o, ch.F().baked.count, document.body.innerText.includes('A frame in between is missing')]")
        need(got == [["b_#.vdb, frames 1 to 4", "alone.vdb"], 3, True], str(got))
        got = page.js(f"type({json.dumps(d + '/other')}); await until(() => /trap/.test(ch.F().baked.path)); await rested(100); press('Set up the material'); await until(() => v.fractalVolume().graph.nodes.some(n => n.options.grid === 'trap')); await rested(100); return [ch.F().baked.animated, [...document.querySelectorAll('button')].some(x => x.offsetParent && x.textContent === 'Set up the material')]")
        need(got == [False, False], str(got))
        # What can't be used changes nothing.
        got = page.js(f"const i = type({json.dumps(d + '/nowhere')}); await until(() => /can't be found/.test(document.body.innerText)); await until(() => /other$/.test(i.value)); type({json.dumps(out)}); await until(() => /There are no volumes in/.test(document.body.innerText)); return at()")
        need(got[:3] == [True, True, "other/only trap.vdb"], str(got))
        # Files of another bake where the new one would go can be used as they are.
        got = page.js(f"press('Back to the fractal'); await until(() => !ch.F().baked); core.edit(null, () => {{ ch.setAnimated(true); ch.put('resolution', '48'); ch.put('iterations', '4'); ch.T().start = 1; ch.T().end = 4; ch.F().output = {json.dumps(mine + '/morph.vdb')}; }}, true); const w = b.bake(); await until(box); const t = box().innerText; press(`Use them, don't bake`); await w; await until(() => v.usesOwn()); return [t.includes('4 files from another bake'), Object.values(core.S.jobs).some(j => j.kind === 'bake'), ...at()]")
        need(got == [True, False, True, True, "my frames/morph_####.vdb", 1, 4], str(got))
        need({f: os.path.getmtime(f"{mine}/{f}") for f in os.listdir(mine)} == before, "the chosen files were changed")
        # A new bake takes over.
        got = page.js(f"core.edit(null, () => {{ ch.F().output = {json.dumps(d + '/new.vdb')}; ch.put('preflight', false); }}, true); core.S.settings.quiet = ['still', 'large', 'time', 'memory', 'open', 'shape']; await b.bake(); await until(() => !v.usesOwn() && v.isBaked(), 60000); return at()")
        need(got[2].endswith("/new_####.vdb"), str(got))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_weight_painting():
    """Painting with the mouse, its tools and undo; the right-click menu; and typing into settings with a checkbox."""
    if not browser.find():
        raise Skip("needs Chrome, Chromium or Edge")
    s, page = Server(), None
    try:
        page = browser.Page(f"http://127.0.0.1:{s.port}/?k={s.token}", (1300, 800))
        page.wait(lambda: page.js("return !!document.body?.classList.contains('ready')"), 30, "the page didn't get ready")
        page.js("""Object.assign(window, { core: await import('/core.js'), ch: await import('/channels.js'), v: await import('/viewport.js'), p: await import('/paint.js'), w: await import('/weights.js'), so: await import('/solid.js') });
            window.sum = () => { const g = p.activeGroup(); return g ? w.valuesOf(g).reduce((a, b) => a + b, 0) : 0; };
            window.press = t => { const b = [...document.querySelectorAll('button')].filter(b => b.offsetParent && b.textContent.trim().startsWith(t)).at(-1); if (!b) throw new Error('no button ' + t); b.click(); };
            core.emit('page', 'bake'); await rested(100); [...document.querySelectorAll('details.panel')].find(x => x.querySelector('summary span')?.textContent === 'Drip').open = true; await rested(50); return 1""")

        # Typing 0.05 passes 0, which means "off": the setting has to stay on, and only its checkbox switches it off.
        typed = page.js("""ch.put('drip', true); core.refresh(); await rested(100); const r = [...document.querySelectorAll('.row')].find(r => r.offsetParent && r.querySelector('label')?.textContent === 'Dissolves by'), i = r.querySelector('input[type=number]'), c = r.querySelector('input[type=checkbox]'), out = [];
            i.focus(); for (const t of ['0', '0.0', '0.05']) { i.value = t; i.dispatchEvent(new Event('input')); await rested(60); out.push(c.checked && !i.disabled && document.activeElement === i); }
            i.value = '0'; i.dispatchEvent(new Event('input')); i.blur(); await rested(60); out.push(c.checked); i.value = '0.05'; i.dispatchEvent(new Event('input')); await rested(60);
            c.click(); await rested(60); out.push(ch.get('drip_dissolve'), c.checked); c.click(); await rested(60); out.push(ch.get('drip_dissolve'), c.checked); return out""")
        need(typed == [True, True, True, True, "0", False, "0.05", True], f"typing switches the setting: {typed}")

        if page.js("return so.solidProblem()"):
            return "no painting: this browser has no WebGL 2"
        page.js("[...[...document.querySelectorAll('details.panel')].find(x => x.querySelector('summary span')?.textContent === 'Drip').querySelectorAll('button')].find(b => b.textContent === 'Paint weights…').click(); return 1")
        page.wait(lambda: page.js("return p.painting() && !!so.surfaceOf(v.fractalVolume()).mesh"), 30, "the surface doesn't come")
        page.js("v.look(90, 0); p.Brush.mirror = [false, false, false]; await rested(200); return 1")
        x, y = page.js("const r = document.getElementById('view').getBoundingClientRect(); return [r.x + r.width / 2, r.y + r.height / 2]")

        def mouse(kind, a, b, button="left", mod=0, held=True):
            page.call("Input.dispatchMouseEvent", type=kind, x=a, y=b, button=button if held else "none", buttons=0 if not held or kind == "mouseReleased" else {"left": 1, "right": 2}[button], clickCount=int(kind != "mouseMoved"), modifiers=mod)

        def drag(a, b, **more):
            mouse("mouseMoved", *a, held=False)
            mouse("mousePressed", *a, **more)
            for i in range(1, 9):
                mouse("mouseMoved", a[0] + (b[0] - a[0]) * i / 8, a[1] + (b[1] - a[1]) * i / 8, **more)
                page.js("await rested(10)")
            mouse("mouseReleased", *b, **more)
            page.js("await rested(80)")

        total = lambda: page.js("return sum()")
        drag((x - 90, y), (x - 40, y))
        one = total()
        need(one > 50 and page.js("return ch.get('drip_weights')") == "Drip", f"nothing was painted, or the drips don't use it: {one}")
        side = page.js("const g = p.activeGroup(), a = w.valuesOf(g), n = g.n; let l = 0; for (let i = 0; i < a.length; i++) if (g.lo[0] + Math.floor(i / (n[1] * n[2])) * g.cell > 0.1) l += a[i]; return l")
        need(side == 0, f"it painted on the other side: {side}")
        drag((x - 90, y), (x - 40, y), mod=2)
        less = total()
        need(less < 0.8 * one, f"Ctrl doesn't take weights away: {one}, {less}")
        page.js("core.undo(); await rested(100); core.undo(); await rested(100)")
        need(total() == 0, "undo doesn't take the strokes back")
        page.js("core.redo(); await rested(100); p.Brush.mirror[0] = true; p.Brush.tool = 'blur'; await rested(50)")
        need(abs(total() - one) < 0.01, "redo doesn't bring the stroke back")
        before = page.js("return [...v.View.angles]")
        drag((30, y + 200), (120, y + 200))
        need(page.js("return v.View.angles[2]") != before[2] and abs(total() - one) < 0.01, "dragging beside the fractal doesn't turn the view")
        got = page.js("""const out = {}; for (const [b, k] of [['Clear', 'none'], ['Fill', 'all'], ['Invert', 'inverted'], ['Fill by this', 'height']]) { press(b === 'Fill' ? 'Fill' : b); await rested(80); if (b === 'Fill') { [...document.querySelectorAll('button')].find(x => x.offsetParent && x.textContent === 'Fill').click(); await rested(80); } out[k] = sum(); }
            const names = () => w.weightGroups().map(g => g.name), field = [...document.querySelectorAll('.row')].find(r => r.offsetParent && r.querySelector('label')?.textContent === 'Name').querySelector('input'); field.value = 'Top = 1'; field.dispatchEvent(new Event('change')); await rested(80);
            out.renamed = [names(), ch.get('drip_weights')]; out.same = (() => { const g = p.activeGroup(), a = w.valuesOf(g); return g.layers.every((l, x) => w.layerText(a, g.n, x) === l); })();
            press('Done'); await rested(100); out.after = [p.painting(), v.View.show, document.getElementById('side_title').textContent]; return out""")
        need(got["none"] == 0 and got["all"] > 1000 and got["inverted"] < 0.02 * got["all"] and got["height"] > 100 and got["renamed"] == [["Top = 1"], "Top = 1"] and got["same"] and got["after"] == [False, "image", "Bake"], str(got))

        # The right-click menu: it opens on a click, not after a drag, and shows the fractal in another way.
        items = "return [...document.querySelectorAll('.menu button')].map(b => b.innerText.trim().split('\\n')[0])"
        drag((x, y), (x + 60, y + 10), button="right")
        need(page.js(items) == [], "a drag opens the menu")
        for kind in ("mouseMoved", "mousePressed", "mouseReleased"):
            mouse(kind, x, y, button="right", held=kind != "mouseMoved")
        have = page.js("await rested(100); " + items)
        need(all(any(h.startswith(n) for h in have) for n in ("Information", "Edit the material", "Paint weights", "Image", "Solid", "Wireframe", "Weights")), str(have))
        after = page.js("""const go = t => [...document.querySelectorAll('.menu button')].find(b => b.innerText.includes(t)).click(); go('Wireframe'); await rested(200); const out = [v.View.show, document.getElementById('pic').classList.contains('hidden')];
            core.emit('view-menu', { x: 300, y: 300, id: 'fractal' }); go('Information'); for (let i = 0; i < 300 && !document.querySelector('dialog[open] .primary'); i++) await rested(50); out.push(document.querySelector('dialog[open]')?.innerText.includes('Resolution')); document.querySelector('dialog[open] .primary').click(); await rested(50);
            core.emit('view-menu', { x: 300, y: 300, id: 'fractal' }); go('Edit the material'); await rested(300); out.push(core.S.page, v.View.show, !document.getElementById('nodes').classList.contains('hidden')); return out""")
        need(after == ["wire", True, True, "shading", "image", True], str(after))
        need(not page.errors, "\n".join(map(str, page.errors))[:800])
    finally:
        if page:
            page.close()
        s.close()


def check_maya_tools():
    """The script for Maya and the add-on for Blender are complete and work."""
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
    """No file names a person or a folder of this computer."""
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
    """Runs all checks, or those whose names contain the given words, up to four at a time."""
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
        # Small computers draw every page on the processor, and can't keep up with many at once.
        with concurrent.futures.ThreadPoolExecutor(min(4, max(2, (os.cpu_count() or 4) // 2))) as pool:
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
