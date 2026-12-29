# Changes

## 0.1.43

* **Fractalize, made anew.** The new layout **All around, without seams** shows the fractal as seen from the front, the side and above, repeated and mirrored, so it has no
  edge anywhere. Every place shows the view it faces most, and where it faces between two of them the higher relief wins, instead of two fractals mixing into a blur. It is
  the usual one now, and works on every mesh. *Times across* sets how large the fractal is. A new mesh starts with the *Sierpinski carpet*, which covers it most evenly:
  laid all around, it is shown closer, so it fills the whole surface instead of leaving bare places between round pieces.
* Fixed: **a mesh with a hole through it, like the letter O, was torn apart.** *Seamless, all around* laid the surface around a ball, which a ring can't be laid around; the
  relief smeared and spilled into the hole. Such meshes now get *All around* instead, with a note. The layout is now called *One, wrapped like a ball*. Projects that used
  it keep it.
* **Details finer than a voxel are smoothed away** instead of becoming noise, in every layout. *Many, side by side* looks much cleaner because of this.
* **Paint where the relief goes.** *Where it goes* in *Fractalize a mesh* chooses a group of painted weights: the relief fades out with the paint, and the holes are cut only
  where it is painted. **Paint where it goes…** opens the brush. In a file this is `relief_weights` and `relief_weights_invert`.
* **Saving again is quick.** Volumes that didn't change are copied from the old file as they are, without unpacking and packing them again, so changing a color, a light or
  the camera no longer packs every frame anew. They are only packed again when they changed, or when *Compression* or *Precision* did. `project.json` now says how its
  volumes were packed (`packedWith`); projects of 0.1.42 and older are packed anew once.
* **The live view bar** above the picture has what the picture is drawn with: the sharpness of the sketch, or the resolution, samples, *Remove noise*, the size of the draft and the
  device. **View > Hide the live view settings** (`Shift + Alt + L`) hides it.
* The *Fractal starfish* example uses the Sierpinski carpet, all around.
* **Linux:** the AppImage and the package for Debian and Ubuntu run on Ubuntu 22.04 and newer again, also when they are built on a newer system.
* For those who build it: `tools/windows_on_linux.sh` builds the Windows version on Linux, with clang and MinGW, and runs the checks with it in Wine. `tools/mingw.cmake` is
  its toolchain file.

## 0.1.42

* **Drips and smoke are baked into the fractal itself**, into its `density`, so that every program that opens the volume shows them. Drips add little to a file, smoke can make it several
  times larger; *Estimate size and time* counts that in. Smoke then takes the fractal's colors. *Merge drips and smoke into the fractal* on the Bake page switches it off, and they get grids of
  their own as before. Lightning keeps its own grid, because it is light.
* **Bake, then render** on the Render page does both in one go. Everything there is to ask comes before the bake.
* **Drips have a rough surface**, with bumps like those of the fractal they come from, which move along with the liquid. *Rough surface* sets how strong, and *Size of the bumps* how large
  they are.
* **The frames of a drip include its easing**: it begins with the first one and has run dry by the last. Drops that were still falling used to go on after that.
* When merged drips or smoke are changed, the bake counts as out of date, like with every other setting.
* The number 0.1.42 comes after 0.1.413. The Linux package is marked so that it installs as an update.

## 0.1.413

* Fixed: the bar above the picture jumped to a second line and back while the samples were counted. The text now has a fixed place; where the window is narrow, its end is cut off, and
  resting on it shows all of it.

## 0.1.412

* Fixed: **drips and smoke flashed on a fractal that changes.** The place they come from and the way they run were looked for anew in every frame, and the smallest change of the surface
  sent them somewhere else. Now each keeps its way through the whole animation and only follows the surface, so streams flow evenly. Volumes that are baked already show this at once
  in this app; bake again for Blender and Maya.
* A fractal that grows over its drips swallows them, instead of carrying the trails outwards.
* With painted weights, drips, smoke and lightning can start from slightly other places than before.
* Fixed: rendering a project with painted weights by `quasivol render` in a terminal stopped with an error.

## 0.1.411

* **Use volumes you already have** instead of baking them again. On the Bake page, under *Volumes You Already Have*, choose the folder they are in: the scene, renders, mesh exports,
  Blender and Maya then use those files. If a folder holds several animations, the app asks which one. *Back to the fractal* returns to the fractal itself.
