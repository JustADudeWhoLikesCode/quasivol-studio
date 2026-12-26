// .quasi project files: a ZIP with project.json, a small picture, and the
// volumes if they are packed. See docs/FILE_FORMAT.md.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "../render/device.h"
#include "json.h"

namespace qv {

constexpr int kProjectFormat = 1;

std::string safeName(std::string s);  // a file name without characters that some system forbids

struct OpenedProject {
  Json doc;                        // paths are absolute; packed ones look like "file.quasi::volumes/1/"
  std::vector<std::string> notes;  // things to tell the user
};
// Opens .quasi, and imports .voltracer scenes.
OpenedProject openProject(const std::string& path);

// What a project file carries inside. The rest is remembered as the place where it is.
struct PackOptions {
  bool volumes = false;     // single volumes
  bool sequences = false;   // animated volumes
  bool mesh = false;        // the mesh of Fractalize
  bool meshFrames = false;  // the same, if it moves
  bool images = false;
  bool code = true;
  bool thumbnail = true;
  int compression = 0;  // 0 none, 1 fast, 2 balanced, 3 smallest
  int precision = 0;    // 0 exact, 1 rounded to 1/1023, 2 to 1/255 of the largest value
  static PackOptions from(const Json& j);
  bool large() const { return volumes || sequences || mesh || meshFrames || images; }
};
using Progress = std::function<void(const std::string& what, double fraction)>;
// The document as it is after saving: with packed volumes, they are now read from the project.
Json saveProject(const std::string& path, Json doc, const std::string& thumbnailPng, const PackOptions& o, const CancelFlag* cancel, const Progress& progress);

// The same while an animation is being baked: each frame is packed, read back and deleted
// before the next one is made. The project is replaced only when all of them are in it.
// After a stop, the frames so far are saved beside it, in a file of their own.
struct BakedInto {
  int code = 1;                   // what the bake ended with, 0 for all frames
  std::string path;               // the file that was written, empty if no frame was finished
  int frames = 0, first = 0, last = 0;
  Json doc;                       // as saveProject gives it
};
constexpr const char* kLiveFrames = "baking:";  // the place of the volume that these frames become
BakedInto bakeIntoProject(const std::string& path, const Json& doc, const std::string& thumbnailPng, const PackOptions& o, std::vector<std::string> bakeOptions);

// Every file the project uses: {kind, name, path, bytes, frames, missing, inside}. The kinds are the names in PackOptions.
Json projectFiles(const Json& doc);

// Writes the packed volumes and pictures of a project into a folder, and
// returns the document that uses them.
Json unpackProject(Json doc, const std::string& folder, const CancelFlag* cancel, const Progress& progress);

// Command line: quasivol project info|pack|unpack ... The app itself also uses "bake".
int projectMain(const std::vector<std::string>& args);

}  // namespace qv
