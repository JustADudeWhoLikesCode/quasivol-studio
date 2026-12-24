// The meshes that Fractalize works with: finding them, and getting them out of
// files that only Blender can read.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "../render/device.h"
#include "json.h"

namespace qv {

// The first of the numbered mesh files in a folder, or its only mesh. Throws if there is none.
std::string meshInFolder(const std::string& folder);

// {mesh, frames, fps, triangles, follows}. `follows` tells how the pattern can follow the movement:
// "points" (the same ones in every frame), "guide" (the object as it is before its modifiers) or "place".
Json describeMesh(const std::string& path);

// What is in a file that Blender reads: {objects: [{name, type, hidden, modifiers}], active, start, end, fps}.
Json listMeshes(const std::string& blender, const std::string& path);

// Every frame of one object, or of all (""), as a .qvmesh file in the data folder. Reused as long as the file stays the same.
Json convertMesh(const std::string& blender, const std::string& path, const std::string& object, const CancelFlag* cancel,
                 const std::function<void(const std::string&, double)>& progress);
std::string convertedMesh(const std::string& path, const std::string& object);  // where that is

// Command line: quasivol mesh ...
int meshMain(const std::vector<std::string>& args);

}  // namespace qv
