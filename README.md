# QuasiVol Studio

Make fractals as real volumes, light them, and render them. For Mac, Linux and Windows.

> This is an early first demonstration. Things may still change, and there will be mistakes.

![Four of the built-in examples](docs/images/gallery.jpg)

* **Calculate** Mandelbulbs, Julia sets and formulas of your own, in **C++, Python or Lean 4**, and save them as OpenVDB.
* **Write** those formulas in the app: a [code editor](docs/GUIDE.md#the-code-page) that shows the fractal next to the text and marks mistakes at their line.
* **Fractalize** any mesh, still or animated: from `.blend`, FBX, OBJ, glTF and more, with reliefs of flat fractals all around it without seams, Sierpinski holes, or Mandelboxes for meshes made of boxes. It works on every shape, also on letters like O. The mesh keeps its form, and the fractal moves with it.
* **Set it in motion** with effects: lightning inside it, drops and streams that run off it, smoke that leaves its surface. Several at a time, with keyframes.
* **Paint** with a brush where these effects come from, and where a mesh's fractals go, with weights as in Blender.
* **Export** a baked fractal as a mesh: GLB, OBJ, PLY or STL, with its colors.
* **Animate** every value on a timeline and in a graph editor that works like Blender's, or with a formula such as `2 + 10*t`.
* **Render** with a built-in path tracer: material nodes, lights, skies and HDRI pictures, transparent backgrounds,
  PNG, TIFF, JPEG and OpenEXR.
* **Move on** to **Blender** or **Maya**: volumes, material, lights, camera and motion go with you.
* **Share** a project as one `.quasi` file with its volumes compressed inside. Saving again is quick: volumes that didn't change are copied as they are.

It works **offline**. Nothing is sent anywhere: the window is a page that the program serves to your own computer only.

![The Fractal page with the live view bar and the graph editor](docs/images/fractal.jpg)

![The Sierpinski carpet laid all around four meshes: a starfish, the letter O, a ring and a monkey head](docs/images/fractalize.jpg)

![Painting weights on a Mandelbulb, and the drops that come from the painted places](docs/images/weights.jpg)

## Start

**[Download it](https://github.com/JustADudeWhoLikesCode/quasivol-studio/releases/latest)**, one file for each system:

| | File | Then |
| --- | --- | --- |
| Mac | `…-mac.dmg` | Open it and drag the app onto **Applications**. |
| Windows | `…-windows-x64.exe` | Open it. It needs no administrator, and can be removed in **Settings > Apps**. |
| Linux | `…-linux-x86_64.AppImage` | Allow it to run (**Properties > Executable as Program**, or `chmod +x`) and open it. |
| Debian, Ubuntu | `…_amd64.deb` | `sudo apt install ./quasivol-studio_*.deb` |

The files aren't signed with a paid certificate, so the first start needs a yes from you. Mac: try to open it, then choose **Open Anyway** in
**System Settings > Privacy & Security**. Windows: **More info > Run anyway**. You can also [build it yourself](#build), which takes about a minute.

Then:

1. Open an example from the **Examples** menu, or stay with the Mandelbulb you see.
2. Go through the icons beside the side panel from top to bottom. **Fractal**: move the sliders, the sketch follows at once.
3. **Bake** calculates the volume in full detail. **Scene** and **Shading** are for light, camera and material.
4. **Render** makes the picture, or a sequence and a video of it.

Tick **Advanced** in a panel to see all of its settings, and rest the pointer on anything to read what it does. **Help > Search settings** finds everything. **Edit > Settings** configures the app itself, saves your
defaults and changes any keyboard shortcut.

**[The guide](docs/GUIDE.md)** explains every page; it is also in the app, under **Help > Guide**. Also: [keyboard shortcuts](docs/SHORTCUTS.md) ·
[your own formulas](docs/KERNELS.md) · [the .quasi file](docs/FILE_FORMAT.md) · [how it is built](docs/ARCHITECTURE.md) ·
[what is new](CHANGELOG.md)

## What it runs on

| | Needed | Renders on |
| --- | --- | --- |
| Mac | macOS 13.3 or newer, Apple or Intel (with AVX2) | graphics card (Metal) or processor |
| Linux | Ubuntu 22.04, Debian 12, Fedora 36 or newer; 64-bit x86 with AVX2 (2013 or newer). ARM: build it yourself | processor |
| Windows | Windows 10 or 11, 64-bit x86 with AVX2 | processor |

Optional: Python with NumPy for Python formulas, a [Lean 4](https://lean-lang.org/install) toolchain for Lean formulas,
Blender 4.2 or newer (also to Fractalize `.blend`, FBX, Alembic and USD files), Maya with Arnold, and Intel's Open Image Denoise to [remove noise](docs/GUIDE.md#removing-noise).

> **How well tested is it?** Version 0.1 was made and used on a Mac with an Apple M4. The automatic checks also pass on a Linux
> desktop with Ubuntu 24.04, and the Windows version is checked in Wine there; earlier versions also passed them on GitHub's Linux and
> Windows computers, with the Lean formula. Nobody has worked with the window on Windows yet. Blender was tested with 5.3 Beta. The Maya tools were only checked against a stand-in for Maya, not in Maya itself. Reports are very welcome.

## Build

**Mac** (needs Apple's command line tools: `xcode-select --install`)

```sh
make app          # dist/QuasiVol Studio.app
```

**Linux** (needs Clang, make and zlib, e.g. `sudo apt install clang make zlib1g-dev`)

```sh
make app          # dist/quasivol-studio, and a .tar.gz of it
dist/quasivol-studio/install.sh     # adds it to your applications menu
```

**Windows** (needs LLVM, CMake, Ninja and the Visual Studio Build Tools; see the top of [build.ps1](build.ps1))

```powershell
.\build.ps1 -Package      # dist\quasivol-studio, and a .zip of it
```

**Windows, built on Linux** (needs Clang, LLD, CMake, Ninja, MinGW-w64 and Wine, e.g. `sudo apt install clang lld cmake ninja-build mingw-w64 wine64`)

```sh
tools/windows_on_linux.sh          # build/mingw/quasivol.exe, then the checks with it in Wine
```

**Update** later with `git checkout main && git pull`, then build and install again.

`make installer` (on Windows `.\build.ps1 -Package`) makes the files to share.

`make test` (or `python3 tests/run.py`) runs the checks. They take less than a minute, and one of them runs with the network switched off.

## Without the window

```sh
quasivol bake --resolution 512 --power 8 --output bulb.vdb
quasivol bake --mesh horse.glb --relief julia --freedom 0.4 --frames 1-48 --output horse_####.vdb
quasivol export bulb.vdb --output bulb.glb --estimate
quasivol render project.quasi --output frames --frames 1-120
quasivol --help
```

## Taking part

Reports, ideas and changes are welcome: [how to](CONTRIBUTING.md) · [conduct](CODE_OF_CONDUCT.md) · [security problems](SECURITY.md)

## License

[MIT](LICENSE). Parts by others, and programs it can work with, are listed in [THIRD_PARTY.md](THIRD_PARTY.md).
Blender, Maya, Arnold and OpenVDB are names of their owners, who have nothing to do with this project.
