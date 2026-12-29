// The table of all bake settings with their limits and help texts, and the reader for settings
// files and command lines.
#include "params.h"

#include "../platform/posix.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string_view>
#include <mutex>
#include <sstream>
#include <utility>

#include "common.h"

namespace mb {

const char* gridName(GridKind k) {
  switch (k) {
    case GRID_DENSITY: return "density";
    case GRID_TRAP: return "trap";
    case GRID_ITERATION: return "iteration";
    case GRID_GLOW: return "glow";
    case GRID_LIGHTNING: return "lightning";
    case GRID_DRIP: return "drip";
    case GRID_SMOKE: return "smoke";
    default: return "?";
  }
}

bool FrameParams::hasGrid(GridKind k) const {
  return std::find(grids.begin(), grids.end(), k) != grids.end();
}

const char* interpName(Interp i) {
  switch (i) {
    case Interp::Constant: return "constant";
    case Interp::Linear: return "linear";
    case Interp::EaseIn: return "ease-in";
    case Interp::EaseOut: return "ease-out";
    case Interp::EaseInOut: return "ease-in-out";
    case Interp::Smooth: return "smooth";
    case Interp::Smoother: return "smoother";
    case Interp::Sine: return "sine";
    case Interp::Spline: return "spline";
  }
  return "?";
}

namespace {

const std::vector<ParamSpec> kSpecs = {
    // ---------------------------------------------------------------- Fractal
    {"engine", "language", PType::Choice, false, "cpp", "cpp|python|lean", "Fractal",
     "Language the formula runs in. cpp is built in and by far the fastest; python and lean run the files in kernels/. With your own formula, its file name decides."},
    {"kernel", "", PType::Text, false, "", "", "Fractal",
     "Your own formula: a .py, .lean or .cpp file (see docs/KERNELS.md). It runs as a program with your permissions."},
    {"kernel_tool", "", PType::Text, false, "", "", "Fractal",
     "The python, lean or C++ compiler program to use for it. Empty = the first one found."},
    {"power", "exponent n", PType::Number, true, "8", "", "Fractal",
     "Mandelbulb exponent. Whole numbers 2-16 use a fast exact path; any real value >= 1 works."},
    {"iterations", "levels iter", PType::Number, true, "12", "", "Fractal",
     "Maximum iterations (the detail levels of the fractal). Fractional values blend smoothly, so it animates without popping."},
    {"bailout", "escape_radius", PType::Number, true, "2", "", "Fractal",
     "Escape radius. Points whose orbit leaves this radius are outside the fractal."},
    {"formula", "", PType::Choice, false, "standard", "standard|latitude", "Fractal",
     "Triplex power formula: 'standard' (White/Nylander, polar angle) or 'latitude' (Daniel White's original form)."},
    {"theta_phase", "", PType::Number, true, "0", "", "Fractal",
     "Angle in degrees added to n*theta each iteration. Animate it to make the bulb morph."},
    {"phi_phase", "", PType::Number, true, "0", "", "Fractal",
     "Angle in degrees added to n*phi each iteration. Animate it to twist the bulb."},
    {"julia", "", PType::Bool, false, "off", "", "Fractal",
     "Julia mode: every point uses the fixed constant (julia_x, julia_y, julia_z) instead of itself."},
    {"julia_mix", "", PType::Number, true, "0", "", "Fractal",
     "Blend from Mandelbulb (0) to Julia (1). Defaults to 1 when julia=on. Animate it to morph between them."},
    {"julia_x", "", PType::Number, true, "0.65", "", "Fractal", "Julia constant, x component."},
    {"julia_y", "", PType::Number, true, "0.35", "", "Fractal", "Julia constant, y component."},
    {"julia_z", "", PType::Number, true, "0", "", "Fractal", "Julia constant, z component."},
    {"rotation_x", "rot_x", PType::Number, true, "0", "", "Fractal",
     "Turns the finished fractal around the X axis inside the volume, in degrees. Like Blender's XYZ rotation: X first, "
     "then Y, then Z."},
    {"rotation_y", "rot_y", PType::Number, true, "0", "", "Fractal", "Rotation around the Y axis, in degrees."},
    {"rotation_z", "rot_z", PType::Number, true, "0", "", "Fractal", "Rotation around the Z axis, in degrees."},

    // ---------------------------------------------------------------- Mesh
    {"mesh", "", PType::Text, false, "", "", "Mesh",
     "Fractalize: lays flat fractals on this mesh instead of calculating a formula in space. OBJ, STL, PLY, glTF (numbered files are an "
     "animation), or a .qvmesh made from .blend, FBX, Alembic, USD or Collada with: quasivol mesh"},
    {"mesh_fractal", "", PType::Choice, false, "relief", "relief|mandelbox", "Mesh",
     "relief: flat fractals on the surface. mandelbox: fills the boxes of a closed mesh made of rectangular faces with Mandelboxes."},
    {"box_scale", "", PType::Number, true, "2.5", "", "Mesh", "mandelbox: its scale, from 1.2 to 5 or from -5 to -1.1. 2 is the classic one and nearly closed, -1.5 the most massive."},
    {"box_iterations", "", PType::Number, true, "12", "", "Mesh", "mandelbox: how often the formula repeats. 0 is the mesh itself; fractional values blend smoothly."},
    {"box_number", "", PType::Integer, false, "1", "", "Mesh", "mandelbox: how many lie side by side along the shortest side of each box."},
    {"box_stretch", "", PType::Bool, false, "off", "", "Mesh", "mandelbox: on stretches them to the length of a box, off fills long boxes with more of them."},
    {"box_depth", "", PType::Number, true, "100", "", "Mesh", "mandelbox: how deep it reaches into the mesh, in %. Below 100 a solid core stays."},
    {"box_fold", "", PType::Number, true, "1", "", "Mesh", "mandelbox: where space is folded."},
    {"box_inner", "", PType::Number, true, "0.5", "", "Mesh", "mandelbox: radius of the inner sphere, inside which everything is magnified the same."},
    {"box_outer", "", PType::Number, true, "1", "", "Mesh", "mandelbox: radius of the outer sphere, inside which space is turned inside out."},
    {"box_turn", "", PType::Number, true, "0", "", "Mesh", "mandelbox: turns every step around the upright axis, in degrees."},
    {"freedom", "", PType::Number, true, "0.35", "", "Mesh",
     "How far the relief may move the surface: 0 is the mesh itself, 1 reshapes it heavily."},
    {"relief", "", PType::Choice, false, "newton", "none|mandelbrot|julia|burning_ship|tricorn|newton|rings|formula", "Mesh",
     "The flat fractal that is laid on the mesh as a relief. formula: the one of the Shape settings or of your own code, asked at z = 0. none: no relief."},
    {"relief_layout", "", PType::Choice, false, "around", "around|separate|whole|uv", "Mesh",
     "around: the fractal all around the mesh, seen from the front, the side and above, without seams; works on every mesh, also on one with holes "
     "through it like the letter O. separate: many fractals beside each other. whole: one that is wrapped around the mesh like around a ball "
     "(a mesh with a hole through it gets around instead). uv: one, placed by the UV map in the mesh's file."},
    {"relief_tiles", "", PType::Number, true, "3", "", "Mesh", "around: how many times the fractal fits across the mesh. More makes it finer."},
    {"relief_repeat", "", PType::Integer, false, "2", "", "Mesh", "whole: how many times the fractal is repeated around the mesh, still without a seam."},
    {"relief_seam", "", PType::Number, true, "2", "", "Mesh", "uv: the relief fades out this near to a cut of the UV map, in % of the mesh's size."},
    {"relief_number", "", PType::Number, true, "40", "", "Mesh", "separate: how many of them lie on the mesh. More are smaller, so that they still fit. With a fraction the last one is growing."},
    {"relief_size", "", PType::Number, true, "1", "", "Mesh", "separate: size of each. 1 covers the surface, less leaves gaps, more overlaps."},
    {"relief_vary", "", PType::Number, true, "0.3", "", "Mesh", "separate: how different their sizes are: 0 is all the same."},
    {"relief_turned", "", PType::Bool, false, "on", "", "Mesh", "separate: each one looks in another direction."},
    {"relief_seed", "", PType::Integer, false, "1", "", "Mesh", "separate: another number, another arrangement."},
    {"relief_side", "", PType::Choice, false, "raise", "raise|press|both", "Mesh", "raise: stands out of the surface. press: cut into it. both: every second one, or low places cut in and high ones raised."},
    {"relief_profile", "", PType::Choice, false, "slopes", "slopes|terraces|pattern", "Mesh",
     "What becomes the height. slopes: the distance to the fractal. terraces: the same in steps. pattern: the orbit trap, for formulas that calculate their own height."},
    {"relief_width", "", PType::Number, true, "0.05", "", "Mesh", "How wide the slopes beside the fractal's lines are, as part of its size."},
    {"relief_steps", "", PType::Number, true, "6", "", "Mesh", "terraces: how many."},
    {"relief_power", "", PType::Number, true, "0", "", "Mesh", "The exponent of the flat fractal: z^2 + c, z^3 + c, ... 0 is the usual one: 3 for newton, otherwise 2."},
    {"relief_iterations", "", PType::Number, true, "120", "", "Mesh", "How often the flat fractal's formula repeats."},
    {"relief_julia_x", "", PType::Number, true, "-0.8", "", "Mesh", "julia, rings: the first of the two numbers that shape it."},
    {"relief_julia_y", "", PType::Number, true, "0.156", "", "Mesh", "julia, rings: the second one."},
    {"relief_x", "", PType::Number, true, "0", "", "Mesh", "Moves the part of the flat fractal that is used to the right."},
    {"relief_y", "", PType::Number, true, "0", "", "Mesh", "The same upwards."},
    {"relief_zoom", "", PType::Number, true, "1", "", "Mesh", "Zooms into the flat fractal."},
    {"relief_turn", "", PType::Number, true, "0", "", "Mesh", "Turns the flat fractals on the surface, in degrees."},
    {"holes", "", PType::Choice, false, "none", "none|even|faces", "Mesh",
     "Cuts the holes of Sierpinski triangles. even: large triangles are spread over the surface. faces: one in every triangle of the mesh, for meshes with few of them."},
    {"hole_number", "", PType::Integer, false, "60", "", "Mesh", "even: about how many Sierpinski triangles there are."},
    {"hole_levels", "", PType::Number, true, "3", "", "Mesh", "How often each triangle is divided. Fractional values blend smoothly."},
    {"hole_size", "", PType::Number, true, "1", "", "Mesh", "1 is the true Sierpinski triangle, less leaves wider bars between the holes."},
    {"hole_depth", "", PType::Number, true, "4", "", "Mesh", "How deep the holes are, in % of the mesh's size. In a hollow mesh the thickness of its wall."},
    {"hole_hollow", "", PType::Bool, false, "on", "", "Mesh", "Makes the mesh hollow, so that you can look through the holes."},
    {"relief_weights", "", PType::Text, false, "", "", "Mesh", "Name of painted weights (see weights). The relief and the holes then go only where the mesh is painted, and fade out with the paint."},
    {"relief_weights_invert", "", PType::Bool, false, "off", "", "Mesh", "They go where nothing is painted instead."},
    {"mesh_limit", "", PType::Number, true, "0", "", "Mesh", "The relief's height in % of the mesh's size, instead of freedom. 0 = follow freedom."},
    {"protect_thin", "", PType::Bool, false, "on", "", "Mesh", "Thin parts change less, so that they aren't eaten away."},
    {"mesh_frame", "", PType::Number, true, "frame", "", "Mesh", "Which frame of the mesh's animation is used; 1 is its first. 'frame*2' plays it twice as fast."},
    {"mesh_after", "", PType::Choice, false, "hold", "hold|repeat", "Mesh", "What happens after the last frame of the mesh."},
    {"mesh_rest", "", PType::Number, false, "1", "", "Mesh", "The frame of the mesh the pattern is made for. In all others it follows the surface."},
    {"mesh_up", "", PType::Choice, false, "auto", "auto|y|z", "Mesh", "Which way is up in the file. auto: Y for OBJ and glTF, Z for the others."},
    {"mesh_fill", "", PType::Choice, false, "auto", "auto|solid|sheet", "Mesh", "solid: fill the inside, also of a mesh with holes. sheet: only the surface, with a thickness."},
    {"mesh_thickness", "", PType::Number, false, "2", "", "Mesh", "Thickness of a sheet, in % of the mesh's size."},
    {"mesh_fit", "", PType::Bool, false, "on", "", "Mesh",
     "on: the mesh is centred and made 2 units long. off: the volume has the mesh's own size and place, so that it covers the mesh in Blender."},

    // ---------------------------------------------------------------- Lightning
    {"lightning", "", PType::Bool, false, "off", "", "Lightning", "Random flashes of light in and around the fractal, stored as a grid named lightning."},
    {"lightning_shape", "", PType::Choice, false, "bolt", "bolt|point|both", "Lightning", "bolt: branching lightning. point: a round flash. both: some of each."},
    {"lightning_min", "", PType::Number, true, "20", "", "Lightning", "Brightness of the weakest flashes. 1 looks white."},
    {"lightning_max", "", PType::Number, true, "80", "", "Lightning", "Brightness of the strongest flashes."},
    {"lightning_rate", "", PType::Number, true, "0.5", "", "Lightning", "Flashes per frame, also parts of one. Times the number of frames it gives how many there are; each starts at a random frame."},
    {"lightning_linger", "", PType::Number, true, "6", "", "Lightning", "Frames a flash takes to fade once it is fully there."},
    {"lightning_point_size", "", PType::Number, true, "0.08", "", "Lightning", "Width of a point, as a part of the volume's longest side."},
    {"lightning_breaks", "", PType::Integer, true, "12", "", "Lightning", "How often a bolt changes its direction."},
    {"lightning_branches", "", PType::Integer, true, "5", "", "Lightning", "How many side arms leave a bolt."},
    {"lightning_straightness", "", PType::Number, true, "0.5", "", "Lightning", "1: a bolt stays on its axis. 0: it wanders far from it."},
    {"lightning_length", "", PType::Number, true, "0.6", "", "Lightning", "Length of a bolt, as a part of the volume's longest side."},
    {"lightning_growth", "", PType::Number, true, "0.3", "", "Lightning", "How much of that side a bolt grows in one frame."},
    {"lightning_width", "", PType::Number, true, "0.008", "", "Lightning", "Thickness of a bolt where it starts, as a part of that side."},
    {"lightning_taper", "", PType::Number, true, "0.65", "", "Lightning", "How much thinner a bolt is at its end. 0: the same all along, 1: it ends in a point."},
    {"lightning_flicker", "", PType::Number, true, "0.3", "", "Lightning", "How much the brightness changes from frame to frame, 0 to 1."},
    {"lightning_area", "", PType::Number, true, "0.85", "", "Lightning", "How far from the middle flashes start. 1 reaches the sides of the volume."},
    {"lightning_hollow", "", PType::Number, true, "0.7", "", "Lightning", "The inner part where none start, 0 to 1. The inside of a fractal is mostly solid and would hide them."},
    {"lightning_hidden", "", PType::Bool, false, "off", "", "Lightning", "Keeps all flashes inside the fractal, so that they shine through it from within."},
    {"lightning_inset", "", PType::Number, true, "0.03", "", "Lightning", "With lightning_hidden: how far below the surface they stay, as a part of the volume's longest side."},
    {"lightning_frames", "", PType::Text, false, "", "", "Lightning", "The part of the animation with flashes, such as 20-60. Empty: all of it."},
    {"lightning_weights", "", PType::Text, false, "", "", "Lightning", "Name of painted weights (see weights). Flashes then start on the surface, where it is painted."},
    {"lightning_weights_invert", "", PType::Bool, false, "off", "", "Lightning", "Flashes start where nothing is painted instead."},
    {"lightning_color", "", PType::Text, false, "0.55 0.72 1", "", "Lightning", "Color of the light: red, green and blue, 1 is full. The file holds only the brightness; the material of this app, Blender and Maya adds the color."},
    {"lightning_seed", "", PType::Integer, false, "1", "", "Lightning", "Another number, other flashes."},
    {"lightning_detail", "", PType::Integer, false, "256", "", "Lightning", "Voxels of the lightning grid along the longest side. It has its own voxels, so it stays small in large bakes."},

    {"weights", "", PType::Text, false, "", "", "Effects", "Weights painted on the fractal in the app, for the effects. Each has a name; NAME_weights chooses one."},
    {"merge_effects", "", PType::Bool, false, "on", "", "Effects", "Drips and smoke become part of the fractal's density, so that every program shows them. Smoke makes the file larger. Off: grids of their own, named drip and smoke."},

    // ---------------------------------------------------------------- Drip
    {"drip", "", PType::Bool, false, "off", "", "Drip", "The fractal melts and drips along an axis. Part of the density, or a grid named drip (see merge_effects)."},
    {"drip_axis", "", PType::Choice, false, "-z", "-z|+z|-x|+x|-y|+y", "Drip", "Where to. -z is down."},
    {"drip_points", "", PType::Number, true, "12", "", "Drip", "How many places it drips from. With a fraction the last one is growing."},
    {"drip_spread", "", PType::Number, true, "1", "", "Drip", "0: all from the lowest point. 1: from everywhere on that side."},
    {"drip_size", "", PType::Number, true, "0.11", "", "Drip", "Width of a drop, as a part of the volume's longest side."},
    {"drip_vary", "", PType::Number, true, "0.5", "", "Drip", "How much smaller some drops are. 0: all the same."},
    {"drip_every", "", PType::Number, true, "16", "", "Drip", "Frames from one drop to the next, at each place."},
    {"drip_stream", "", PType::Number, true, "0.3", "", "Drip", "0: single drops. 1: an unbroken stream. Between them, how long the tails are."},
    {"drip_speed", "", PType::Number, true, "0.004", "", "Drip", "How far a drop comes in one frame when it leaves, as a part of that side."},
    {"drip_gravity", "", PType::Number, true, "0.0006", "", "Drip", "How much faster it gets in every frame."},
    {"drip_dissolve", "", PType::Number, true, "0.012", "", "Drip", "The part of a drop that dissolves in every frame. 0.02: gone after 50 frames. 0: never."},
    {"drip_extend", "", PType::Number, true, "0.8", "", "Drip", "How much longer the box gets on that side, for the drops to fall into. 1: once more the volume's longest side."},
    {"drip_wobble", "", PType::Number, true, "0.3", "", "Drip", "How much the way down bends. 0: straight."},
    {"drip_rough", "", PType::Number, true, "0.45", "", "Drip", "Bumps on the liquid, so that it looks like the fractal it comes from. 0: smooth, 1: very rough."},
    {"drip_grain", "", PType::Number, true, "0.45", "", "Drip", "Size of the largest bumps, in widths of a drop. There are finer ones on them."},
    {"drip_density", "", PType::Number, true, "1", "", "Drip", "How thick the drops are. The inside of the fractal has 1."},
    {"drip_frames", "", PType::Text, false, "", "", "Drip", "The part of the animation in which it drips, such as 20-60. Nothing is left of it after that. Empty: always."},
    {"drip_ease", "", PType::Number, false, "12", "", "Drip", "With drip_frames: over how many of its first frames the dripping swells, and over how many of its last ones it dries up. 0: at once."},
    {"drip_run", "", PType::Number, true, "0.2", "", "Drip", "How far the liquid runs down along the surface before it falls, as a part of the volume's longest side. With painted weights it runs from there until it hangs over."},
    {"drip_weights", "", PType::Text, false, "", "", "Drip", "Name of painted weights (see weights). It then drips from where the fractal is painted."},
    {"drip_weights_invert", "", PType::Bool, false, "off", "", "Drip", "Drips from where nothing is painted instead."},
    {"drip_seed", "", PType::Integer, false, "1", "", "Drip", "Another number, other places."},
    {"drip_detail", "", PType::Integer, false, "256", "", "Drip", "Voxels of the drip grid along the volume's longest side. It has its own voxels."},

    // ---------------------------------------------------------------- Smoke
    {"smoke", "", PType::Bool, false, "off", "", "Smoke", "Smoke leaves the surface of the fractal, straight outwards. Part of the density, or a grid named smoke (see merge_effects)."},
    {"smoke_sources", "", PType::Number, true, "60", "", "Smoke", "How many places on the surface it comes from. With a fraction the last one is growing."},
    {"smoke_size", "", PType::Number, true, "0.07", "", "Smoke", "Width of the smoke where it leaves, as a part of the volume's longest side."},
    {"smoke_amount", "", PType::Number, true, "1", "", "Smoke", "How thick the smoke is."},
    {"smoke_speed", "", PType::Number, true, "0.008", "", "Smoke", "How far it comes in one frame when it leaves, as a part of that side. The air slows it down."},
    {"smoke_rise", "", PType::Number, true, "0.4", "", "Smoke", "How much it also rises. 0: only straight out of the surface."},
    {"smoke_growth", "", PType::Number, true, "0.5", "", "Smoke", "How much wider it gets on its way."},
    {"smoke_dissolve", "", PType::Number, true, "0.04", "", "Smoke", "About the part that dissolves in every frame. 0.04: hardly anything is left after 90 frames."},
    {"smoke_extend", "", PType::Number, true, "0.4", "", "Smoke", "How much larger the box gets on every side, for the smoke to spread into. 1: the volume's longest side."},
    {"smoke_noise", "", PType::Number, true, "0.6", "", "Smoke", "How torn and winding the wisps are. 0: smooth."},
    {"smoke_grain", "", PType::Number, true, "0.12", "", "Smoke", "Size of the noise, as a part of that side."},
    {"smoke_frames", "", PType::Text, false, "", "", "Smoke", "The part of the animation in which smoke leaves, such as 20-60. Empty: always."},
    {"smoke_weights", "", PType::Text, false, "", "", "Smoke", "Name of painted weights (see weights). The smoke then comes from where the fractal is painted."},
    {"smoke_weights_invert", "", PType::Bool, false, "off", "", "Smoke", "The smoke comes from where nothing is painted instead."},
    {"smoke_color", "", PType::Text, false, "0.8 0.8 0.82", "", "Smoke", "Color of the smoke: red, green and blue, 1 is full. The file holds only how thick it is."},
    {"smoke_seed", "", PType::Integer, false, "1", "", "Smoke", "Another number, other places."},
    {"smoke_detail", "", PType::Integer, false, "144", "", "Smoke", "Voxels of the smoke grid along the volume's longest side. It has its own voxels."},

    // ---------------------------------------------------------------- Density
    {"edge", "softness", PType::Number, true, "1", "", "Density",
     "Width in voxels of the anti-aliased density falloff just outside the surface (0 = hard edge)."},
    {"density_scale", "", PType::Number, true, "1", "", "Density",
     "Multiplier for the stored density values (1 = inside the fractal is density 1)."},
    {"threshold", "", PType::Number, false, "0.001", "", "Density",
     "Values at or below this are left inactive, which keeps the VDB sparse."},
    {"trap", "trap_mode", PType::Choice, false, "origin", "origin|x|y|z|sphere", "Density",
     "Orbit trap stored in the 'trap' grid: closest approach to the origin, to a plane (x/y/z), or to a sphere."},
    {"trap_radius", "", PType::Number, true, "0.5", "", "Density", "Radius of the sphere used by trap=sphere."},
    {"glow_radius", "", PType::Number, true, "0.05", "", "Density",
     "Falloff distance (fractal units) of the 'glow' grid: glow = exp(-distance / glow_radius)."},

    // ---------------------------------------------------------------- Volume
    {"resolution", "res", PType::Integer, false, "512", "", "Volume",
     "Voxels across the longest side of the bounds. Doubling it gives ~4-8x the voxels and time."},
    {"voxel_size", "", PType::Number, false, "0", "", "Volume",
     "Voxel size in fractal units. Overrides resolution when > 0."},
    {"bounds", "", PType::Text, false, "auto", "", "Volume",
     "'auto' fits the fractal (union over all frames of an animation), a radius R for the cube [-R,R]^3, "
     "or x0,y0,z0,x1,y1,z1. Explicit bounds crop the fractal, useful for cutaways."},
    {"cube", "fixed_cube", PType::Bool, false, "on", "", "Volume",
     "Give every frame the same cube, centred on the fractal's centre: auto bounds become a cube, and 8 empty voxels "
     "mark the corners of the bounds so Blender measures the same box in every frame. Off = tight, uncentred bounds."},
    {"padding", "", PType::Number, false, "2", "", "Volume", "Empty voxels added around auto bounds."},
    {"scale", "world_scale", PType::Number, false, "1", "", "Volume",
     "Blender units per fractal unit. The power-8 bulb is about 2.3 fractal units across."},

    // ---------------------------------------------------------------- Output
    {"output", "out o", PType::Text, false, "", "", "Output",
     "Output .vdb path. In animations '####' becomes the zero-padded frame number. "
     "Default: mandelbulb.vdb or mandelbulb_####.vdb."},
    {"grids", "", PType::Text, false, "density", "", "Output",
     "Comma list of grids to write: density, trap, iteration, glow (or 'all'). "
     "Extra grids share the density topology except glow."},
    {"precision", "", PType::Choice, false, "half", "half|float", "Output",
     "Stored precision: half (16-bit, about half the file size, what Blender's own caches use) or float (32-bit)."},
    {"compression", "", PType::Choice, false, "zip", "zip|none", "Output",
     "zip makes smaller files; none writes faster and loads slightly faster."},
    {"zip_level", "", PType::Integer, false, "6", "", "Output", "zlib level 1 (fast) to 9 (small)."},
    {"report", "", PType::Bool, false, "on", "", "Output",
     "Write a CSV report (one row per frame) next to the output files."},
    {"zip_every", "", PType::Integer, false, "0", "", "Output",
     "In animations, pack every N finished frames into one .zip next to them (0 = no zips). With zip_every_gb "
     "as well, whichever comes first closes the zip."},
    {"zip_every_gb", "", PType::Number, false, "0", "", "Output",
     "In animations, start a new .zip before the current one would grow past this many GB (0 = no size limit)."},
    {"zip_delete", "", PType::Bool, false, "off", "", "Output",
     "Delete the .vdb files of a zip once it is written and checked, to save disk space."},
    {"zip_repeats", "", PType::Choice, false, "link", "link|copy", "Output",
     "How a zip stores frames identical to an earlier one in it: 'link' takes no space and unpacks on macOS and "
     "Linux; 'copy' stores every frame in full, for Windows or exFAT drives."},

    // ---------------------------------------------------------------- Animation
    {"frames", "frame_range", PType::Text, false, "1", "", "Animation",
     "Frame range such as 1-120. A single number renders a single frame."},
    {"step", "frame_step", PType::Integer, false, "1", "", "Animation", "Render every Nth frame."},
    {"fps", "", PType::Number, false, "24", "", "Animation", "Frames per second, used by the 'time' variable."},
    {"resume", "skip_existing", PType::Bool, false, "off", "", "Animation",
     "Skip frames whose .vdb already exists (continue an interrupted render)."},

    // ---------------------------------------------------------------- Performance
    {"threads", "j", PType::Integer, false, "0", "", "Performance", "Worker threads (0 = every core)."},
    {"preflight", "", PType::Bool, false, "on", "", "Performance",
     "Run small trial renders first to estimate file size, RAM and time."},
    {"exact_interior", "", PType::Bool, false, "off", "", "Performance",
     "Evaluate every interior voxel instead of the faster block-shell test. Results almost never differ."},
    {"de_safety", "", PType::Number, false, "0.5", "", "Performance",
     "Safety factor (0-1] on the distance estimate used to skip empty space. Lower is more conservative."},
    {"memory_limit", "", PType::Number, false, "2", "", "Performance",
     "GB of finished voxel data kept in RAM before it is spilled to a temp file next to the output."},
};

const char* kGroups[] = {"Fractal", "Mesh", "Lightning", "Drip", "Smoke", "Effects", "Density", "Volume", "Output", "Animation", "Performance"};

struct InterpAlias {
  const char* name;
  Interp interp;
};
const InterpAlias kInterps[] = {
    {"linear", Interp::Linear},        {"lin", Interp::Linear},
    {"constant", Interp::Constant},    {"step", Interp::Constant},
    {"hold", Interp::Constant},        {"ease-in", Interp::EaseIn},
    {"easein", Interp::EaseIn},        {"ease-out", Interp::EaseOut},
    {"easeout", Interp::EaseOut},      {"ease-in-out", Interp::EaseInOut},
    {"easeinout", Interp::EaseInOut},  {"ease", Interp::EaseInOut},
    {"smooth", Interp::Smooth},        {"smoothstep", Interp::Smooth},
    {"smoother", Interp::Smoother},    {"smootherstep", Interp::Smoother},
    {"sine", Interp::Sine},            {"spline", Interp::Spline},
    {"catmull-rom", Interp::Spline},   {"bezier", Interp::Spline},
};

bool lookupInterp(const std::string& s, Interp& out) {
  std::string n = toLower(trim(s));
  for (char& c : n)
    if (c == '_') c = '-';
  for (const auto& a : kInterps) {
    if (n == a.name) {
      out = a.interp;
      return true;
    }
  }
  return false;
}

// "12" or "1-120".
bool parseFrameRange(const std::string& s, int& a, int& b) {
  std::string t = trim(s);
  long long x = 0, y = 0;
  if (parseInteger(t, x)) {
    a = b = int(x);
    return true;
  }
  for (const char* sep : {"..", ":", " to ", "-"}) {
    const size_t p = t.find(sep, sep[0] == '-' ? 1 : 0);  // allow a leading minus sign
    if (p == std::string::npos) continue;
    if (parseInteger(t.substr(0, p), x) && parseInteger(t.substr(p + std::strlen(sep)), y)) {
      a = int(std::min(x, y));
      b = int(std::max(x, y));
      return true;
    }
  }
  return false;
}

// Names of grids, separated by commas, each once and in the order of the file.
bool parseGrids(const std::string& s, std::vector<GridKind>& out, std::string& err) {
  bool want[GRID_COUNT] = {false, false, false, false};
  for (const std::string& raw : splitList(s, ", ;+")) {
    const std::string n = toLower(raw);
    if (n == "all") {
      for (bool& w : want) w = true;
    } else if (n == "density") {
      want[GRID_DENSITY] = true;
    } else if (n == "trap" || n == "orbit_trap" || n == "orbittrap") {
      want[GRID_TRAP] = true;
    } else if (n == "iteration" || n == "iterations" || n == "iter" || n == "escape") {
      want[GRID_ITERATION] = true;
    } else if (n == "glow") {
      want[GRID_GLOW] = true;
    } else {
      err = "unknown grid '" + raw + "' (choose from density, trap, iteration, glow, all)";
      return false;
    }
  }
  out.clear();
  for (int k = 0; k < GRID_COUNT; ++k)
    if (want[k]) out.push_back(GridKind(k));
  if (out.empty()) {
    err = "'grids' must list at least one grid";
    return false;
  }
  return true;
}

// auto, a radius, or the two corners of a box.
bool parseBounds(const std::string& s, FrameParams& p, std::string& err) {
  const std::string t = toLower(trim(s));
  if (t == "auto" || t.empty()) {
    p.autoBounds = true;
    return true;
  }
  const auto parts = splitList(t, ", ");
  double v[6];
  if (parts.size() == 1 && parseNumber(parts[0], v[0]) && v[0] > 0) {
    p.autoBounds = false;
    for (int a = 0; a < 3; ++a) {
      p.bmin[a] = -v[0];
      p.bmax[a] = v[0];
    }
    return true;
  }
  if (parts.size() == 6) {
    for (int i = 0; i < 6; ++i) {
      if (!parseNumber(parts[i], v[i])) {
        err = "bad number '" + parts[i] + "' in bounds";
        return false;
      }
    }
    p.autoBounds = false;
    for (int a = 0; a < 3; ++a) {
      p.bmin[a] = std::min(v[a], v[a + 3]);
      p.bmax[a] = std::max(v[a], v[a + 3]);
      if (p.bmax[a] - p.bmin[a] <= 0) {
        err = "bounds have zero size on an axis";
        return false;
      }
    }
    return true;
  }
  err = "bounds must be 'auto', a radius, or x0,y0,z0,x1,y1,z1";
  return false;
}

// Strips a comment: '#' at line start or after whitespace, or '//' anywhere outside quotes.
std::string stripComment(const std::string& line) {
  bool quote = false;
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (c == '"') quote = !quote;
    if (quote) continue;
    // Only after a space: painted weights and paths may have these signs in them.
    if (i > 0 && !std::isspace(static_cast<unsigned char>(line[i - 1]))) continue;
    if (c == '#' || (c == '/' && i + 1 < line.size() && line[i + 1] == '/')) return line.substr(0, i);
  }
  return line;
}

std::string closestName(const std::string& name) {
  // Suggest a parameter for typos: smallest edit distance.
  auto dist = [](const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
      cur[0] = i;
      for (size_t j = 1; j <= b.size(); ++j)
        cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] != b[j - 1])});
      std::swap(prev, cur);
    }
    return prev[b.size()];
  };
  std::string best;
  size_t bestD = 3;
  for (const auto& s : kSpecs) {
    const size_t d = dist(name, s.name);
    if (d < bestD) {
      bestD = d;
      best = s.name;
    }
  }
  return best;
}

}  // namespace

