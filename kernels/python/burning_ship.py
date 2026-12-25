"""A "burning ship" bulb: the Mandelbulb with every coordinate folded to positive first.

An example of your own formula. Try power 2 or 8, and 6 to 10 iterations.
"""

# The next lines become settings in the app, with the type and first value given here.
# input: bool fold_x = true Folds the left half onto the right one at every step.
# input: bool fold_y = true Folds the front half onto the back one at every step.
# input: bool fold_z = true Folds the lower half onto the upper one at every step.

# suggested: power=8, iterations=8

from quasivol_kernel import np, escape_time, run


def iterate(p, x, y, z):
    """Called by the app for many points at once: how each one's orbit runs."""
    power, growth = p.power, 1 - p.julia_mix

    def step(x, y, z, dr, cx, cy, cz):
        x, y, z = abs(x) if p.fold_x else x, abs(y) if p.fold_y else y, abs(z) if p.fold_z else z
        r = np.sqrt(x * x + y * y + z * z)
        theta = np.arctan2(np.sqrt(x * x + y * y), z) * power + p.theta_phase
        phi = np.arctan2(y, x) * power + p.phi_phase
        dr = np.minimum(power * r ** (power - 1) * dr + growth, 1e300)
        s = r**power
        return s * np.sin(theta) * np.cos(phi) + cx, s * np.sin(theta) * np.sin(phi) + cy, s * np.cos(theta) + cz, dr

    return escape_time(p, x, y, z, step)


run(iterate, "Burning ship bulb")
