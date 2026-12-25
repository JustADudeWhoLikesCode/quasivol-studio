# Your own formulas

A *kernel* is a small program with the formula of a fractal. It gets points and answers, for each one, when it escapes.
QuasiVol Studio does the rest: it finds the empty parts, softens the edge, makes the grids and writes the file.
Kernels can be written in **Python**, **C++** or **Lean 4**.

> A kernel is a program that runs with your permissions. Only use kernels of people you trust. QuasiVol Studio asks before
> it runs one for the first time, and again when the file has changed.
> A project or `.config` file can't choose the program that runs a formula: that comes from your own settings.

## Begin

Choose **File > Run custom programming**. On the [Code page](GUIDE.md#the-code-page), press **New…**, pick a language and an
included formula to start from, and press **▶ Run**. You can also import a file, or write it in an editor of your own: the
app reads it again when you come back. The included formulas are in `kernels/`:

| File | What it is |
| --- | --- |
| `python/mandelbulb.py`, `cpp/mandelbulb.cpp`, `lean/Mandelbulb.lean` | the built-in formula, to start from |
| `python/mandelbox.py`, `cpp/mandelbox.cpp` | a folded box with [inputs](#inputs) of its own |
| `python/burning_ship.py` | the Mandelbulb with every coordinate folded to positive |
| `python/quaternion_julia.py` | Julia sets of `z² + c` with quaternions |
| `python/circles_2d.py`, `cpp/circles_2d.cpp`, `lean/Circles2D.lean` | a flat one for the relief on a mesh: circles that touch, with smaller ones between them |

You can also use a file without the Code page: on the **Fractal** page, choose **Source > Fractal from > A code file**. *Autoupdate* there runs your
file again whenever it changes; it is off at first.

Python needs NumPy. C++ and Lean are compiled the first time and kept, so later bakes start at once. If a tool isn't found,
set its path under **Edit > Settings > Programs**.

A line such as `suggested: power=2, iterations=9` in a comment gives values that suit the formula. They are set when it is first used.
`print` and `std::cout` are safe: what they write is shown below the code.

**On a mesh.** Under *Fractalize a mesh*, choose **Relief > Your formula or code**. Your formula is then a flat one: it is asked at `z = 0`,
and what it answers becomes the height of the relief. Formulas that iterate need nothing special. One that knows its distance, such as
`circles_2d`, answers with `from_distance` (Python) or `fromDistance` (C++; in Lean copy it from `Circles2D.lean`), which gives the cleanest slopes. With
*Height follows > The color pattern* the orbit trap is the height, so a program can also calculate it directly.

**Speed.** The built-in formula is by far the fastest. As an example, 256 voxels on an Apple M4 take 0.1 seconds built in,
0.6 as a C++ kernel and 3 in Python. Use a small resolution while you try things.

## Inputs

A formula can ask for values. Write one line for each in a comment, and it becomes a setting on the Fractal page, with a slider and
keyframes. It works like the input node of Blender's geometry nodes, and the file itself stays as it is when you change a value.

```python
# input: float scale = 2 [1, 3] How much larger every step is.
# input: int folds = 3 [1, 8] How often it is folded.
# input: bool mirror = true Whether both sides are the same.
# input: vector shift = 0, 0, 0 [-1, 1] Moves the shape a little at every step.
# input: choice folding = box [box, ball, none] How space is folded.
```

That is: the type, a name, `=` the first value, `[smallest, largest]` or the choices, and what it does. C++ uses `//` for comments, and Lean `--`.

| Type | Python | C++ | Lean |
| --- | --- | --- | --- |
| `float`, `int`, `bool` | `p.scale` | `p["scale"]` | `s.input "scale"` |
| `vector` | `p.shift_x`, `p.shift_y`, `p.shift_z` | `p["shift_x"]` … | `s.input "shift_x"` … |
| `choice` | `p.folding` is 0 for the first, 1 for the second … | `p["folding"]` | `s.input "folding"` |

An `angle` is a `float` that is set in degrees and arrives in radians. All of them arrive as numbers. In C++, look a value up once per frame instead of once per point: `cpp/mandelbox.cpp` shows how.

## Python

```python
from quasivol_kernel import np, escape_time, run

def iterate(p, x, y, z):
    def step(x, y, z, dr, cx, cy, cz):        # arrays: one step of the formula for all points
        ...
        return x, y, z, dr
    return escape_time(p, x, y, z, step)      # the usual loop

run(iterate, "My formula")
```

`run(iterate, name, degree=2)` tells the engine that orbits grow like `z²` whatever *Power* says. With `check=function` a
kernel can refuse settings: return a message, or `None`.

## C++

```cpp
#include "quasivol_kernel.h"
using namespace quasivol;

static Orbit iterate(const Settings& p, double x, double y, double z) {
  Orbit o;            // step, radius, derivative, trap
  ...
  return o;           // step stays -1 if the point never escapes
}
int main() { return run("My formula", iterate); }      // a third argument sets the degree
```

## Lean

Copy `kernels/lean/Mandelbulb.lean` and change `next`, which is one step of the formula and of its derivative. The function
`follow` counts down its steps, so Lean itself checks that it always ends.

Give numbers with an exponent, such as `1e300`, a name outside the formula (`def huge : Float := 1e300`). Written inside it,
Lean works them out again at every step, which can make a bake hundreds of times slower.

## What a kernel gets and gives

| Setting | |
| --- | --- |
| `power`, `bailout` | as in the window |
| `iterations`, `max_steps` | the detail, and the whole number of steps to do at most |
| `theta_phase`, `phi_phase` | in radians |
| `julia_mix`, `julia_x`, `julia_y`, `julia_z` | 0 = Mandelbrot kind, 1 = Julia kind: `c = (1 - mix) * point + mix * julia` |
| `formula` | `standard` or `latitude` |
| `trap`, `trap_radius` | `origin`, `x`, `y`, `z` or `sphere` |

For every point it returns:

| | |
| --- | --- |
| step | the step at which the point was outside the bailout radius; `-1` if it never was |
| radius | its distance from the origin at that step |
| derivative | the running derivative, starting at 1. It gives the distance to the surface, so it matters for the edge and the halo |
| trap | the smallest distance to the orbit trap |

If you can't work out the derivative, return a value that is too *large* rather than too small: the engine skips space that
it believes to be empty, and a small one can cut holes. Lowering **Skip empty space by** (Bake page, Advanced) makes it more careful.

## The messages

Only needed for a language without a helper. The kernel reads from standard input and writes to standard output, in little
endian byte order, until the input ends. Anything for the log goes to standard error.

| Message | Contents | Answer |
| --- | --- | --- |
| `S`, 32-bit length, text | one `key=value` per line | 32-bit length, text: `ok=1`, `name=…`, optional `degree=…`; or `error=…` |
| `E`, 32-bit count n | n x, n y, n z as 64-bit floats | n steps, n radii, n derivatives, n traps as 64-bit floats |

One copy of the kernel runs per thread. The same points must always give the same answers.