const std::vector<ParamSpec>& ParamSet::specs() { return kSpecs; }

// Settings of older versions that nothing uses any more. Files that name them still load.
static bool retired(const std::string& rawName) {
  static const char* const names[] = {"mesh_style", "mesh_layout", "mesh_levels", "roughness", "growth", "detail_size", "spiral"};
  const std::string name = normalizeKey(rawName);
  return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return name == n; });
}

// The settings of a formula's inputs are made when they are first named.
static const ParamSpec* inputSpec(const std::string& name) {
  if (name.size() > 48 || !std::all_of(name.begin(), name.end(), [](unsigned char c) { return std::isalnum(c) || c == '_'; })) return nullptr;
  static std::mutex m;
  static std::map<std::string, ParamSpec> made;  // its entries stay where they are
  std::lock_guard<std::mutex> l(m);
  const auto [i, fresh] = made.try_emplace(name, ParamSpec{});
  if (fresh) i->second = {i->first.c_str(), "", PType::Number, true, "0", "", "Inputs", "An input of the formula file."};
  return &i->second;
}

static const char* kEffects[] = {"lightning", "drip", "smoke"};
std::string effectName(EffectKind kind, int number, const char* setting) {
  return kEffects[int(kind)] + (number > 1 ? std::to_string(number) : std::string()) + (*setting ? "_" + std::string(setting) : std::string());
}
bool isEffect(const std::string& name, EffectKind& kind, int& number, std::string& setting) {
  for (int k = 0; k < 3; ++k) {
    const std::string first = kEffects[k];
    if (name.rfind(first, 0) != 0) continue;
    size_t i = first.size();
    int n = 0;
    for (; i < name.size() && i < first.size() + 2 && name[i] >= '0' && name[i] <= '9'; ++i) n = n * 10 + (name[i] - '0');
    const bool counted = i > first.size();
    if (counted && (n < 2 || n > kMostEffects || name[first.size()] == '0')) continue;
    if (i < name.size() && name[i] != '_') continue;
    kind = EffectKind(k), number = counted ? n : 1, setting = i < name.size() ? name.substr(i + 1) : "";
    return true;
  }
  return false;
}
// "lightning3_rate" is a setting like "lightning_rate", for the third effect. Null: not such a name.
static const ParamSpec* furtherSpec(const std::string& name) {
  static std::mutex m;
  static std::map<std::string, ParamSpec> made;  // its entries stay where they are
  EffectKind kind;
  int number = 0;
  std::string setting;
  if (!isEffect(name, kind, number, setting) || number < 2) return nullptr;
  const std::string first = effectName(kind, 1, setting.c_str());
  for (const auto& s : kSpecs)
    if (first == s.name) {
      std::lock_guard<std::mutex> l(m);
      const auto [i, fresh] = made.try_emplace(name, s);
      if (fresh) i->second.name = i->first.c_str();
      return &i->second;
    }
  return nullptr;
}

