"""Circles inside circles, a flat fractal for the relief on a mesh.

With Fractalize a mesh, a formula is asked in the plane z = 0, and its lines become the relief.
Every step folds the plane into one square and turns it inside out at a circle. Power sets how
strongly: try 2 to 3. The trap can be used as the height too (Height follows: The color pattern).
"""

# input: float line_width = 0.004 [0, 0.05] How wide the lines are.

# suggested: power=2.4, iterations=9

from quasivol_kernel import np, from_distance, run


def iterate(p, x, y, z):
    """Called by the app for many points at once: how far each is from a circle."""
    size, near = np.ones(len(x)), np.full(len(x), 1e30)
    for _ in range(p.max_steps):
        # ---- the formula: change this part
        x, y = x - 2 * np.round(x / 2), y - 2 * np.round(y / 2)
        r2 = np.maximum(x * x + y * y, 1e-9)
        k = p.power / 2 / r2
        x, y, size = x * k, y * k, size * k
        near = np.minimum(near, r2)
    line = np.minimum(abs(x), abs(y)) / size / 2
    plate = np.maximum(line, abs(z) - 0.1)  # without a mesh it is a plate
    return from_distance(p, plate - p.line_width, np.minimum(np.sqrt(near), 1))


run(iterate, "Circles in circles (flat)", degree=2)
