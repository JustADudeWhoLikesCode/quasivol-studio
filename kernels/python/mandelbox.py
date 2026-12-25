"""The Mandelbox: space is folded like paper, turned inside out at a ball, and made larger, again and again.

The lines below that begin with "input:" become settings in the app, with the type, first value and
range given here. Each can be changed there, and get keyframes, without touching this file.
"""

# input: float scale = -2.2 [-3, 3] How much larger every step is. Negative values turn the shape inside out.
# input: float fold = 1 [0.2, 2] Where space is folded back.
# input: float inner = 0.3 [0.01, 1.5] Points nearer to the middle than this are all pushed out equally.
# input: float outer = 1 [0.1, 2] The size of the ball at which space is turned inside out.
# input: vector shift = 0, 0, 0 [-1, 1] Moves the shape a little at every step, which bends it.
# input: choice folding = box [box, box without corners, none] How space is folded.

# suggested: iterations=10, power=2

from quasivol_kernel import np, from_distance, run


def iterate(p, x, y, z):
    """Called by the app for many points at once: how each one's orbit runs."""
    grows = abs(p.scale)
    size = (2 if p.scale < 0 else 2 * (grows + 1) / (grows - 1) if grows > 1.2 else 12) * p.fold / 1.2  # so that it fits
    v = np.stack([x, y, z]) * size
    c = v + np.array([[p.shift_x], [p.shift_y], [p.shift_z]])
    inner, outer = p.inner**2, max(p.outer, p.inner) ** 2
    n = len(x)
    grown, near, distance = np.ones(n), np.full(n, 1e30), np.zeros(n)
    at = np.arange(n)  # the points that are still on their way
    r2 = np.zeros(n)
    for _ in range(p.max_steps):
        # ---- the formula: change this part
        if p.folding < 2:
            folded = np.clip(v, -p.fold, p.fold) * 2 - v
            v = folded if p.folding == 0 else np.where((abs(v) > p.fold).sum(0) < 3, folded, v)
        r2 = (v * v).sum(0)
        near[at] = np.minimum(near[at], r2)
        k = p.scale * np.where(r2 < inner, outer / inner, np.where(r2 < outer, outer / np.maximum(r2, 1e-30), 1))
        v = v * k + c
        grown = grown * abs(k) + 1
        r2 = (v * v).sum(0)
        out = r2 > 1e6
        if out.any():
            distance[at[out]] = np.sqrt(r2[out]) / grown[out] / size
            v, c, grown, r2, at = v[:, ~out], c[:, ~out], grown[~out], r2[~out], at[~out]
            if not len(at):
                break
    late = r2 > 100 * size * size
    if len(at):
        distance[at[late]] = np.sqrt(r2[late]) / grown[late] / size
    return from_distance(p, distance, np.minimum(np.sqrt(near), 1))


run(iterate, "Mandelbox", degree=2)