const ParamSpec* ParamSet::findSpec(const std::string& rawName) {
  const std::string name = normalizeKey(rawName);
  if (name.size() > kInputPrefix.size() && name.rfind(kInputPrefix, 0) == 0) return inputSpec(name);
  if (const ParamSpec* further = furtherSpec(name)) return further;
  for (const auto& s : kSpecs) {
    if (name == s.name) return &s;
    for (const auto& a : splitList(s.aliases, " "))
      if (name == a) return &s;
  }
  return nullptr;
}

ParamSet::ParamSet() {
  for (const auto& s : kSpecs) reset(s);
}
void ParamSet::reset(const ParamSpec& s) {
  std::string err;
  State& st = states_[s.name];
  st.spec = &s;
  st.raw = s.def;
  if (s.type == PType::Number || s.type == PType::Integer) st.expr = Expr::parse(s.def, err);
}

const ParamSet::State& ParamSet::state(const std::string& name) const { return states_.at(name); }

// Sets one value: a number, a formula, a curve or a choice. Says what is wrong with it otherwise.
bool ParamSet::set(const std::string& rawName, const std::string& rawValue, Source src, std::string& err) {
  const ParamSpec* spec = findSpec(rawName);
  if (retired(rawName)) {
    const std::string w = rawName + " belongs to an older version of Fractalize and is left out";
    if (std::find(warnings.begin(), warnings.end(), w) == warnings.end()) warnings.push_back(w);
    return true;
  }
  if (!spec) {
    err = "unknown parameter '" + rawName + "'";
    const std::string sug = closestName(normalizeKey(rawName));
    if (!sug.empty()) err += " (did you mean '" + sug + "'?)";
    return false;
  }
  const std::string value = unquote(rawValue);
  // A further effect: all its settings come into being with the first one that is named.
  EffectKind kind;
  int which = 0;
  std::string setting;
  if (isEffect(spec->name, kind, which, setting) && !states_.count(effectName(kind, which)))
    for (const auto& s : kSpecs) {
      EffectKind k;
      int one = 0;
      std::string its;
      if (isEffect(s.name, k, one, its) && k == kind) reset(*findSpec(effectName(kind, which, its.c_str())));
    }
  State& st = states_[spec->name];
  st.spec = spec;
  switch (spec->type) {
    case PType::Number:
    case PType::Integer: {
      std::string perr;
      auto e = Expr::parse(value, perr);
      if (!e) {
        err = std::string(spec->name) + ": " + perr;
        return false;
      }
      if (!e->isConstant() && !spec->animatable) {
        err = std::string(spec->name) + " cannot be animated; give it a constant value";
        return false;
      }
      if (spec->type == PType::Integer && e->isConstant()) {
        const double v = e->eval(ExprContext{});
        if (std::fabs(v - std::round(v)) > 1e-9) {
          err = std::string(spec->name) + " must be a whole number";
          return false;
        }
      }
      st.expr = e;
      break;
    }
    case PType::Bool: {
      bool b;
      if (!parseBoolean(value, b)) {
        err = std::string(spec->name) + " must be on/off (got '" + value + "')";
        return false;
      }
      break;
    }
    case PType::Choice: {
      const std::string v = toLower(value);
      bool ok = false;
      for (const auto& c : splitList(spec->choices, "|")) ok |= (c == v);
      if (!ok) {
        err = std::string(spec->name) + " must be one of " + spec->choices + " (got '" + value + "')";
        return false;
      }
      break;
    }
    case PType::Text:
      break;
  }
  st.raw = (spec->type == PType::Choice) ? toLower(value) : value;
  if (src == kCommandLine && !st.keys.empty()) {
    warnings.push_back(std::string("--") + spec->name + " on the command line replaces its keyframes");
    st.keys.clear();
  }
  st.source = src;
  return true;
}

