// Makes a mesh from a baked volume, with the colors of its shading.
#pragma once

#include <string>
#include <vector>

#include "json.h"

namespace qv {

// What the Bake page sets, and `quasivol export` takes as options.
struct ExportSettings {
  int resolution = 384;     // steps along the longest side; 0: every voxel
  float level = 0.5f;       // the surface is where the density has this part of its largest value
  float blur = 0.6f;        // of the density, in steps
  int smooth = 4;           // rounds
  float keep = 100;         // % of the triangles
  float tiny = 0.5f;        // loose pieces smaller than this % of the whole are left out
  bool hollows = true;      // fill what is hollow and closed
  std::string colors = "auto";  // auto, pictures, points, none
  int pixels = 4096;        // of the pictures' sides
  int quality = 0;          // of the pictures: 0 is PNG, 1 to 100 JPEG
  bool compact = false;     // GLB with 16-bit numbers
  bool zip = false;         // for estimates; exports look at the file's name
  std::string type = "glb"; // of the files in a .zip
  bool round = true;        // smooth shading
  bool place = true;        // position, rotation and scale of the scene
  float size = 0;           // of the longest side in the file; 0: as it is
  std::string up = "auto";  // auto, y, z
  static ExportSettings from(const Json& j);
};

int exportMain(const std::vector<std::string>& args);

}  // namespace qv
