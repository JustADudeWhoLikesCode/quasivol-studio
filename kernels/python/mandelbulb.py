"""The Mandelbulb and its Julia sets in Python. Gives the same volume as the built-in C++."""

import math

from quasivol_kernel import np, escape_time, run


def iterate(p, x, y, z):
    """Called by the app for many points at once: how each one's orbit runs."""
    power, growth = p.power, 1 - p.julia_mix
    turn_theta, turn_phi = np.exp(1j * p.theta_phase), np.exp(1j * p.phi_phase)
    n = int(power) if power == int(power) and power < 100 else power
    standard = p.formula == "standard"

    def step(x, y, z, dr, cx, cy, cz):
        rho = np.sqrt(x * x + y * y)
        r = np.sqrt(rho * rho + z * z)
        # Two complex numbers hold the two angles, so their powers multiply the angles.
        polar = (z + 1j * rho if standard else rho + 1j * z) ** n * turn_theta
        around = np.where(rho > 0, (x + 1j * y) / np.where(rho > 0, rho, 1), 1) ** n * turn_phi
        dr = np.minimum(power * r ** (power - 1) * dr + growth, 1e300)
        flat, up = (polar.imag, polar.real) if standard else (polar.real, polar.imag)
        return flat * around.real + cx, flat * around.imag + cy, up + cz, dr

    return escape_time(p, x, y, z, step)


run(iterate, "Mandelbulb (Python)")