bool ParamSet::addKey(double frame, const std::string& rawName, const std::string& value,
                      const std::string& interp, std::string& err) {
  const ParamSpec* spec = findSpec(rawName);
  if (retired(rawName)) {
    const std::string w = rawName + " belongs to an older version of Fractalize and is left out";
    if (std::find(warnings.begin(), warnings.end(), w) == warnings.end()) warnings.push_back(w);
    return true;
  }
  if (!spec) {
    err = "unknown parameter '" + rawName + "' in keyframe";
    return false;
  }
  if (!spec->animatable) {
    err = std::string(spec->name) + " cannot be keyframed";
    return false;
  }
  std::string perr;
  auto e = Expr::parse(unquote(value), perr);
  if (!e) {
    err = std::string(spec->name) + " keyframe: " + perr;
    return false;
  }
  Interp ip = Interp::Linear;
  if (!interp.empty() && !lookupInterp(interp, ip)) {
    err = "unknown interpolation '" + interp +
          "' (linear, constant, ease-in, ease-out, ease-in-out, smooth, smoother, sine, spline)";
    return false;
  }
  State& st = states_[spec->name];
  st.spec = spec;
  if (st.source == kCommandLine) return true;  // command line wins over the config file
  auto it = std::find_if(st.keys.begin(), st.keys.end(), [&](const Keyframe& k) { return k.frame == frame; });
  if (it != st.keys.end()) *it = Keyframe{frame, e, ip};
  else st.keys.push_back(Keyframe{frame, e, ip});
  std::sort(st.keys.begin(), st.keys.end(), [](const Keyframe& a, const Keyframe& b) { return a.frame < b.frame; });
  return true;
}

