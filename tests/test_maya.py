"""Tests of the Maya tools without Maya: the .ma reader, the matrices, and the importer with a stand-in for maya.cmds."""

import json
import math
import os
import random
import runpy
import subprocess
import sys
import tempfile
import types
import unittest

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "integrations", "maya"))


class FakeMaya(types.ModuleType):
    """Remembers what the importer makes. Attribute values are checked for the right shape."""

    def __init__(self):
        super().__init__("maya.cmds")
        self.nodes, self.values, self.keys, self.links, self.warnings, self.expressions = {}, {}, [], [], [], []

    def _new(self, kind, name, parent=None):
        base, i = name, 1
        while name in self.nodes:
            name, i = base + str(i), i + 1
        self.nodes[name] = (kind, parent)
        return name

    def about(self, **k): return True
    def pluginInfo(self, *a, **k): return False
    def loadPlugin(self, *a): pass
    def upAxis(self, **k): return "y"

    def currentUnit(self, query=False, time=None, updateAnimation=True):
        if query:
            return self.values.get("unit", "film")
        if time not in ("film", "ntsc", "pal", "23.976fps", "29.97fps", "59.94fps"):
            raise RuntimeError(time)
        self.values["unit"] = time

    def group(self, empty, name): return self._new("transform", name)
    def createNode(self, kind, name, parent=None): return self._new(kind, name, parent)
    def shadingNode(self, kind, asShader, name): return self._new(kind, name)
    def attributeQuery(self, name, node, exists): return True
    def connectAttr(self, a, b, force=False): self.links.append((a, b))
    def expression(self, **k): self.expressions.append(k["string"])
    def warning(self, t): self.warnings.append(t)
    def select(self, *a): pass
    def playbackOptions(self, **k): self.values["range"] = (k["minTime"], k["maxTime"])

    def sets(self, *a, **k):
        return self._new("shadingEngine", k["name"]) if "empty" in k else self.links.append((a[0], k["forceElement"]))

    def setAttr(self, attr, *v, **k):
        assert attr.split(".")[0] in self.nodes or attr.startswith("default"), attr
        assert len(v) == (3 if k.get("type") == "double3" else 1), (attr, v)
        self.values[attr] = v if len(v) > 1 else v[0]

    def setKeyframe(self, node, attribute, time, value, inTangentType, outTangentType):
        assert node in self.nodes and inTangentType in ("linear", "auto") and outTangentType in ("linear", "auto", "step")
        self.keys.append((node, attribute, time, value))


import quasivol_maya as q  # noqa: E402


def read(text, *more):
    """Runs the cube reader on a text and returns what it found."""
    with tempfile.TemporaryDirectory() as d:
        file, out = os.path.join(d, "a.ma"), os.path.join(d, "o.txt")
        with open(file, "w") as f:
            f.write(text)
        subprocess.run([sys.executable, os.path.join(ROOT, "integrations/maya/read_cube_ma.py"), file, "--result-file", out, *more], check=True)
        with open(out) as f:
            line = f.read()
    if line.startswith("error: "):
        raise RuntimeError(line[7:].strip())
    return json.loads(line.split(" ", 1)[1])


HEAD = '//Maya ASCII 2024 scene\ncurrentUnit -l centimeter -a degree -t pal;\n'
CUBE = 'createNode mesh -n "S" -p "%s";\ncreateNode polyCube -n "P";\n\tsetAttr ".w" 2;setAttr ".h" 2;setAttr ".d" 2;\nconnectAttr "P.out" "S.i";\n'


