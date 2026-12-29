# The guide

[Install](#install) · [First steps](#first-steps) · [The window](#the-window) · [Fractal](#the-fractal-page) ·
[Your own code](#the-code-page) · [Fractalize a mesh](#fractalize-a-mesh) · [Lightning](#lightning) · [Drip](#drip) · [Smoke](#smoke) · [Weight painting](#weight-painting) · [Animation](#animation) · [Timeline](#the-timeline) · [Rotation and the cube](#rotation-and-the-cube) ·
[Baking](#baking) · [Export as a mesh](#export-as-a-mesh) · [Scene](#the-scene-page) ·
[Shading](#the-shading-page) · [Rendering](#the-render-page) · [Files](#projects-and-files) ·
[Blender and Maya](#blender-and-maya) · [Settings and undo](#settings-shortcuts-and-undo) ·
[Warnings](#warnings) · [Commands](#without-the-window) · [Offline](#offline-and-private) · [Problems](#when-something-goes-wrong)

## Install

Get the file for your system from the [newest release](https://github.com/JustADudeWhoLikesCode/quasivol-studio/releases/latest).

* **Mac**: open the `.dmg` and drag the app onto Applications. It isn't signed by a registered developer, so macOS stops it the first
  time. If you trust it, choose **Open Anyway** under System Settings > Privacy & Security.
* **Windows**: open the `.exe`. If Windows warns you, choose **More info > Run anyway**. The app is then in the Start menu, and can be
  removed under Settings > Apps.
* **Linux**: allow the `.AppImage` to run (in its Properties, or with `chmod +x`) and open it. It needs no installation. On Debian and Ubuntu
  you can install the `.deb` instead, with `sudo apt install ./quasivol-studio_*.deb`; it adds the app to your menu.

You can also [build it yourself](../README.md#build).

On Linux and Windows the window is drawn by Edge, Chrome or Chromium, apart from your own tabs and settings; without one of them it is a page in your browser. Closing it ends the program.

### Update

Get the new file and open it as before; it replaces the old version. Your projects and settings stay.

On Linux, a version you built and installed with `install.sh` stays beside the `.deb`, and the menu may still open it. The app offers to remove it when
it starts. You can also do it yourself: `bash ~/.local/lib/quasivol-studio/install.sh --remove`, then open a new terminal.

If you built the app yourself, get the newest version in your `quasivol-studio` folder and build it again:

```sh
git checkout main && git pull && make app
```

Then install it again: on Linux `dist/quasivol-studio/install.sh`, on a Mac drag the new app into Applications. On Windows
use `.\build.ps1 -Package` in place of `make app`.

## First steps

The five icons beside the side panel are the steps, from top to bottom. (A sixth, for [your own code](#the-code-page), is hidden until you ask for it.)

1. **Fractal**: the app starts with a Mandelbulb. Move **Power** and watch the sketch. **Volume** above the picture shows the
   real thing at low resolution, with light.
2. **Bake**: press **Bake** and choose where to save. This makes the volume in full detail.
3. **Scene**: move the lights and the camera. You can also leave them as they are.
4. **Shading**: choose a **Ready-made** material.
5. **Render**: press **Render the image** and choose a folder.

**File > Save** keeps everything as a `.quasi` project. You can go back to any page at any time.

The **Examples** menu has nine projects to play with. They are opened as copies, so you can't break them.

## The window

Five steps, from top to bottom: **Fractal** (the shape), **Bake** (the volume file), **Scene** (objects, lights, camera), **Shading** (the material)
and **Render** (images). Their icons stand beside the side panel; rest the pointer on one to read its name. A check mark on **Bake** means
that the file is up to date. The button at the foot of the side panel leads to the next step.

* The last icon, below the line, is **Scene Config** (`Alt + S`): what belongs to the whole project, such as the frame rate and what to pack.
* A checkbox beside a setting switches it on or off and keeps its value. What doesn't apply right now is grey.
* Above the picture is the **live view bar** with what the picture itself is drawn with: in *Sketch* how sharp the sketch is, in *Volume* the resolution, the samples, *Remove noise*,
  the size of the draft and the device. **More…** opens all of them on the Render page. **View > Hide the live view settings** (`Shift + Alt + L`) hides the bar.
* Below the picture are three editors: **Timeline** (`Alt + T`), **Graph editor** (`Alt + G`) and **Material nodes** (`Alt + W`). Click a name to open or close it.
* Tick **Advanced** in a panel to see all of its settings. `Alt + A` does it for all panels.
* Drag the lines between the parts to resize them; the sizes are remembered. **View > Reset the panel sizes** undoes that.
* At the top right is the project's name and whether it is **Saved** or **Not saved**. Click that to save. Undoing back to what is in the file counts as saved again.
* **View > Edit overlay** (`Shift + Alt + E`) shows after every edit what changed, from which value to which, and how long it took. See [below](#the-edit-overlay).
* Rest the pointer on a setting, a box or a button to read what it does. *Edit > Settings > Look* sets how soon.
* **Help > Search settings** (`Ctrl + F`, on a Mac `Cmd + F`) finds every setting and command, also by other words, and takes you there.
* The **spacebar** plays and pauses, whatever you clicked last. Only in a text field it writes a space.
* Drag in the picture to turn it, scroll to zoom, and drag with `Shift` or the right button to move it.

## The Fractal page

**Source** says where the fractal comes from: *Made in the app*, or *A code file*: a program in C++, Python or Lean 4.

| Setting | |
| --- | --- |
| **Fractal** | the Mandelbulb, or a Julia set. *Mandelbulb to Julia* (Advanced) goes smoothly from one to the other |
| **Power** | the exponent; 8 is the classic. Whole numbers from 2 to 16 are fastest |
| **Detail (iterations)** | more gives finer detail, and needs a higher resolution to show it. Fractions blend smoothly |
| **Twist, Fold** | twist the shape around its axis, or fold it from pole to pole (phi and theta); good for animation |

With **a code file**, choose an included one or open [your own](#the-code-page).

* **Inputs of the file**: the values that a file asks for appear as settings, with sliders and keyframes, like the inputs of a node group
  in Blender. The included *Mandelbox* shows it. [How to declare them](KERNELS.md#inputs).
* **Autoupdate** runs your file again whenever it changes, for example when you save it in another editor. It is off at first. Without it the
  app only says that the file has changed; **Run it again** takes the new version.
* Only the settings that a formula reads are shown.

A Julia set can fall apart into dust. If it looks thin or full of holes, use fewer iterations, or other Julia numbers.

## The Code page

Here you write, import and run formulas of your own in Python, C++ or Lean 4. The page is hidden at first:
**File > Run custom programming** (`Shift + Alt + C`) puts it between *Fractal* and *Bake*, where it stays until you choose
**File > Hide the Code page**.

![A formula in Python, and the fractal it makes](images/code.jpg)

1. Press **New…** and start from an included formula, or **Import…** a `.py`, `.cpp` or `.lean` file. You can also drop a file on the page.
2. Press **▶ Run** (`Ctrl + Enter`, on a Mac `Cmd + Enter`). The formula is saved and the picture on the right shows what it makes.
3. Change something and run it again. *Values* in the side panel has the settings that the formula reads.
4. When you like it, go on to **Bake**.

* **A mistake** is marked at its line, with what went wrong below. **Stop** ends a formula that never finishes. What it prints is shown there too.
* **Files**: a new formula is kept in the app's own folder; **Save as…** in the side panel puts it where you like. An imported file is
  edited where it is. The included formulas never change: typing in one makes a copy of your own. Text that isn't saved is still there after a restart.
* **Safety**: a formula is a program with your permissions. One that wasn't written here is only run after you say yes, and
  you are asked again when another program has changed it. Read it first.
* *Editor* in the side panel sets the text size, and *Run by itself after a pause*.
* Find and replace, comments, moving lines and more have [shortcuts](SHORTCUTS.md).

What a formula gets and answers is in [Your own formulas](KERNELS.md).

## In-House Effects

Effects that come with the app. *Lightning*, *Drip* and *Smoke* are on the **Bake** page; the checkbox in a heading switches one on. *Fractalize a mesh* makes the shape itself, so
it is on the **Fractal** page.

The first three work alike:

* **Several of a kind** can be stacked, as with Blender's modifiers: *+ Add* puts another one below, with its own settings, color and frames. The buttons in a heading
  move it up or down, copy it or remove it.
* **Only in a part**, **From frame**, **To frame** keep an effect within these frames. Without it, it runs through the whole animation. Smoke that left before the last frame still dissolves after it.
* **Keyframes**: values with a ◇ can be animated, such as the flashes per frame or the amount of smoke. A drop, flash or puff keeps the size and speed it was born with.
* **Comes from** says where on the fractal: everywhere, or only where you [painted weights](#weight-painting).
* **Arrangement**: another number gives other places and moments. The same number always gives the same ones.
* This app draws them at once, without a bake.
* **Merge drips and smoke into the fractal** (on): a bake puts them into the fractal's own `density`, so that Blender, Maya and every other program show them without any setup. They take the
  fractal's material. Drips add little to a file; smoke fills a lot of space and can make it several times larger. Off, each gets a grid of its own (`drip`, `drip2`, `smoke`, …) with its
  own, coarser voxels, and smoke keeps its color. Lightning always has its own grid, `lightning`.
* After changing an effect, bake again to have it in the files.

## Fractalize a mesh

![The Sierpinski carpet laid all around four meshes: the waving starfish of the examples, the letter O, a ring and a monkey head](images/fractalize.jpg)

Lays flat fractals on a mesh as a relief, and cuts the holes of Sierpinski triangles into it. Meshes made of boxes can become a [Mandelbox](#as-a-mandelbox). The mesh keeps its form. If it
moves, the fractal moves with it, because it sticks to the surface. It works on every shape, also on one with holes through it, like a ring or the letter O. With
[painted weights](#weight-painting) the relief and the holes go only where you want them.

![The Fractalize panel on the Fractal page, with the letter O, and the live view bar above the picture](images/fractalize-page.jpg)

To see one first, open **Examples > Fractal starfish**. For your own, go to *Fractalize a mesh* on the **Fractal** page, or press
`Alt + I`, and choose

* **Choose a mesh…** for a single file. If it is a `.blend` with several objects, you choose one. Every frame is taken with all
  modifiers. Your file is only read, never changed.
* **Choose a folder of frames…** for one file per frame, numbered like `mesh_001.obj`, `mesh_002.obj`.

| Files | |
| --- | --- |
| OBJ, STL, PLY, glTF (`.gltf`, `.glb`) | are read directly. glTF with its skeletons, shape keys and moving objects |
| `.blend`, FBX, Alembic, USD, Collada | are read by Blender, which must be installed. Newer versions of Blender no longer read Collada |

| Setting | |
| --- | --- |
| **Relief** | which flat fractal: *Sierpinski carpet* (the first one a new mesh gets), *Newton*, *Julia set*, *Mandelbrot set*, *Burning ship* or *Tricorn*; *None*; or **Your formula or code**, which uses the Shape panel or [a program of yours](#the-code-page) in Python, C++ or Lean |
| **Placed** | *All around, without seams* (the usual one) shows the fractal as seen from the front, the side and above, repeated and mirrored, so it has no edge; every place shows the view it faces most, and between two views the higher relief wins. It works on every mesh. *Many, side by side* lays small ones next to each other. *One, wrapped like a ball* lays one fractal around the whole mesh; a mesh with a hole through it can't be wrapped like that and gets *all around* instead. *One, by the mesh's UV map* follows the UV map in the file; along its cuts the relief fades out |
| **Height** | how far the relief may move the surface. 0 is the mesh itself, 1 reshapes it strongly. It never goes beyond that, in any frame |
| **How many**, **Size of each** | for *side by side*: more of them are smaller, so that they still fit |
| **Times across** | for *all around*: how many times the fractal fits across the mesh. More makes it smaller and finer |
| **Repeated around** | for *wrapped like a ball*: how often the fractal is repeated on its way around |
| **Width of the lines**, **Power**, **Form X and Y** | the look of the flat fractal itself. Which of them are shown depends on the relief |
| **Direction** | stands out of the mesh, is cut into it, or both |
| **Holes** | *Spread evenly* cuts large Sierpinski triangles all over the mesh. *One in every triangle* suits meshes with few triangles |
| **Where it goes** | *Everywhere*, or only where a group of weights is painted. The relief fades out with the paint, and holes are cut where it is more than half. **Paint where it goes…** opens the brush; *Where nothing is painted* turns it around |

*All around* suits every form. *Side by side* follows long arms and legs most closely. *Wrapped like a ball* looks best on round forms without holes through them.
The Sierpinski carpet covers a mesh most evenly: laid all around, it fills the whole surface with round hollows of every size. Julia and Mandelbrot sets are filled, so they make flat plateaus; Newton has the finest lines.
Details smaller than a voxel are smoothed away instead of becoming noise, so a higher resolution shows more of them.

**Advanced** has more, among them: terraces instead of slopes, zoom, detail and turning of the flat fractal, sizes that differ, the exact
height in percent, the thickness of open meshes, and the speed of the mesh's animation (*Frame of the mesh*: `frame/2` is half as fast).
Settings with a ◇ can be animated, so a relief can slowly grow out of the mesh: animate Height from 0 to 1.

For colors, store *steps (iteration)* on the Bake page and use that grid on the Shading page. The starfish example does.

Projects from versions before 0.1.3 open with the closest of the new reliefs; *Fractal skin*, *Small copies* and *Sponge* are gone.

**How the pattern follows.** Mostly the mesh has the same points in every frame, and the pattern follows each of them. Some
modifiers, such as Boolean, make other points in every frame. Then the pattern follows the object as it is before these
modifiers. In a folder of files whose points change there is no such help: the pattern then only follows the mesh as a whole.

A project carries a mesh that came out of a Blender file, so it also opens on a computer without Blender. After changing the
file, press **Read it again**.

### As a Mandelbox

![A cube, a staircase and a letter filled with Mandelboxes](images/mandelbox.jpg)

For closed meshes whose faces are rectangles, or have only right angles, such as a cube, a staircase, a building or a letter: choose **Kind > Mandelbox**. The app cuts the
mesh into boxes and fills each with a Mandelbox of exactly that size, so the mesh keeps its form. It may lie at any angle, and it may move. Parts with other
faces stay as they are, and a mesh without any box can't be used.

| Setting | |
| --- | --- |
| **Scale of the Mandelbox** | its character. 2 is the classic one and nearly closed, 2.5 to 3 opens gaps, -1.5 is massive and round |
| **Detail of the boxes** | how often the formula repeats. 0 is the mesh itself |
| **How deep it goes** | 100 % goes through to the middle, less leaves a solid core |
| **Boxes side by side** | more and smaller ones along the shortest side of each part |
| **Stretch to long parts** | one long Mandelbox instead of several in a row |
| **Advanced** | where the formula folds space, the two spheres it uses, and a turn in each step |

## Lightning

Random flashes of light in the volume: points, or bolts that branch and grow. Switch on **Lightning** under [In-House Effects](#in-house-effects), give the
scene some frames, and press the spacebar.

![Two lightning effects in the Thunderhead example: bolts around the cloud, and a glow hidden inside](images/lightning.jpg)

| Setting | |
| --- | --- |
| **Kind of flash** | bolts, points, or both |
| **Weakest**, **Strongest flash** | each flash gets a random brightness between the two |
| **Flashes per frame** | 0.5 gives one in every second frame on average: the number times the frames is how many there are, and each starts at a random frame |
| **Lingers for** | how long a flash takes to fade after it is complete |
| **Size of a point** | for points |
| **Breaks**, **Straightness** | how often a bolt changes direction, and how little it strays |
| **Branches**, **Bolt length**, **Growth speed** | how a bolt spreads. A speed of 0.5 means half the fractal's size per frame |
| **Bolt thickness**, **Taper** | how thick a bolt is at its start, and how thin its end gets |
| **Hidden in the fractal** | bolts stay inside, so they only shine through from within. **Bounds inset** keeps them farther from the surface |

## Drip

The fractal drips. The liquid is made of its own material. It gathers on the surface, runs along it to the lowest edges, swells there, and falls.

![Drops run off a Mandelbulb while smoke leaves its surface](images/drip-smoke.jpg)

| Setting | |
| --- | --- |
| **Drips towards** | down, up or to any side |
| **Drip points**, **Spread out** | from how many places it drips. One point gives a single large drip, many with *Spread out* at 1 a fine curtain; at 0 everything runs to the lowest point |
| **Drop size**, **Smaller drops** | how wide the drops are, and how much smaller some of them |
| **A drop every** | how many frames pass until a place lets go of the next one |
| **Drops to stream** | 0 gives single drops, 1 an unbroken stream, and between them the drops draw threads |
| **Falling speed**, **Gets faster by** | how fast a drop leaves, and how much gravity pulls |
| **Eases in and out** | with *Only in a part*: over how many frames the dripping swells at the start and dries up at the end. They are part of its frames: with 20 to 60 and 10, it swells until 30, runs dry from 50, and nothing is left after 60 |
| **Rough surface**, **Size of the bumps** | bumps on the liquid like those of the fractal. Switched off, the drops are smooth |
| **Runs along the surface** | how far it runs before it falls, in lengths of the volume. Switched off, it falls where it starts |
| **Dissolves by** | the part of a drop that turns into air in every frame. Switched off, drops never dissolve |
| **Longer box** | makes room on that side, in lengths of the volume. Drops fade before its end |

On a fractal that changes, each stream keeps its way through the whole animation and follows the surface as it moves. The way comes from the fractal's shape on the whole, which the app
takes from up to 16 frames. Where the fractal shrinks away or grows over it, the liquid stops. Smoke keeps its places in the same way.

## Smoke

Smoke leaves the surface straight outwards, everywhere or from a few places.

| Setting | |
| --- | --- |
| **Smoke sources**, **Size of a source** | from how many places it comes, and how wide it is there |
| **Amount of smoke**, **Smoke speed** | how thick it is, and how fast it leaves. The air slows it down |
| **Also rises**, **Widens** | goes up like warm air, and gets wider and thinner on its way |
| **Torn wisps** | noise that tears the smoke into threads |
| **Smoke dissolves by** | the part that is lost in every frame. Low values give long plumes |
| **Larger box** | makes room on every side, in lengths of the volume |

## Weight painting

Says with a brush where drips, lightning and smoke come from, and where the relief and the holes of a [Fractalized mesh](#fractalize-a-mesh) go. Weights are numbers from 0 to 1 on the
surface: at 1 an effect starts as often as it can, at 0 never.

![Weight painting on a Mandelbulb](images/weight-paint.jpg)

Press **Paint weights…** in an effect on the Bake page, **Paint where it goes…** under *Fractalize a mesh*, or right-click the fractal and choose **Paint weights…** (`Shift + Alt + W`). Then paint with the left button. The first stroke
makes a group of weights, and the effect uses it. **Done** or `Esc` leads back.

| | |
| --- | --- |
| **Draw**, **Blur**, **Average**, **Smear**, **Gradient**, **Sample** | the tools, on the left of the picture |
| `Ctrl/⌘`, `Shift` | take away instead of adding, and blur, as long as you hold them |
| `F`, `Shift + F`, `Ctrl/⌘ + F` | size, strength and weight, with the mouse or a typed number |
| **Blend**, **Falloff**, **Builds up**, pen pressure | how a stroke works |
| **Mirror across** X, Y, Z | paints the other side too |
| **Only what faces you**, **Paint through the fractal** | what the brush reaches |
| **Whole fractal** | fill, clear, invert, smooth, by height, direction or noise, levels, and copying one half to the other |
| **Used by** | which effects start where these weights are, and whether the relief goes there |

Drag beside the fractal, or with the right button, to move the view. A project can have several groups. Weights belong to a fractal that stands still: they stay in their places in
space, also if the shape changes later. For a Fractalized mesh that moves, they belong to its pose in *Pattern made for frame*, and the relief follows the surface from there. Bake again after painting to give the effects to Blender and Maya; this app shows them at once.

## Animation

The quickest way: open the **Graph editor** below the picture, choose a setting under *Make a setting move*, type two values and
press **Make it move**. Or

* go to a frame, change a value, and click its **◇** to keep it as a keyframe; or
* press **ƒ** and type a formula, such as `2 + 10*t` or `30*sin(tau*t)`. `t` runs from 0 to 1, `time` is in seconds, `frame` is the
  frame number. Usual functions such as `sin`, `abs`, `min`, `max` and `clamp` work.

The small curve beside a moving setting opens it in the graph editor.

**A value only counts once its ◇ is clicked**, as in Blender. If you type a number for a setting that moves and then go to another frame or
play, the number is gone. The color tells how a setting stands:

| Color | |
| --- | --- |
| none | it doesn't move |
| green | it moves, without a keyframe at this frame |
| yellow | there is a keyframe at this frame. Click **◆** to remove it |
| orange | changed, but not kept yet. Click to keep it |

Objects, lights and the camera are animated the same way on the Scene page.

### Scene Config

![The timeline and Scene Config](images/timeline.jpg)

The last icon beside the side panel, on every page. The most used values are also in the bar below the picture.

| Setting | |
| --- | --- |
| **Frame rate** | 23.976, 24, 25, 29.97, 30, 48, 50, 59.94 or 60 frames per second, or your own. Videos, Blender and Maya get the same one. |
| **First** and **last frame**, **Length** | What is played, baked and rendered. The length is in seconds. |
| **Play**, **Speed** | How it plays here: again and again, once, or forward and back. Bakes and renders don't change. |
| **Show time as** | Frames, seconds or timecode. Timecode counts whole frames: at 29.97 it counts 30 for each second and drops none. |
| **Between keyframes** | How objects, lights and the camera move from one keyframe to the next. |
| **Picture size** | The same as on the Render page. |
| **What to pack** | What travels inside the project file. See [Projects and files](#projects-and-files). |

Another frame rate keeps every frame, so the animation gets shorter or longer. The app then offers to keep its length and moves
the keyframes. It also offers to fit them when you change the first or last frame.

### The timeline

One row for everything that moves: settings of the fractal, objects, lights and the camera. Each diamond is a keyframe.

| | |
| --- | --- |
| drag a diamond | changes when it happens. All selected ones move along; `Esc` cancels |
| the row **All keyframes** | moves everything on that frame together |
| drag in a row, `Shift` + click | select several |
| drag in the ruler | moves through time |
| the ends of the green bar | the first and last frame |
| `I`, `Shift + D`, `X` | add a keyframe, copy the selected ones to the current frame, delete |
| `Alt + ←`, `Alt + →` | one frame earlier or later |
| wheel, `Ctrl/⌘` + wheel, `Home` | scroll, zoom, show everything |

The timeline is for **when** something happens, the graph editor for **how** the value changes on the way. Double-click a row
to see its curve.

### The graph editor

It works like the one in Blender. The keys apply while the pointer is over it.

| | |
| --- | --- |
| `Home`, `.` | fit everything, or the selection, into view |
| middle button, wheel | move the view, zoom |
| click, `B`, `C`, `A` | select: one, box, circle, all |
| `G`, `S`, `R` | move, scale, rotate. Then `X` or `Y` for one direction, or type a number; `Esc` cancels |
| `I`, `Shift + D`, `X` | insert, duplicate, delete |
| `T` | interpolation: constant, linear, bezier, or an effect such as bounce or elastic |
| `Ctrl/⌘ + E` | easing: at the start, at the end, or both |
| `V` | handles: automatic, vector, aligned, free |
| `Shift + E` | what happens before the first and after the last keyframe: hold, go on straight, repeat |
| `O` | proportional editing: neighbors follow |
| `Shift + S`, `Shift + M` | snap, mirror |

Keyframes on top of each other, or close together: every click takes the next one, and the corner says which.

The list on the left has the moving values in folders, such as *Rotation* or *Smoke*. Click a folder to close it; its lock and eye count for all in it.
**+ Move another value…** lists everything that can be animated, in the same folders. **Key** in its header has smoothing, cleaning, simplifying, and *Turn a formula
into keyframes*. [All shortcuts](SHORTCUTS.md)

## Rotation and the cube

The fractal can be turned **in the file** (page Fractal, *Rotation and cube*) or **in the scene** (page Scene).

You can also place it with a cube in Blender or Maya: move, turn, scale and animate a cube there, save the file, and choose
**File > Read a cube from Blender or Maya**. It reads

* `.blend` files (Blender must be installed, it reads the file for you),
* `.ma` files from Maya, and
* `.config` files, which the add-ons for both programs write.

Only the cube's **rotation** changes the bake. Position, size and motion are given to the fractal in the scene.
`examples/cube.ma` is a cube to try.

## Baking

![The Bake page with an estimate](images/bake.jpg)

The **Bake** page calculates the volume and saves it as an OpenVDB file, which other programs read too.
**Estimate size and time** says beforehand what you get. Progress and the time left are shown on the page and at the top.

| Setting | |
| --- | --- |
| **Resolution** | voxels along the longest side |
| **Edge softness** | how many voxels the surface takes to fade out. 0 gives a hard edge |
| **What to store** | the grids of the file: density, and for color and light the color pattern (`trap`), steps (`iteration`) and halo (`glow`) |

| Resolution | Size of the file | Time on an Apple M4 |
| --- | --- | --- |
| 512 | 21 MB | 0.6 s |
| 1024 | 117 MB | 3.6 s |

(The classic bulb, 12 iterations. Doubling the resolution takes about six times as much.)

**Which frames take longest.** For an animation, the estimate has a bar for every frame; the bright ones take the longest. Rest on one to read its time, click it to go there.
While baking, the time left counts with these bars instead of an average.

**Bake headlessly** saves the project, closes the app, and bakes without the window, so that the whole computer works on it. When it is done, the app opens again with the baked
project. Meanwhile a terminal window shows the progress; closing it doesn't stop the work, and `Ctrl + C` in it asks whether to stop. **Edit > Settings** can switch it off. If you open the app earlier, it shows how far the bake is and lets you stop it. *Render headlessly* on the Render page does the same for pictures. In a browser tab,
close the tab yourself.

* **Animations** are saved as one file per frame, `name_0001.vdb` and so on.
* **Stopping** keeps the finished frames. Tick *Skip frames that are already there* to go on.
* **Pack each frame, then delete it** is for long animations. Every frame is put into the project file, read back to check it, and its loose file is deleted before the next
  one is made, so the disk only has to hold the project and one frame. The bake also saves the project. *Compression* and *Precision* are those under **What to pack** in Scene Config.
  The project file is replaced only when all frames are done. If you stop, the finished ones are kept beside it, as `name frames 1-37.quasi`, and the project stays as it was. If the
  computer itself fails, the frames of that bake are lost. For Blender and Maya, copy the frames out with **File > Unpack the volumes**.
* **ZIP every … frames** or *GB* (Advanced) collects the frames in ZIP files. The app opens those directly.
* **Precision** *16-bit* is enough for nearly everything; *32-bit* doubles the size.

If a setting that changes the shape is altered after baking, the app says so and shows a draft until you bake again.

### Volumes you already have

![The Bake page with a folder of volumes](images/own-volumes.jpg)

Volumes that are on the disk already don't have to be baked again. Under **Volumes You Already Have**, choose the **Folder** they are in, or use **File > Use a folder of volumes…**.
The scene, renders, *Export as a mesh*, Blender and Maya then use these files in place of a bake, whatever the fractal's settings are. The files are only read, never changed.

* **What fits:** OpenVDB files (`.vdb`), also from other programs, and ZIP files of them. Files such as `name_0001.vdb`, `name_0002.vdb` are one animation. If the folder holds
  several, the app asks which one to use.
* **Missing frames** show the frame before them. **Fit the timeline** starts and ends it with the frames that are there.
* **Set up the material** appears if the files have none of the grids that the material reads.
* **In-house effects** are drawn on these volumes too. Blender and Maya only show those that are in the files.
* **Back to the fractal** shows the fractal with its own settings again. So does a new bake.

If a bake would replace files that are all there, the app also offers *Use them, don't bake*.

### Export as a mesh

For programs that can't use volumes, for games and for 3D printing, a baked volume can be saved as a surface: **Export as a mesh**
on the Bake page, or `Shift + Alt + M`.

| Setting | |
| --- | --- |
| **File type** | *GLB* is one file with its colors. *OBJ* has them in pictures beside it, *PLY* in its points. *STL* has only the form, for printing |
| **Mesh resolution** | steps along the longest side. More than the volume has makes no sense; *Use every voxel* takes exactly those |
| **Smoothing** | removes the small steps of the voxels without shrinking the form |
| **Surface at density** | where the surface lies in a soft edge. Lower is thicker |
| **Triangles to keep** | leaves out triangles where the form is flat, so the file gets smaller |
| **Fractal's shading** | puts the color and own light of the material on the mesh |
| **Compression** | *Compact numbers* stores a GLB's points with 16 bits, *ZIP* packs the file, or both |

**Estimate size and time** tells beforehand how many triangles there will be, how large the file gets and how long it takes. It is
usually within about 20% on the size.

* Blender opens compact GLB files. Some other programs don't; then choose *None*.
* A surface can't be fog. Soft and see-through parts become solid or are left out, and scattered light isn't in the colors.
* *One mesh for every frame* saves one file for every frame of an animation.
* Where parts of the fractal touch only along an edge, the mesh does too. Some programs for 3D printing will offer to repair that.

## The Scene page

![The Scene page](images/scene.jpg)

**+ Fractal**, **+ Volume…** and the lights add objects. A volume can be a `.vdb` file, a frame of a sequence, or a ZIP of one.
If a new volume lands inside another one, *Put it beside* moves it next to it.

In the picture, click an object and press `G`, `R` or `S` to move, rotate or scale it, or use the colored handles.

**The camera** has a panel of its own here and on the Render page: place, focal length and blur, each with a **◇** for keyframes. Rest the pointer
on the camera in the picture for a small menu: **Camera to view** puts it where you look from, **Look through it** (`0`) shows what it sees,
and **Keyframe here** keeps its place at this frame. With *Moves with the view* you steer it by turning the picture.

**Depth of field** (select the camera) blurs what is nearer or farther. *Focus on* chooses the volume that stays sharp, and a
smaller *Lens opening (f-stop)* blurs more.

**Surroundings** are one color, a gradient, a physical sky with sun, or a picture (`.hdr`, `.exr` or an ordinary image).

## The Shading page

![The Shading page with material nodes](images/shading.jpg)

**Ready-made** has materials to start from. Some color by an extra grid, which is then added to the bake.

The most used values are under *Quick settings*. The node editor below the picture has everything: drag from square to square to
connect, right-click to add a node, `M` turns one off, `X` deletes it.

* **Volume Grid** reads `density` or another grid of the file. Bake the color pattern or the halo with the fractal to use them here.
* **Principled Volume** makes smoke-like material with color, density and light of its own (emission). **Color Ramp** turns numbers into colors.

The nodes have the same names and meaning as in Blender, and become Blender nodes when you send the project there.

## The Render page

![The Render page](images/render.jpg)

The picture is taken from the camera, and this page shows its view. **Fit the shape in** moves it so that everything is in the
picture. Choose a size and a format, and press **Render**. **Estimate the time** tries a few frames first.

| Setting | |
| --- | --- |
| **Most samples** | rays per pixel. More is cleaner and slower |
| **Stop when noise is below** | pixels that are clean enough stop early. 0.01 is very clean, 0.05 quick |
| **Light bounces** | bright, dense clouds need many; dark ones, or ones with their own light, few |
| **Color look** | *AgX* looks like Blender's. It and *Filmic* treat bright light like a camera does, *Standard* doesn't. OpenEXR always stores plain light |
| **Transparent background** | PNG, TIFF and OpenEXR. For other programs *Straight* alpha is usual for PNG, *Premultiplied* for OpenEXR |

**Bake, then render** does both, one after the other, so that you can leave the computer alone. Everything there is to ask, such as where to save or whether to replace old pictures, comes
before the bake. If the fractal is baked already, it only renders.

**Stopping and going on.** *Stop* saves where the render is. Press **Render** again with the same settings and folder, and it
goes on from there; also after a crash, from the last saved progress. The picture is the same as without the stop.

**A folder that already has pictures.** If they were made with other settings, the app asks whether to replace them or to use a
new folder. (In a terminal: `--again` replaces them.)

**Live Render View** plays the finished frames while the others are still being rendered, at the speed of the project. Whenever it reaches the end, it takes in the frames that were
finished meanwhile. It shows small copies, so it stays smooth and works for OpenEXR and TIFF too; when you pause, you see the picture as it was saved, if it is a PNG or JPEG.

**Pictures and videos.** After the render the same button is called *View*. **Make a video** joins them into an `.mp4`.
On a Mac this needs nothing else; Linux and Windows need [ffmpeg](https://ffmpeg.org/download.html).

### Removing noise

This uses Intel's **Open Image Denoise**, which isn't part of the app. If Blender is installed, its copy is found by itself.
Otherwise [download it](https://www.openimagedenoise.org/downloads.html) and choose its folder under
**Edit > Settings > Programs**. Without it, everything else works; use more samples.

## Projects and files

`.quasi` is the project file. **Scene Config > What to pack** decides what travels inside it. You can choose it again when you first save.

| Can be packed | |
| --- | --- |
| **Volumes**, **Animated volumes** | baked files and those you added; single ones and sequences |
| **Meshes**, **Animated meshes** | the mesh of Fractalize |
| **Code files** | your formula |
| **Image textures** | the picture of the surroundings |
| **Preview picture** | a small image for file windows |

Saving again only packs volumes that changed. If only the material, the light or another setting changed, the volumes already in the file are copied as they
are, which takes a moment instead of minutes. A change of *Compression* or *Precision* packs them again.

What isn't packed is remembered by its place on your disk. That keeps the file tiny while you work. Pack everything to share a project or to
keep it: then it works on any computer. The panel shows how large each part is.

| Compression | | Precision | |
| --- | --- | --- | --- |
| None, Fast | large, quick | Exact | every value stays |
| Balanced | a good middle | High | rounded to 1/1000; you won't see it |
| Smallest | slowest | Compact | rounded to 1/250; fine for thick clouds, may show steps in thin fog |

**File > Unpack the volumes** copies them out again. **File > Open** also opens `.config` files and VolTracer projects.
A rescue copy of unsaved work is kept, and offered after a crash. [What is inside a .quasi file](FILE_FORMAT.md)

## Blender and Maya

**From the app:** *File > Open in Blender* writes a `.blend` with the volumes, material, lights, camera, motion and
Cycles settings. *File > Script for Maya* writes a script that builds the scene with Arnold: run it in Maya's Script Editor
(Python).

**From Blender (4.2 or newer):** save the add-on with *Help > Get the Blender add-on*, then in Blender
*Edit > Preferences > Add-ons > Install from Disk*. You get *File > Import > Import QuasiVol project* and a **QuasiVol** tab in the
sidebar (`N`), which writes a cube as a `.config`.

**From Maya:** save the tools with *Help > Get the Maya tools*, open the file in a Python tab of the Script Editor and run it. It adds a
**QuasiVol** menu that imports projects and saves a cube.

The path tracer works like Cycles, so a scene looks nearly the same in both. In Maya the material is a simpler version:
density, color and own light, without the nodes.

## Settings, shortcuts and undo

**Edit > Settings** (`Ctrl/⌘ + ,`) has the look of the app, the live view, what new projects start with, rendering, files,
the programs it uses, and every keyboard shortcut. Changes work at once.

* **Save defaults** keeps them for the next start.
* **Revert settings** goes back to the last saved defaults.
* **Factory settings** goes back to how the app came.
* **Export settings…** saves them, with your shortcuts, as a `.json` file. **Install settings…** reads such a file, on this computer or another one, and asks before it replaces yours.
  The folders and programs of a computer are left out, and what a file has wrong is ignored.

Under *New projects* you can also take over the settings of the project that is open.

**Undo** (`Ctrl/⌘ + Z`) goes back hundreds of steps, and still works after saving, closing and opening a project. Only the
changes are stored, a few kilobytes as a rule. The oldest steps are dropped at a limit that you can set (5 MB).

### The edit overlay

Tick **View > Edit overlay**, or *Edit > Settings > Look > Layout*. After each edit, also an undo, a card at the bottom left of the
picture shows for a few seconds what changed, and how long it took from the edit until you saw the result:

| Part of the time | |
| --- | --- |
| window | the settings, curves and nodes |
| sketch | the instant sketch of the Fractal page |
| wait for more changes | a moment's pause before a new draft, in case the slider goes on moving |
| new draft | calculating the fractal again |
| picture | until the first picture with the change; it goes on getting finer after that |

## Warnings

Before a bake, a render or a save, the app looks for what probably isn't meant. It then tells you, and offers a way out where there is one:

* files that are missing, were moved or renamed,
* bakes that are extremely large, take very long, or need more disk space or memory than there is,
* baking again what is already there with the same settings, and old frames that would mix with new ones,
* animations in which nothing moves, or whose baked frames end too early,
* changed values without a keyframe,
* pictures that would be black or empty: no light, nothing visible, or a camera that looks past the volume.

**Proceed anyway** goes on. **Never show again** switches that kind of warning off; *Edit > Settings > Warnings* brings it back. Missing files and
a full disk are always reported.

## Without the window

```sh
quasivol bake --resolution 1024 --power '4 + 4*t' --frames 1-120 --output bulb_####.vdb
quasivol mesh scene.blend --object Horse --output horse.qvmesh   # with Blender; then bake --mesh horse.qvmesh
quasivol export bulb_0060.vdb --output bulb.glb --resolution 512 --keep 30   # as a mesh; --estimate only tells its size and time
quasivol render project.quasi --output frames --size 1920x1080 --samples 256
quasivol render "frames/QuasiVol session.json"        # go on with a stopped render
quasivol video frames bulb.mp4 --fps 24
quasivol project pack project.quasi share.quasi --compression balanced
quasivol bake --lightning on --lightning_frames 1-40 --lightning2 on --lightning2_frames 60-90 --frames 1-120 --output storm_####.vdb
quasivol bake --drip on --drip_axis +x --smoke on --smoke_amount 'keys(1 0, 60 3)' --frames 1-120 --output melting_####.vdb
```

Every command explains itself with `--help`; `quasivol bake --help-params` describes every setting of the fractal.
*Copy as a command* (page Bake, Advanced) gives you the command for what is in the window. On a Mac the program is
inside the app: `QuasiVol Studio.app/Contents/MacOS/quasivol`.

## Offline and private

Everything happens on your computer. The window talks to the program through an address that only this computer can reach
(`127.0.0.1`), protected by a key that changes with every start. No statistics, no update check, no account. One of the
project's checks runs it with the network switched off.

Only these need the internet, and only when you use them: links that open in your browser, and building on Windows, which
downloads zlib once.

Settings, rescue copies, undo steps and meshes that came out of Blender files are in `~/Library/Application Support/QuasiVol Studio` (Mac),
`~/.local/share/quasivol-studio` (Linux) or `%LOCALAPPDATA%\QuasiVol Studio` (Windows).

**Before you share a project**, pack all of it. Then it names no folders of your computer.

## When something goes wrong

| | |
| --- | --- |
| The picture is black | Is there a light, and is *Exposure* 0? Is the density above 0? |
| It looks blocky | You see the draft. Bake it, or raise *Draft of the fractal* in the settings |
| Holes in the shape | Lower *Skip empty space by* (Bake > Speed and memory, Advanced). Formulas of your own need this more often |
| A Fractalized mesh looks like the plain mesh | Raise *Height*, or bake at a higher resolution: the draft can't show fine details |
| The pattern slides over a moving mesh | Its points change from frame to frame. Take the `.blend` itself instead of a folder of files |
| "The mesh is far too large" in one frame | A damaged point far away. Look at that frame in the program that made it |
| Not enough memory | Lower the resolution, or set *Memory* of the volume to *Compact* |
| Bright dots in the image | Lower *Limit bright spots* (Quality, Advanced), or use more samples |
| Python, Lean, a compiler or Blender isn't found | Set its path under *Edit > Settings > Programs* |
| A setting jumps back | It has a smallest and a largest value, which the message names. Or it moves, and its ◇ wasn't clicked: see [Animation](#animation) |
| Lightning, drops or smoke are missing in Blender or Maya | Bake again. They read the effects from the baked files. Drips and smoke are part of the fractal there, see *Merge drips and smoke into the fractal* |
| Drops or smoke end in the air | They fade before the end of the box. Raise *Longer box* or *Larger box* |
| The app didn't open again after a headless bake | Start it. The result, or what went wrong, is shown then |
| Nothing answers any more | The program has ended. Start it again; your work is offered back |
| Something else | [Report it](../CONTRIBUTING.md), with the text under *Details* of the job |