// Reads a settings file: name = value lines, and keyframes in brackets.
bool ParamSet::loadFile(const std::string& path, std::string& err) {
  std::ifstream in(px::pathOf(path));
  if (!in) {
    err = "cannot open config file '" + path + "'";
    return false;
  }
  std::string line;
  int lineNo = 0;
  while (std::getline(in, line)) {
    ++lineNo;
    const std::string where = path + ":" + std::to_string(lineNo) + ": ";
    std::string s = trim(stripComment(line));
    if (s.empty()) continue;

    // Keyframe:  key <frame> <param> [=] <value> [interpolation]
    std::istringstream ls(s);
    std::string first;
    ls >> first;
    const std::string firstLower = toLower(first);
    if (firstLower == "key" || firstLower == "keyframe") {
      std::vector<std::string> tok;
      std::string t;
      while (ls >> t) tok.push_back(t);
      if (tok.size() < 3) {
        err = where + "expected: key <frame> <parameter> <value> [interpolation]";
        return false;
      }
      double frame;
      if (!parseNumber(tok[0], frame)) {
        err = where + "bad frame number '" + tok[0] + "'";
        return false;
      }
      std::string name = tok[1];
      size_t vi = 2;
      if (!name.empty() && name.back() == '=') name.pop_back();
      if (vi < tok.size() && tok[vi] == "=") ++vi;
      if (vi >= tok.size()) {
        err = where + "missing keyframe value";
        return false;
      }
      std::string interp;
      Interp dummy;
      size_t vend = tok.size();
      if (vend - vi >= 2 && lookupInterp(tok.back(), dummy)) {
        interp = tok.back();
        --vend;
      }
      std::string value;
      for (size_t i = vi; i < vend; ++i) value += (i > vi ? " " : "") + tok[i];
      if (!addKey(frame, name, value, interp, err)) {
        err = where + err;
        return false;
      }
      continue;
    }

    // Assignment:  name = value   (or name: value)
    size_t p = s.find('=');
    const size_t c = s.find(':');
    if (p == std::string::npos || (c != std::string::npos && c < p)) p = c;
    if (p == std::string::npos) {
      err = where + "expected 'name = value' or 'key <frame> <name> <value>'";
      return false;
    }
    if (!set(trim(s.substr(0, p)), trim(s.substr(p + 1)), kConfig, err)) {
      err = where + err;
      return false;
    }
  }
  return true;
}

ExprContext ParamSet::contextFor(double frame) const {
  ExprContext c;
  c.frame = frame;
  c.start = start_;
  c.end = end_;
  c.fps = fps_;
  c.t = end_ > start_ ? (frame - start_) / double(end_ - start_) : 0.0;
  c.time = (frame - start_) / fps_;
  return c;
}

// The value between keyframes of a settings file.
double ParamSet::interpolate(const State& st, const ExprContext& ctx) const {
  const auto& k = st.keys;
  auto valueAt = [&](size_t i) { return k[i].value->eval(contextFor(k[i].frame)); };
  const double f = ctx.frame;
  if (k.size() == 1 || f <= k.front().frame) return valueAt(0);
  if (f >= k.back().frame) return valueAt(k.size() - 1);
  size_t i = 0;
  while (i + 1 < k.size() && k[i + 1].frame <= f) ++i;
  const double f0 = k[i].frame, f1 = k[i + 1].frame;
  const double u = (f - f0) / (f1 - f0);
  const double v0 = valueAt(i), v1 = valueAt(i + 1);
  double e = u;
  switch (k[i].interp) {
    case Interp::Constant: return v0;
    case Interp::Linear: e = u; break;
    case Interp::EaseIn: e = u * u * u; break;
    case Interp::EaseOut: e = 1 - std::pow(1 - u, 3); break;
    case Interp::EaseInOut: e = u < 0.5 ? 4 * u * u * u : 1 - std::pow(-2 * u + 2, 3) / 2; break;
    case Interp::Smooth: e = u * u * (3 - 2 * u); break;
    case Interp::Smoother: e = u * u * u * (u * (u * 6 - 15) + 10); break;
    case Interp::Sine: e = -(std::cos(M_PI * u) - 1) / 2; break;
    case Interp::Spline: {
      // Cubic Hermite through the keys with finite-difference (Catmull-Rom style) tangents.
      const double dt = f1 - f0;
      const double m0 = i > 0 ? (v1 - valueAt(i - 1)) / (f1 - k[i - 1].frame) : (v1 - v0) / dt;
      const double m1 = i + 2 < k.size() ? (valueAt(i + 2) - v0) / (k[i + 2].frame - f0) : (v1 - v0) / dt;
      const double u2 = u * u, u3 = u2 * u;
      return (2 * u3 - 3 * u2 + 1) * v0 + (u3 - 2 * u2 + u) * dt * m0 + (-2 * u3 + 3 * u2) * v1 +
             (u3 - u2) * dt * m1;
    }
  }
  return v0 + (v1 - v0) * e;
}

double ParamSet::number(const std::string& name, const ExprContext& ctx) const {
  const State& st = state(name);
  if (!st.keys.empty()) return interpolate(st, ctx);
  return st.expr ? st.expr->eval(ctx) : 0.0;
}

bool ParamSet::boolean(const std::string& name) const {
  bool b = false;
  parseBoolean(state(name).raw, b);
  return b;
}

double ParamSet::constant(const std::string& name) const { return number(name, ExprContext{}); }

std::string ParamSet::text(const std::string& name) const { return state(name).raw; }

// ---------- the effects over time
namespace {
struct Range { const char* name; double lo, hi; };
const std::vector<Range> kRanges[] = {
    {{"min", 0, 1e4}, {"max", 0, 1e4}, {"rate", 0, 100}, {"linger", 0, 1e4}, {"point_size", 0.001, 1}, {"breaks", 1, 200}, {"branches", 0, 60}, {"straightness", 0, 1}, {"length", 0.01, 5},
     {"growth", 0.001, 100}, {"width", 0.0005, 0.2}, {"taper", 0, 1}, {"inset", 0, 0.5}, {"flicker", 0, 1}, {"area", 0, 3}, {"hollow", 0, 1}, {"detail", 32, 1024}},
    {{"points", 0, 500}, {"rough", 0, 1}, {"grain", 0.05, 4}, {"ease", 0, 1e4}, {"run", 0, 3}, {"spread", 0, 1}, {"size", 0.002, 1}, {"vary", 0, 0.95}, {"every", 0.5, 1e4}, {"stream", 0, 1}, {"speed", 0, 1}, {"gravity", 0, 0.1}, {"dissolve", 0, 1}, {"extend", 0, 10}, {"wobble", 0, 3}, {"density", 0, 100}, {"detail", 32, 1024}},
    {{"sources", 0, 2000}, {"size", 0.005, 1}, {"amount", 0, 100}, {"speed", 0, 1}, {"rise", 0, 10}, {"growth", 0, 20}, {"dissolve", 0.002, 1}, {"extend", 0, 5}, {"noise", 0, 1}, {"grain", 0.01, 2}, {"detail", 32, 512}},
};
}  // namespace

