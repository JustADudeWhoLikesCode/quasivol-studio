"""Quaternion Julia set z*z + c, cut through the fourth dimension. Uses Julia x, y, z as c; Power is ignored."""

# The next lines become settings in the app, with the type, first value and range given here.
# input: float slice = 0 [-1, 1] Where the four-dimensional shape is cut. Animate it to travel through the shape.
# input: float fourth = 0 [-1, 1] The fourth number of the Julia set.

# suggested: iterations=9, julia_x=-0.2, julia_y=0.6, julia_z=0.2

from quasivol_kernel import np, run, trap_value


def iterate(p, x, y, z):
    """Called by the app for many points at once: how each one's orbit runs."""
    n, w = len(x), np.full(len(x), p.slice)
    at, radius, derivative = np.full(n, -1.0), np.zeros(n), np.ones(n)
    near, dr, live = np.full(n, np.inf), np.ones(n), np.ones(n, bool)
    x, y, z = x.copy(), y.copy(), z.copy()
    for i in range(p.max_steps + 1):
        r2 = x * x + y * y + z * z + w * w
        near = np.where(live, np.minimum(near, trap_value(p, x, y, z, r2)), near)
        out = live & (r2 > p.bailout * p.bailout)
        at[out], radius[out], derivative[out] = i, np.sqrt(r2[out]), dr[out]
        live &= ~out
        if i == p.max_steps or not live.any():
            break
        dr = np.where(live, np.minimum(2 * np.sqrt(r2) * dr, 1e300), dr)
        # (x + yi + zj + wk) squared, plus c
        nx = x * x - y * y - z * z - w * w + p.julia_x
        ny, nz, nw = 2 * x * y + p.julia_y, 2 * x * z + p.julia_z, 2 * x * w + p.fourth
        x, y, z, w = (np.where(live, a, b) for a, b in ((nx, x), (ny, y), (nz, z), (nw, w)))
    return at, radius, derivative, near


run(iterate, "Quaternion Julia set", degree=2)