* The question before a render or a mesh export offers this too, and so does a bake whose files are already there.
* **The timeline shows volumes with a file for every frame**, and plays them, also if the fractal itself doesn't move.
* **On a Mac, every file window is the large one** with all folders. Windows for saving used to open as the small one, with only the recent folders.

## 0.1.41

* **Drips look like liquid.** They gather on the surface, run along it to the lowest edges and swell there before they fall, instead of hanging like icicles. A drop and its trail
  are one smooth shape, and streams swell and thin out evenly.
* **Drips ease in and out** when they run for a part of the animation. *Eases in and out* sets over how many frames.
* **Weight painting**, as in Blender: paint on the fractal where drips, lightning and smoke come from. Draw, blur, average, smear, gradient and sample; blend modes, falloffs, mirror,
  pen pressure, several groups, and fills by height, direction or noise.
* **Right-click the fractal** for its menu: information, its material, weight painting, and how it is shown, now also as a solid surface, a wireframe or its weights.
* **Fractalize as a Mandelbox**: meshes made of rectangular faces, such as cubes, stairs or letters, are filled with Mandelboxes that end exactly at their faces and move with them.
* **In-House Effects are on the Bake page** now, except *Fractalize a mesh*, which makes the shape itself.
* **Headless bakes and renders show their progress** in a terminal window. Closing it doesn't stop the work.
* Fixed: typing a small number, such as 0.05, into a setting with a checkbox switched it off on the way.
* Fixed: a bake with a formula in C++, Python or Lean could, very rarely, hang at its start on Mac and Linux.
* Settings files: `//` and `#` only begin a comment after a space, so that they can be part of a value.

## 0.1.4

* **Drip** and **Smoke**, two new in-house effects. Drops or streams run off the fractal towards any side, from one point or many, and dissolve in the air. Smoke leaves the surface
  straight outwards, in wisps, and fades. As with lightning, several can be stacked, each for its own frames, and Blender and Maya get them from the baked files.
* **Effects have keyframes**: their sizes, speeds, amounts and rates can be animated, those of the lightning too.
* **Folders in the graph editor**: values are grouped, such as *Rotation* or *Smoke*, and a folder can be closed, hidden or locked. *+ Move another value…* lists everything that can move.
* **Which frames take longest**: an estimate shows a bar for every frame. The time left counts with it, so it is right from early on.
* **Bake headlessly**, **Render headlessly**: the app saves the project and closes, the work gets the whole computer, and then the app opens again with the result.
* **Live Render View** plays the finished frames smoothly while the others are still being rendered.
* **Settings as a file**: *Export settings…* and *Install settings…* in the settings window, for another computer or as a safe copy. Paths of your computer stay out.
* Keyframes that lie on or close to each other: every click takes the next one.
* Fixed: restarting the animation while it was playing didn't start it again from the beginning.
* The number 0.1.4 comes after 0.1.351. The Linux package is marked so that it installs as an update.

## 0.1.351

* **Linux: the menu opens the new version.** A copy installed earlier with `install.sh` hid the package's entry in the applications menu. The entry has a name of its own now,
  and the app offers to remove the older copy. Projects and settings stay.
* **Bake, pack, delete** for animations: with *Pack each frame, then delete it* on the Bake page, every frame goes into the project file, is checked there, and its loose file is deleted
  before the next one is made. Long animations need far less disk space. A stop keeps the finished frames in a file of their own.
* Fixed: while an animation is baked, the count of frames was one too low.
* Fixed: a change made in the moment after opening a project could count as saved.

## 0.1.35

* **A new look**: black and lime green, in the Ubuntu font. Settings have checkboxes, and what doesn't apply is grey. The pages are icons beside the side panel.
* **Source**: the fractal is made in the app or comes from a code file. Files can declare **inputs** that become settings, and **Autoupdate** runs a file again when it changes.
  New formula: a Mandelbox.
* **Keyframes as in Blender**: a changed value only counts once its ◇ is clicked. Colors show what is kept.
* **In-House Effects**: Fractalize, and new **Lightning**: flashes as points or branching bolts, also hidden inside the fractal. Several effects can be stacked, each with its own
  frames, color and settings. Seen live, and baked for Blender and Maya. The new example *Thunderhead* shows it.