// "Name=x,y,z,cell,nx,ny,nz:data Name2=...", with everything but letters and digits of a name written as %20.
bool ParamSet::weightsNamed(const std::string& name, std::shared_ptr<const WeightMap>& out, std::string& err) const {
  for (const std::string& one : splitList(text("weights"), " ")) {
    const size_t eq = one.find('=');
    if (eq == std::string::npos) continue;
    std::string called;
    for (size_t i = 0; i < eq; ++i) {
      if (one[i] == '%' && i + 2 < eq) called += char(std::strtol(one.substr(i + 1, 2).c_str(), nullptr, 16)), i += 2;
      else called += one[i];
    }
    if (called == name) return !!(out = WeightMap::read(one.substr(eq + 1), err));
  }
  err = "there are no painted weights called '" + name + "'";
  return false;
}
// Finds the values of every effect that is switched on, once for all frames, and what is wrong with them.
bool ParamSet::prepareEffects(std::string& err) {
  lightning_.clear(), drip_.clear(), smoke_.clear(), reliefWeights_ = {};
  if (const std::string name = trim(text("relief_weights")); !name.empty() && !trim(text("mesh")).empty()) {
    if (!weightsNamed(name, reliefWeights_.map, err)) return err = "relief_weights: " + err, false;
    reliefWeights_.inverted = boolean("relief_weights_invert");
  }
  for (int k = 0; k < 3; ++k)
    for (int n = 1; n <= kMostEffects; ++n) {
      const EffectKind kind = EffectKind(k);
      const std::string own = effectName(kind, n);
      if (!states_.count(own) || !boolean(own)) continue;
      bool moves = false;
      for (const auto& [name, st] : states_) {
        EffectKind its;
        int which = 0;
        std::string setting;
        if (isEffect(name, its, which, setting) && its == kind && which == n) moves |= isAnimated(name);
      }
      int from = 0, to = 0;
      const std::string part = text(effectName(kind, n, "frames"));
      const bool only = parseFrameRange(part, from, to);
      if (!trim(part).empty() && !only) {
        err = effectName(kind, n, "frames") + ": expected a range like 20-60 (got '" + part + "')";
        return false;
      }
      // Fills a track, frame by frame if anything moves.
      auto fill = [&](auto& track, auto make, auto rate) {
        const int64_t frames = moves ? int64_t(end_) - start_ + 1 : 1;
        track.first = start_, track.of.clear(), track.sum.clear();
        track.of.reserve(size_t(frames));
        double sum = 0;
        for (int64_t f = 0; f < frames; ++f) {
          const ExprContext ctx = contextFor(double(start_ + f));
          for (const Range& r : kRanges[k])
            if (const double v = number(effectName(kind, n, r.name), ctx); !(v >= r.lo && v <= r.hi)) {
              err = (moves ? sfmt("frame %d: ", int(start_ + f)) : std::string()) + effectName(kind, n, r.name) + sfmt(" must be in [%g, %g]", r.lo, r.hi);
              return false;
            }
          auto value = [&](const char* name) { return number(effectName(kind, n, name), ctx); };
          auto& s = track.of.emplace_back();
          make(s, value, [&](const char* name) { return int(std::lround(std::clamp(value(name), -1e9, 1e9))); });
          s.on = true, s.part = only, s.from = from, s.to = to;
          if (moves) track.sum.push_back(sum += rate(s));
        }
        return true;
      };
      auto word = [&](const char* name) { return text(effectName(kind, n, name)); };
      Weights painted;
      if (const std::string name = trim(word("weights")); !name.empty()) {
        if (!weightsNamed(name, painted.map, err)) return err = effectName(kind, n, "weights") + ": " + err, false;
        painted.inverted = boolean(effectName(kind, n, "weights_invert"));
      }
      bool ok = true;
      if (kind == EffectKind::Lightning)
        ok = fill(lightning_[n], [&](LightningSettings& l, auto value, auto whole) {
          const std::string shape = word("shape");
          l.shape = shape == "point" ? FlashShape::Point : shape == "both" ? FlashShape::Both : FlashShape::Bolt;
          l.minLight = value("min"), l.maxLight = value("max"), l.rate = value("rate"), l.linger = value("linger"), l.flicker = value("flicker");
          l.pointSize = value("point_size"), l.breaks = whole("breaks"), l.branches = whole("branches"), l.straightness = value("straightness");
          l.length = value("length"), l.growth = value("growth"), l.width = value("width"), l.taper = value("taper");
          l.area = value("area"), l.hollow = value("hollow"), l.hidden = boolean(effectName(kind, n, "hidden")), l.inset = value("inset"), l.weights = painted;
          l.seed = whole("seed"), l.detail = whole("detail");
        }, [](const LightningSettings& l) { return l.rate; });
      else if (kind == EffectKind::Drip)
        ok = fill(drip_[n], [&](DripSettings& d, auto value, auto whole) {
          const std::string axis = word("axis");
          d.axis = axis[1] - 'x', d.up = axis[0] == '+';
          d.points = value("points"), d.spread = value("spread"), d.size = value("size"), d.vary = value("vary"), d.every = value("every"), d.stream = value("stream");
          d.speed = value("speed"), d.gravity = value("gravity"), d.dissolve = value("dissolve"), d.extend = value("extend"), d.wobble = value("wobble"), d.density = value("density"), d.rough = value("rough"), d.grain = value("grain");
          d.ease = value("ease"), d.run = value("run"), d.weights = painted;
          d.seed = whole("seed"), d.detail = whole("detail");
        }, [](const DripSettings& d) { return 1 / d.every; });
      else
        ok = fill(smoke_[n], [&](SmokeSettings& m, auto value, auto whole) {
          m.sources = value("sources"), m.size = value("size"), m.amount = value("amount"), m.speed = value("speed"), m.rise = value("rise"), m.growth = value("growth");
          m.dissolve = value("dissolve"), m.extend = value("extend"), m.noise = value("noise"), m.grain = value("grain"), m.weights = painted;
          m.seed = whole("seed"), m.detail = whole("detail");
        }, [](const SmokeSettings&) { return 1.0; });
      if (!ok) return false;
    }
  return true;
}

