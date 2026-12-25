"""Talks to QuasiVol Studio, so a kernel only has to contain the maths.

A kernel file ends with:

    from quasivol_kernel import run
    run(iterate)

`iterate(p, x, y, z)` gets the settings and three arrays of points. It returns four
arrays: the step at which each point escaped (-1 if it never did), its distance from
the origin at that step, the running derivative, and the orbit trap value.
See docs/KERNELS.md.
"""

import os
import struct
import sys

# The answers go through a copy of standard output. The usual one now leads to the
# messages, so a print() anywhere in a formula can't get between the numbers.
_sink = os.fdopen(os.dup(1), "wb")
os.dup2(2, 1)

try:
    import numpy as np
except ImportError:
    # Answer the engine's first message, so that the app can show what is wrong.
    text = "error=Python kernels need NumPy. Install it with: %s -m pip install numpy\n" % sys.executable
    _sink.write(struct.pack("<I", len(text.encode())) + text.encode())
    _sink.flush()
    sys.exit(1)


class Settings(dict):
    """The fractal's settings: p.power, p.iterations, p.max_steps, p.bailout, ...

    What the file declares with "input:" is here too, by the name it was given.
    """

    def __getattr__(self, name):
        if name in self:
            return self[name]
        raise AttributeError("There is no input called %s. Declare it in a comment: # input: float %s = 1" % (name, name))


def _read(f, n):
    data = f.read(n)
    if len(data) != n:
        raise EOFError
    return data


def _parse(text):
    """Reads the settings the app sends as lines of name=value."""
    p = Settings()
    for line in text.splitlines():
        key, _, value = line.partition("=")
        try:
            p[key] = float(value)
        except ValueError:
            p[key] = value
    p["max_steps"] = int(p.get("max_steps", 12))
    return p


def trap_value(p, x, y, z, r2):
    """Distance that the orbit trap measures at this step. Works on arrays and numbers."""
    if p.trap == "x":
        return abs(x)
    if p.trap == "y":
        return abs(y)
    if p.trap == "z":
        return abs(z)
    r = r2 ** 0.5
    return abs(r - p.trap_radius) if p.trap == "sphere" else r


def run(iterate, name="kernel", degree=None, check=None):
    """Answers the engine's requests until it closes the connection.

    degree: how fast orbits grow (2 for z^2). Leave it out to use the Power setting.
    check:  optional function; return a message to refuse settings the kernel can't do.
    """
    source, sink = sys.stdin.buffer, _sink
    p = Settings()
    np.seterr(all="ignore")
    try:
        while True:
            kind = _read(source, 1)
            n = struct.unpack("<I", _read(source, 4))[0]
            if kind == b"S":
                p = _parse(_read(source, n).decode())
                problem = check(p) if check else None
                reply = "error=%s\n" % problem if problem else "ok=1\nname=%s\n" % name
                if degree is not None:
                    reply += "degree=%r\n" % float(degree)
                reply = reply.encode()
                sink.write(struct.pack("<I", len(reply)) + reply)
            elif kind == b"E":
                points = np.frombuffer(_read(source, n * 24), "<f8").reshape(3, n)
                result = iterate(p, points[0], points[1], points[2])
                if not isinstance(result, (tuple, list, np.ndarray)) or len(result) != 4 or any(np.shape(a) != (n,) for a in result):
                    raise ValueError("iterate() has to return four arrays with a number for every point: step, radius, derivative, trap")
                sink.write(np.stack([np.asarray(a, "<f8") for a in result]).tobytes())
            else:
                break
            sink.flush()
    except (EOFError, BrokenPipeError, KeyboardInterrupt):
        pass


def from_distance(p, distance, trap):
    """For formulas that know how far a point is from their lines, such as folded patterns.

    distance: 0 or less is inside. trap: colours, or the height of a relief, from 0 to 1.
    """
    inside = distance <= 0
    radius = p.bailout * np.e  # just far enough out that the app works out this distance again
    return np.where(inside, -1.0, 0.0), np.full(len(distance), radius), radius / 2 / np.maximum(distance, 1e-12), trap


def escape_time(p, x, y, z, step):
    """The usual loop. `step(x, y, z, dr, cx, cy, cz)` returns the next x, y, z, dr.

    Points that escape are taken out of the arrays, so the work shrinks as it goes.
    """
    n, mix = len(x), p.julia_mix
    at = np.full(n, -1.0)
    radius, derivative, trap = np.zeros(n), np.ones(n), np.zeros(n)
    cx, cy, cz = (1 - mix) * x + mix * p.julia_x, (1 - mix) * y + mix * p.julia_y, (1 - mix) * z + mix * p.julia_z
    index, dr, near = np.arange(n), np.ones(n), np.full(n, np.inf)
    for i in range(p.max_steps + 1):
        r2 = x * x + y * y + z * z
        near = np.minimum(near, trap_value(p, x, y, z, r2))
        out = r2 > p.bailout * p.bailout
        if i == p.max_steps:
            out[:] = True
        if out.any():
            k = index[out]
            escaped = r2[out] > p.bailout * p.bailout
            at[k] = np.where(escaped, i, -1)
            radius[k], derivative[k], trap[k] = np.sqrt(r2[out]), dr[out], near[out]
            keep = ~out
            x, y, z, dr, near, index = x[keep], y[keep], z[keep], dr[keep], near[keep], index[keep]
            cx, cy, cz = cx[keep], cy[keep], cz[keep]
            if not len(index):
                break
        x, y, z, dr = step(x, y, z, dr, cx, cy, cz)
    return at, radius, derivative, trap