* **The camera** has its own panel, keyframes, and a menu when you rest on it: *Camera to view*, *Look through it*, *Keyframe here*.
* **What to pack** in Scene Config: volumes, animated volumes, meshes, animated meshes, code, pictures.
* **Warnings** before bakes, renders and saves: missing files, huge or repeated bakes, too little space or memory, black pictures. Each kind can be switched off.
* **Search settings** in the Help menu. Every description was rewritten to be short and clear. The README answers common questions.
* Fixed: pressing *Run* on the Code page while a formula was still running could make it start over again and again.
* The window stays quick on computers without a fast graphics card: the live view gives way to it, and the sketch is only drawn again when it changes.
* `--kernel` knows a formula's language by its file name.

## 0.1.31

* **Ready-made apps**: a disk image for Macs with Apple and Intel chips, a setup program for Windows, and an AppImage and a .deb for Linux.
* On Windows and Linux the app has a window of its own instead of a page in your browser.

## 0.1.3

* **Fractalize is new.** Flat fractals (Newton, Julia, Mandelbrot, Burning ship, Tricorn, Sierpinski carpet, or a program of yours in Python, C++ or Lean)
  become a relief on the mesh: seamless all around it, many side by side, or by its UV map. Sierpinski triangles can cut holes.
  This replaces *Fractal skin*, *Small copies* and *Sponge*; older projects open with the closest relief.
* **Export as a mesh**: a baked volume becomes a GLB, OBJ, PLY or STL file, with resolution, smoothing, fewer triangles, the fractal's shading,
  compression, and an estimate of size and time.
* **A new look**: straight edges, flat panels, numbered steps at the top, and a button that leads to the next one.
* The spacebar always plays and pauses, whatever was clicked last.
* Fixed: dragging could mark text, and a right click opened the browser's menu.

## 0.1.2

* **The Code page**: write, import and run formulas in Python, C++ and Lean 4 next to the fractal they make, with mistakes marked at
  their line. It is hidden until you choose **File > Run custom programming**.
* A formula that never ends can be stopped, and no longer goes on in the background after the app has closed.
* `print` in a formula no longer breaks it, and its messages name the right file and line.
* Fixed: a formula changed after a bake still counted as baked.
* Fixed: projects noted the full path of a formula or mesh. Now they only note its name.
* **Timeline**: the keyframes of everything that moves, in rows. Drag, copy and delete them, and drag the first and last frame.
* **Scene Config**: a panel of its own for the frame rate, the range of frames, playback, the display of time and the picture size.
* Frame rates such as 23.976 and 29.97, also in videos, Blender and Maya.
* Fixed: when the app saved by itself during a drag, *Undo* went back only part of the way.
* Fixed: moving two keyframes of an object onto the same frame while fitting them to a new range kept both.

## 0.1.0

The first version. It joins a fractal baker and a volume renderer in one program.

**Make**

* Mandelbulbs, Julia sets, and formulas of your own in C++, Python or Lean 4, saved as OpenVDB volumes.
* **Fractalize**: any mesh, still or animated, becomes a fractal that keeps its form and moves with it. From OBJ, STL, PLY and
  glTF files, folders with one file per frame, and with Blender's help `.blend`, FBX, Alembic and USD files. *Freedom* sets how far it may change.
* Keyframes for nearly every value, a graph editor that works like Blender's, and formulas such as `2 + 10*t`.

**Show**

* A path tracer with material nodes, lights, skies and HDRI pictures. It renders on Apple graphics cards and on every processor.
* PNG, TIFF, JPEG and OpenEXR pictures, sequences and videos. A stopped render goes on where it was.

**Work**

* Five pages from the fractal to the finished picture, hover texts for everything, *Advanced* settings in every panel.
* `.quasi` projects that can hold their volumes, compressed. Undo that survives closing the app. Shortcuts you can change.
* Exchange with Blender and Maya. Eight examples.
* Works offline. Formulas from other people's projects only run after you agreed.

**Known limits**

* Nobody has worked with the window on Linux or Windows yet; there, only the automatic checks ran.
* The Maya tools were checked against a stand-in, not in Maya.
* On Linux and Windows rendering uses the processor only.
* There are no ready-made downloads yet.