// All settings as numbers for one frame.
FrameParams ParamSet::evaluate(int frame) const {
  const ExprContext ctx = contextFor(frame);
  FrameParams p;
  p.frame = frame;
  p.power = number("power", ctx);
  p.iterations = number("iterations", ctx);
  p.bailout = number("bailout", ctx);
  p.thetaPhase = number("theta_phase", ctx);
  p.phiPhase = number("phi_phase", ctx);
  const State& jm = state("julia_mix");
  if (jm.source == kDefault && jm.keys.empty()) p.juliaMix = boolean("julia") ? 1.0 : 0.0;
  else p.juliaMix = number("julia_mix", ctx);
  p.juliaX = number("julia_x", ctx);
  p.juliaY = number("julia_y", ctx);
  p.juliaZ = number("julia_z", ctx);
  // Whole turns are dropped, so the last frame of a full spin is the same frame as the first.
  p.rotX = std::remainder(number("rotation_x", ctx), 360.0);
  p.rotY = std::remainder(number("rotation_y", ctx), 360.0);
  p.rotZ = std::remainder(number("rotation_z", ctx), 360.0);
  p.formula = text("formula") == "latitude" ? Formula::Latitude : Formula::Standard;
  const std::string trap = text("trap");
  p.trap = trap == "x"        ? TrapMode::PlaneX
           : trap == "y"      ? TrapMode::PlaneY
           : trap == "z"      ? TrapMode::PlaneZ
           : trap == "sphere" ? TrapMode::Sphere
                              : TrapMode::Origin;
  p.trapRadius = number("trap_radius", ctx);
  for (auto i = states_.lower_bound(kInputPrefix); i != states_.end() && i->first.rfind(kInputPrefix, 0) == 0; ++i)
    p.inputs.emplace_back(i->first.substr(kInputPrefix.size()), number(i->first, ctx));

  p.mesh.path = text("mesh");
  if (!p.mesh.path.empty()) {
    const std::string up = text("mesh_up"), fill = text("mesh_fill"), kind = text("relief"), profile = text("relief_profile"), side = text("relief_side"), holes = text("holes");
    p.mesh.up = up == "y" ? 1 : up == "z" ? 2 : 0;
    p.mesh.fill = fill == "solid" ? 1 : fill == "sheet" ? 2 : 0;
    p.mesh.thickness = number("mesh_thickness", ctx) / 100;
    p.mesh.rest = number("mesh_rest", ctx) - 1;
    p.freedom = number("freedom", ctx), p.meshLimit = number("mesh_limit", ctx);
    p.protectThin = boolean("protect_thin"), p.meshFit = boolean("mesh_fit");
    p.mandelbox = text("mesh_fractal") == "mandelbox";
    p.box = {number("box_scale", ctx), number("box_fold", ctx), number("box_inner", ctx), number("box_outer", ctx), number("box_iterations", ctx), std::remainder(number("box_turn", ctx), 360.0) * M_PI / 180,
             number("box_number", ctx), boolean("box_stretch"), number("box_depth", ctx) / 100};
    ReliefSettings& r = p.relief;
    r.kind = kind == "none" ? ReliefKind::None : kind == "mandelbrot" ? ReliefKind::Mandelbrot : kind == "burning_ship" ? ReliefKind::BurningShip : kind == "tricorn" ? ReliefKind::Tricorn : kind == "newton" ? ReliefKind::Newton : kind == "rings" ? ReliefKind::Rings : kind == "formula" ? ReliefKind::Formula : ReliefKind::Julia;
    r.power = number("relief_power", ctx);
    if (r.power == 0) r.power = r.kind == ReliefKind::Newton ? 3 : 2;
    r.iterations = number("relief_iterations", ctx);
    r.juliaX = number("relief_julia_x", ctx), r.juliaY = number("relief_julia_y", ctx);
    r.x = number("relief_x", ctx), r.y = number("relief_y", ctx), r.zoom = number("relief_zoom", ctx), r.turn = std::remainder(number("relief_turn", ctx), 360.0) * M_PI / 180;
    r.profile = profile == "terraces" ? ReliefProfile::Terraces : profile == "pattern" ? ReliefProfile::Pattern : ReliefProfile::Slopes;
    r.width = number("relief_width", ctx), r.steps = number("relief_steps", ctx);
    const std::string layout = text("relief_layout");
    p.reliefLayout = layout == "whole" ? ReliefLayout::Whole : layout == "uv" ? ReliefLayout::Own : layout == "separate" ? ReliefLayout::Separate : ReliefLayout::Around, p.reliefSeam = number("relief_seam", ctx);
    p.reliefTiles = number("relief_tiles", ctx), p.reliefWeights = reliefWeights_;
    r.repeat = int(std::lround(std::clamp(number("relief_repeat", ctx), -1e6, 1e6)));
    p.reliefNumber = number("relief_number", ctx), p.reliefSize = number("relief_size", ctx), p.reliefVary = number("relief_vary", ctx);
    p.reliefSeed = int(std::lround(std::clamp(number("relief_seed", ctx), -1e9, 1e9))), p.reliefTurned = boolean("relief_turned");
    p.reliefSide = side == "press" ? ReliefSide::Press : side == "both" ? ReliefSide::Both : ReliefSide::Raise;
    p.holes = holes == "even" ? 1 : holes == "faces" ? 2 : 0;
    p.holeNumber = int(std::lround(std::clamp(number("hole_number", ctx), -1e9, 1e9)));
    p.holeLevels = number("hole_levels", ctx), p.holeSize = number("hole_size", ctx), p.holeDepth = number("hole_depth", ctx), p.holeHollow = boolean("hole_hollow");
    p.meshAt = number("mesh_frame", ctx) - 1;
    if (meshFrames > 0) {
      if (text("mesh_after") == "repeat") p.meshAt -= std::floor(p.meshAt / meshFrames) * meshFrames;
      p.meshAt = std::clamp(p.meshAt, 0.0, double(meshFrames - 1));
      p.mesh.rest = std::clamp(p.mesh.rest, 0.0, double(meshFrames - 1));
    }
  }

  p.edge = number("edge", ctx);
  p.glowRadius = number("glow_radius", ctx);
  p.densityScale = number("density_scale", ctx);
  p.threshold = number("threshold", ctx);

  // Frames in which nothing of an effect is seen stay equal to each other, so repeated ones are baked only once.
  for (const auto& [n, track] : lightning_) p.lightning.push_back({n, track.at(frame), flashesAt(track, frame, start_, end_)});
  for (const auto& [n, track] : drip_) p.drip.push_back({n, track.at(frame), dropsAt(track, frame, start_, end_)});
  for (const auto& [n, track] : smoke_) p.smoke.push_back({n, track.at(frame), breathsAt(track, frame, start_, end_)});

  p.mergeEffects = boolean("merge_effects");

  p.resolution = int(std::lround(number("resolution", ctx)));
  p.voxelSize = number("voxel_size", ctx);
  std::string err;
  parseBounds(text("bounds"), p, err);
  p.cube = boolean("cube");
  p.padding = number("padding", ctx);
  p.scale = number("scale", ctx);

  parseGrids(text("grids"), p.grids, err);
  p.half = text("precision") != "float";
  p.zip = text("compression") != "none";
  p.zipLevel = int(std::lround(number("zip_level", ctx)));

  p.threads = int(std::lround(number("threads", ctx)));
  p.exactInterior = boolean("exact_interior");
  p.deSafety = number("de_safety", ctx);
  p.memoryLimitGB = number("memory_limit", ctx);
  return p;
}

// Checks everything that can be wrong before the first frame is baked.
bool ParamSet::finalize(std::string& err) {
  if (!parseFrameRange(text("frames"), start_, end_)) {
    err = "frames: expected a frame or a range like 1-120 (got '" + text("frames") + "')";
    return false;
  }
  step_ = std::max(1, int(std::lround(number("step", ExprContext{}))));
  fps_ = number("fps", ExprContext{});
  if (!(fps_ > 0)) {
    err = "fps must be > 0";
    return false;
  }
  if (number("zip_every", ExprContext{}) < 0 || !(number("zip_every_gb", ExprContext{}) >= 0)) {
    err = "zip_every and zip_every_gb must be >= 0 (0 = off)";
    return false;
  }
  {
    FrameParams tmp;
    if (!parseBounds(text("bounds"), tmp, err)) return false;
    if (!parseGrids(text("grids"), tmp.grids, err)) return false;
  }
  if (!prepareEffects(err)) return false;
  // Validate every frame so a bad expression fails now, not at frame 97.
  for (int f : frameList()) {
    const FrameParams p = evaluate(f);
    auto bad = [&](const char* what) {
      err = sfmt("frame %d: %s", f, what);
      return false;
    };
    auto finite = [](double v) { return std::isfinite(v); };
    if (!finite(p.power) || p.power < 1.0 || p.power > 32.0) return bad("power must be in [1, 32]");
    if (!finite(p.iterations) || p.iterations < 1.0 || p.iterations > 500.0)
      return bad("iterations must be in [1, 500]");
    if (!finite(p.bailout) || p.bailout < 1.05 || p.bailout > 1000.0) return bad("bailout must be in [1.05, 1000]");
    if (!finite(p.thetaPhase) || !finite(p.phiPhase)) return bad("phases must be finite");
    if (!finite(p.juliaMix) || !finite(p.juliaX) || !finite(p.juliaY) || !finite(p.juliaZ))
      return bad("julia values must be finite");
    if (!finite(p.rotX) || !finite(p.rotY) || !finite(p.rotZ)) return bad("rotation values must be finite");
    if (!finite(p.trapRadius)) return bad("trap_radius must be finite");
    for (const auto& [name, v] : p.inputs)
      if (!finite(v)) return bad(("the input " + name + " must be finite").c_str());
    if (!p.mesh.path.empty()) {
      if (!finite(p.freedom) || p.freedom < 0 || p.freedom > 1) return bad("freedom must be in [0, 1]");
      if (!finite(p.meshLimit) || p.meshLimit < 0 || p.meshLimit > 50) return bad("mesh_limit must be in [0, 50] %");
      auto within = [&](double v, double lo, double hi) { return finite(v) && v >= lo && v <= hi; };
      const MandelboxSettings& m = p.box;
      if (!within(m.scale, 1.2, 5) && !within(m.scale, -5, -1.1)) return bad("box_scale must be in [1.2, 5] or [-5, -1.1]");
      if (!within(m.iterations, 0, 60)) return bad("box_iterations must be in [0, 60]");
      if (!within(m.number, 1, 32)) return bad("box_number must be in [1, 32]");
      if (!within(m.depth, 0, 1)) return bad("box_depth must be in [0, 100] %");
      if (!within(m.fold, 0.2, 3)) return bad("box_fold must be in [0.2, 3]");
      if (!within(m.inner, 0.01, 3)) return bad("box_inner must be in [0.01, 3]");
      if (!within(m.outer, 0.01, 3)) return bad("box_outer must be in [0.01, 3]");
      if (!finite(m.turn)) return bad("box_turn must be finite");
      const ReliefSettings& r = p.relief;
      if (!within(p.reliefNumber, 0, 2000)) return bad("relief_number must be in [0, 2000]");
      if (!within(r.repeat, 1, 16)) return bad("relief_repeat must be in [1, 16]");
      if (!within(p.reliefSeam, 0, 50)) return bad("relief_seam must be in [0, 50] %");
      if (!within(p.reliefTiles, 0.1, 100)) return bad("relief_tiles must be in [0.1, 100]");
      if (!within(p.reliefSize, 0.05, 10)) return bad("relief_size must be in [0.05, 10]");
      if (!within(p.reliefVary, 0, 0.95)) return bad("relief_vary must be in [0, 0.95]");
      if (!within(r.width, 0.002, 5)) return bad("relief_width must be in [0.002, 5]");
      if (!within(r.steps, 1, 100)) return bad("relief_steps must be in [1, 100]");
      if (!within(r.power, 1.1, 32)) return bad("relief_power must be 0 or in [1.1, 32]");
      if (!within(r.iterations, 1, 5000)) return bad("relief_iterations must be in [1, 5000]");
      if (!within(r.juliaX, -10, 10) || !within(r.juliaY, -10, 10)) return bad("relief_julia_x and relief_julia_y must be in [-10, 10]");
      if (!within(r.x, -100, 100) || !within(r.y, -100, 100)) return bad("relief_x and relief_y must be in [-100, 100]");
      if (!within(r.zoom, 0.01, 1e9)) return bad("relief_zoom must be in [0.01, 1e9]");
      if (!finite(r.turn)) return bad("relief_turn must be finite");
      if (!within(p.holeNumber, 1, 20000)) return bad("hole_number must be in [1, 20000]");
      if (!within(p.holeLevels, 0, 10)) return bad("hole_levels must be in [0, 10]");
      if (!within(p.holeSize, 0, 1)) return bad("hole_size must be in [0, 1]");
      if (!within(p.holeDepth, 0.1, 50)) return bad("hole_depth must be in [0.1, 50] %");
      if (!finite(p.meshAt) || !finite(p.mesh.rest)) return bad("mesh_frame must be finite");
      if (!finite(p.mesh.thickness) || p.mesh.thickness <= 0 || p.mesh.thickness > 0.5) return bad("mesh_thickness must be in (0, 50] %");
    }
    if (!finite(p.edge) || p.edge < 0 || p.edge > 64) return bad("edge must be in [0, 64] voxels");
    if (!finite(p.glowRadius) || p.glowRadius <= 0) return bad("glow_radius must be > 0");
    if (!finite(p.densityScale) || p.densityScale < 0) return bad("density_scale must be >= 0");
    if (!finite(p.threshold) || p.threshold < 0 || p.threshold >= 1) return bad("threshold must be in [0, 1)");
    if (p.resolution < 8 || p.resolution > 16384) return bad("resolution must be in [8, 16384]");
    if (!finite(p.voxelSize) || p.voxelSize < 0) return bad("voxel_size must be >= 0");
    if (!finite(p.padding) || p.padding < 0) return bad("padding must be >= 0");
    if (!finite(p.scale) || p.scale <= 0) return bad("scale must be > 0");
    if (p.zipLevel < 0 || p.zipLevel > 9) return bad("zip_level must be in [0, 9]");
    if (p.threads < 0) return bad("threads must be >= 0");
    if (!finite(p.deSafety) || p.deSafety <= 0 || p.deSafety > 1) return bad("de_safety must be in (0, 1]");
    if (!finite(p.memoryLimitGB) || p.memoryLimitGB <= 0) return bad("memory_limit must be > 0");
  }
  for (const auto& [name, st] : states_) {
    if (!st.keys.empty() && st.expr && !st.expr->isConstant() && st.source != kDefault)
      warnings.push_back(name + " has both an expression and keyframes; the keyframes win");
  }
  return true;
}