class Maya(unittest.TestCase):
    """Runs the Maya tools against a stand-in for Maya's commands."""
    def near(self, a, b, eps=1e-4):
        self.assertTrue(all(abs(x - y) < eps for x, y in zip(a, b)), (a, b))

    def test_decompose(self):
        rnd = random.Random(1)
        for i in range(300):
            r = [rnd.uniform(-180, 180), rnd.uniform(-89, 89) if i % 3 else 90, rnd.uniform(-180, 180)]
            s = [rnd.uniform(0.2, 3) for _ in range(3)]
            import read_cube  # the reader's own turn(), loaded below
            m = q.multiply(read_cube.turn(r, "xyz"), q.matrix([[s[0], 0, 0], [0, s[1], 0], [0, 0, s[2]]]))
            _, angles, scale = q.decompose(m)
            again = q.multiply(read_cube.turn(angles, "xyz"), q.matrix([[scale[0], 0, 0], [0, scale[1], 0], [0, 0, scale[2]]]))
            for x, y in zip(m, again):
                self.near(x, y, 1e-9)

    def test_example(self):
        with open(os.path.join(ROOT, "examples", "cube.ma")) as f:
            p = read(f.read())["placement"]
        self.assertEqual((len(p["keys"]), p["fps"]), (48, 24))
        self.near(p["keys"][0]["location"], [-1, 0, 0.5])
        self.near(p["keys"][-1]["rotation"], [0, 0, 90])

    def test_parents_pivots_and_size(self):
        t = HEAD + ('createNode transform -n "G";\n\tsetAttr ".t" -type "double3" 1 2 3 ;\n\tsetAttr ".r" -type "double3" 0 90 0 ;\n'
                    'createNode transform -n "C" -p "G";\n\tsetAttr ".tx" 1;\n\tsetAttr ".rp" -type "double3" 1 0 0 ;\n\tsetAttr ".s" -type "double3" 1 2 3 ;\n') + CUBE % "C"
        p = read(t)["placement"]
        # Y up (1, 2, 3) + turned (1, 0, 0) = (1, 2, 2), which is (1, -2, 2) with Z up; the height is Z there.
        self.near(p["location"], [1, -2, 2])
        self.near(p["scale"], [1, 3, 2])
        self.assertEqual(p["fps"], 25)
        self.assertNotIn("keys", p)
        self.near(read(t, "--up", "z")["placement"]["location"], [1, 2, 2])

    def test_problems(self):
        with self.assertRaisesRegex(RuntimeError, "no polygon cube"):
            read(HEAD + 'createNode transform -n "A; \\" b";\n// a comment; with a "quote\n')
        with self.assertRaisesRegex(RuntimeError, "isn't a Maya ASCII"):
            read("hello")
        with self.assertRaisesRegex(RuntimeError, "named X"):
            read(HEAD + 'createNode transform -n "C";\n' + CUBE % "C", "--object", "X")

    def test_import(self):
        with open(os.path.join(ROOT, "tests", "scene.json")) as f:
            scene = json.load(f)
        with tempfile.TemporaryDirectory() as d:
            for n in (1, 2, 3):
                open(os.path.join(d, "bulb_%04d.vdb" % n), "w").close()
            scene["volumes"][0]["path"] = d
            scene["volumes"][0]["keys"] = [{"frame": f, "transform": {"position": [f, 0, 0], "rotation": [0, 0, 0], "scale": [1, 1, 1]}, "value": 0} for f in (1, 3)]
            q.cmds = fake = FakeMaya()
            top = q.import_scene(scene)
            self.assertEqual(fake.values[top + ".rotateX"], -90)
            shape = next(n for n, (k, _) in fake.nodes.items() if k == "aiVolume")
            self.assertEqual(fake.values[shape + ".filename"], os.path.join(d, "bulb_####.vdb"))
            self.assertEqual([k[2:] for k in fake.keys if k[1] == "translateX"], [(1, 1), (3, 3)])
            shader = next(n for n, (k, _) in fake.nodes.items() if k == "aiStandardVolume")
            self.assertEqual((fake.values[shader + ".density"], fake.values[shader + ".densityChannel"]), (20, "density"))

    def test_lightning(self):
        with open(os.path.join(ROOT, "tests", "scene.json")) as f:
            scene = json.load(f)
        scene["volumes"][0].update(id="fractal", path="/a/bulb.vdb")
        for baked in (True, False):
            q.cmds = fake = FakeMaya()
            q.import_scene(dict(scene, lightning={"baked": baked, "settings": {"lightning": "on", "lightning3": True}}))
            shaders = [n for n, (k, _) in fake.nodes.items() if k == "aiStandardVolume"]
            self.assertEqual(len(shaders), 3 if baked else 1)
        q.cmds = fake = FakeMaya()
        q.import_scene(dict(scene, lightning={"baked": True, "settings": {"lightning2": True, "lightning2_color": "0 0.5 1"}}))
        shader = [n for n, (k, _) in fake.nodes.items() if k == "aiStandardVolume"][1]
        self.assertEqual([fake.values[shader + "." + k] for k in ("emissionChannel", "emissionMode", "density")], ["lightning2", 1, 0.0])
        # Drops are made of the fractal's stuff, smoke has its own, and what isn't baked is told.
        q.cmds = fake = FakeMaya()
        q.import_scene(dict(scene, lightning={"baked": q.baked_effects('[[["drip","on"],["drip_size","1"],["smoke2","on"]],0]'), "settings": {"drip": True, "smoke2": "on", "smoke2_color": "0.1 0.2 0.3", "lightning": True}}))
        own, drip, smoke = [n for n, (k, _) in fake.nodes.items() if k == "aiStandardVolume"]
        self.assertEqual([fake.values[n + ".densityChannel"] for n in (own, drip, smoke)], ["density", "drip", "smoke2"])
        self.assertEqual((fake.values[drip + ".density"], fake.values[smoke + ".density"], list(fake.values[smoke + ".scatterColor"])), (fake.values[own + ".density"], 10.0, [0.1, 0.2, 0.3]))

    def test_frame_rate(self):
        for fps, unit, said in ((24, None, None), (30, "ntsc", "now 30"), (23.976, "23.976fps", "now 23.976"), (17.5, None, "keeps")):
            q.cmds = fake = FakeMaya()
            note = q.set_frame_rate(fps)
            self.assertEqual(fake.values.get("unit"), unit)
            self.assertTrue(note is None if said is None else said in note, note)


def load_reader():
    """read_cube_ma.py as a module, without running it."""
    with open(os.path.join(ROOT, "integrations/maya/read_cube_ma.py"), encoding="utf-8") as f:
        text = f.read().replace("\n\nmain()\n", "\n")
    m = types.ModuleType("read_cube")
    m.__file__ = os.path.join(ROOT, "integrations/maya/read_cube_ma.py")
    exec(compile(text, m.__file__, "exec"), m.__dict__)
    sys.modules["read_cube"] = m


load_reader()
if __name__ == "__main__" and len(sys.argv) > 1 and sys.argv[1].endswith(".py"):
    # Runs a script saved by the app, with the stand-in for Maya.
    fake, maya = FakeMaya(), types.ModuleType("maya")
    maya.cmds = sys.modules["maya.cmds"] = fake
    sys.modules["maya"] = maya
    runpy.run_path(sys.argv[1], run_name="__main__")
    print("nodes: " + ", ".join(sorted(k for k, _ in fake.nodes.values())))
    assert "aiVolume" in [k for k, _ in fake.nodes.values()]
elif __name__ == "__main__":
    unittest.main()
