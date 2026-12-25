# Work by others

QuasiVol Studio is under the MIT license ([LICENSE](LICENSE)). It contains or uses the following.

## Inside the source code

| What | Where | By | License |
| --- | --- | --- | --- |
| Fit of the ACES output transform | `engine/render/shaders/post.metal` | Stephen Hill (@self_shadow), from BakingLab | MIT |
| `hash12`, "Hash without Sine" | `engine/render/shaders/post.metal` | Dave Hoskins | MIT |
| Ubuntu and Ubuntu Mono, the fonts of the window | `ui/fonts` | Dalton Maag for Canonical | [Ubuntu Font Licence 1.0](ui/fonts/LICENCE.txt) |

Copyright (c) 2016 MJP (BakingLab, with the ACES fit by Stephen Hill)<br>
Copyright (c) 2014 David Hoskins

> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
> files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
> modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
> Software is furnished to do so, subject to the following conditions: The above copyright notice and this permission notice
> shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY
> OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
> PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR
> THE USE OR OTHER DEALINGS IN THE SOFTWARE.

Methods from papers, written anew for this project: PCG random numbers (Melissa O'Neill; the 3D variant by Mark Jarzynski
and Marc Olano), the Mandelbulb formula (Daniel White and Paul Nylander), fast winding numbers (Gavin Barill, Neil G. Dickson, Ryan Schmidt,
David I.W. Levin and Alec Jacobson), delta and ratio tracking. Surfaces of volumes use surface nets
(Sarah F. F. Gibson), smoothing without shrinking (Gabriel Taubin) and quadric errors (Michael Garland and Paul S. Heckbert). The AgX look follows Troy
Sobotka's AgX; its curve was fitted to colors measured in Blender.

## Linked

| What | License |
| --- | --- |
| [zlib](https://zlib.net), by Jean-loup Gailly and Mark Adler. Part of macOS and Linux; built into the Windows program | zlib |

The downloads also contain the standard libraries of their compilers: GNU's libstdc++ on Linux (GPL 3 with the runtime library exception,
which allows this) and Microsoft's C++ library on Windows. The AppImage starts with the
[AppImage runtime](https://github.com/AppImage/type2-runtime) (MIT), which contains libfuse (LGPL 2.1), squashfuse (BSD), zstd (BSD) and zlib.

## Used if you have it, never included

| What | For | License |
| --- | --- | --- |
| [Intel Open Image Denoise](https://www.openimagedenoise.org) | removing noise | Apache 2.0 |
| [Python](https://www.python.org) and [NumPy](https://numpy.org) | Python formulas | PSF, BSD |
| [Lean 4](https://lean-lang.org) | Lean formulas | Apache 2.0 |
| [Blender](https://www.blender.org) | reading and writing .blend files | GPL |
| Autodesk Maya with Arnold | the Maya script | commercial |

OpenVDB files are read and written by code made for this project; the OpenVDB library is not used.