std::vector<int> ParamSet::frameList() const {
  std::vector<int> f;
  for (int i = start_; i <= end_; i += step_) f.push_back(i);
  return f;
}

std::string ParamSet::outputPattern() const {
  std::string out = text("output");
  if (out.empty()) out = isAnimation() ? "mandelbulb_####.vdb" : "mandelbulb.vdb";
  if (toLower(out).size() < 4 || toLower(out).substr(out.size() - 4) != ".vdb") out += ".vdb";
  if (isAnimation() && out.find('#') == std::string::npos) out.insert(out.size() - 4, "_####");
  return out;
}

// Puts the frame number in place of the # signs.
std::string framePath(const std::string& pat, int frame) {
  std::string out;
  for (size_t i = 0; i < pat.size();) {
    if (pat[i] == '#') {
      size_t j = i;
      while (j < pat.size() && pat[j] == '#') ++j;
      const int width = int(j - i);
      out += frame < 0 ? sfmt("-%0*d", width, -frame) : sfmt("%0*d", width, frame);
      i = j;
    } else {
      out += pat[i++];
    }
  }
  return out;
}

std::string ParamSet::outputPath(int frame) const { return framePath(outputPattern(), frame); }

std::string ParamSet::outputStem() const {
  const std::string pat = outputPattern();
  std::string base = baseName(pat);
  base = base.substr(0, base.size() - 4);  // drop .vdb
  std::string stem;
  for (char c : base)
    if (c != '#') stem += c;
  while (!stem.empty() && (stem.back() == '_' || stem.back() == '.' || stem.back() == '-')) stem.pop_back();
  if (stem.empty()) stem = "mandelbulb";
  const std::string dir = dirName(pat);
  return (dir == "." ? "" : dir + "/") + stem;
}

std::string ParamSet::reportPath() const { return outputStem() + "_report.csv"; }

std::string ParamSet::zipPath(int firstFrame, int lastFrame) const {
  const std::string pat = baseName(outputPattern());
  const size_t a = pat.find_last_of('#');
  size_t b = a;
  while (b != std::string::npos && b > 0 && pat[b - 1] == '#') --b;
  const int width = a == std::string::npos ? 4 : int(a - b + 1);
  return outputStem() + sfmt("_%0*d-%0*d.zip", width, firstFrame, width, lastFrame);
}

bool ParamSet::isAnimated(const std::string& name) const {
  const State& st = state(name);
  if (!st.spec->animatable) return false;
  if (std::string(st.spec->group) == "Mesh" && text("mesh").empty()) return false;
  if (name == "mesh_frame" && meshFrames == 1) return false;
  EffectKind kind;
  int which = 0;
  std::string setting;
  if (isEffect(name, kind, which, setting) && !boolean(effectName(kind, which))) return false;
  if (!st.keys.empty()) {
    const double v0 = st.keys.front().value->eval(contextFor(st.keys.front().frame));
    for (const auto& k : st.keys)
      if (k.value->eval(contextFor(k.frame)) != v0 || !k.value->isConstant()) return isAnimation();
    return false;
  }
  return st.expr && !st.expr->isConstant() && isAnimation();
}

std::vector<std::string> ParamSet::animatedNames() const {
  std::vector<std::string> out;
  for (const auto& s : kSpecs)
    if (isAnimated(s.name)) out.push_back(s.name);
  // Further effects and the inputs of formula files.
  for (const auto& [name, st] : states_)
    if (std::none_of(kSpecs.begin(), kSpecs.end(), [&, &own = name](const ParamSpec& s) { return own == s.name; }) && isAnimated(name)) out.push_back(name);
  return out;
}

// A value as it was written, for the list at the start.
std::string ParamSet::describe(const std::string& name) const {
  const State& st = state(name);
  if (!st.keys.empty()) {
    std::string s = "keys ";
    for (size_t i = 0; i < st.keys.size(); ++i) {
      const auto& k = st.keys[i];
      if (i) s += ", ";
      s += fmtNum(k.frame) + "→" + fmtNum(k.value->eval(contextFor(k.frame)));
      if (i + 1 < st.keys.size() && k.interp != Interp::Linear) s += std::string(" (") + interpName(k.interp) + ")";
    }
    return s;
  }
  if (st.expr && !st.expr->isConstant()) {
    const std::string& s = st.expr->text();
    return "= " + (s.size() <= 110 ? s : s.substr(0, 100) + sfmt("… (%zu characters)", s.size()));
  }
  if (st.expr) return fmtNum(st.expr->eval(ExprContext{}));
  return st.raw;
}

// The help text, made from the table above.
void ParamSet::printHelp(bool full) {
  std::printf(
      "Mandelbulb -> OpenVDB volume generator %s\n\n"
      "USAGE\n"
      "  quasivol bake [options]                  render one frame with the given parameters\n"
      "  quasivol bake -c SETTINGS.txt [options] render an animation described in a settings file\n\n"
      "COMMON OPTIONS\n"
      "  -c, --config FILE     load parameters and keyframes from FILE (command-line options win)\n"
      "  -o, --output PATH     output .vdb (use #### for frame numbers in animations)\n"
      "  -r, --resolution N    voxels across the longest side (default 512)\n"
      "  -p, --power X         Mandelbulb exponent (default 8)\n"
      "  -i, --iterations X    iteration levels (default 12)\n"
      "  -f, --frames A-B      frame range for animations\n"
      "      --frame N         render only frame N of an animation (for previews)\n"
      "  -j, --threads N       worker threads (default: all cores)\n"
      "      --estimate        print the size / RAM / time estimate and exit without rendering\n"
      "      --half | --float  storage precision (default half)\n"
      "      --julia           Julia mode\n"
      "  -q, --quiet           only print errors and the final summary\n"
      "  -v, --verbose         print extra detail for every stage\n"
      "      --no-color        disable ANSI colours\n"
      "  -h, --help            this help;  --help-params lists every parameter in detail\n\n"
      "Every parameter below can be given as --name value (or --name=value) and in a config file as\n"
      "'name = value'. Parameters marked [anim] accept expressions of frame, t (0..1 over the range),\n"
      "time (seconds), start, end, fps, e.g.  power = 2 + 10*t  and can be keyframed in config files:\n"
      "  key 1   power 2   ease-in-out\n"
      "  key 120 power 12\n"
      "or anywhere with keys(), one 'frame value [mode]' per keyframe (the graph editor writes these):\n"
      "  --power 'keys(1 8, 90 8 smooth, 150 5)'\n"
      "  modes: linear constant smooth, bezier X1 Y1 X2 Y2 (the two handles), and sine quad cubic quart quint\n"
      "  expo circ back bounce elastic with -in, -out or -in-out; last entry 'extend linear|cycle' is optional\n\n",
      kVersion);
  for (const char* g : kGroups) {
    std::printf("%s\n", toLower(g) == "fractal" ? "FRACTAL" : toLower(g) == "mesh" ? "FRACTALIZE A MESH" : toLower(g) == "density" ? "DENSITY & EXTRA GRIDS"
                                                         : toLower(g) == "volume"    ? "VOLUME"
                                                         : toLower(g) == "output"    ? "OUTPUT"
                                                         : toLower(g) == "animation" ? "ANIMATION"
                                                                                     : "PERFORMANCE");
    for (const auto& s : kSpecs) {
      if (std::string(s.group) != g) continue;
      std::string head = std::string("  ") + s.name;
      if (s.type == PType::Choice) head += std::string(" <") + s.choices + ">";
      std::string def = s.def[0] ? s.def : "(auto)";
      std::printf("%-34s default %-10s%s\n", head.c_str(), def.c_str(), s.animatable ? " [anim]" : "");
      if (full) {
        std::printf("      %s\n", s.help);
        if (s.aliases[0]) std::printf("      aliases: %s\n", s.aliases);
      }
    }
    std::printf("\n");
  }
  if (full) {
    std::printf("EXPRESSION FUNCTIONS\n  %s\n  constants: pi tau e\n\n", exprFunctionList());
    std::printf("KEYFRAME INTERPOLATION (applies from that key to the next)\n"
                "  linear (default), constant, ease-in, ease-out, ease-in-out, smooth, smoother, sine, spline\n\n");
  } else {
    std::printf("Run with --help-params for a description of every parameter.\n");
  }
}

}  // namespace mb
