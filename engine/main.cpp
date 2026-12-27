// quasivol: one program for baking, rendering, project files and the app's page.
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "platform/platform.h"
#include "studio/headless.h"
#include "studio/mesh_export.h"
#include "studio/meshes.h"
#include "studio/project.h"
#include "studio/render_job.h"
#include "studio/studio.h"
#include "studio/video.h"
#include "version.h"

#include "bake/bake_main.h"
namespace qv {
int selfTest(const std::vector<std::string>& args);
}

static const char* kUsage = R"(QuasiVol Studio %s

usage: quasivol [FILE.quasi]         open the app, with a project
       quasivol serve [options]      the same, with options
       quasivol bake [options]       calculate a fractal and save it as OpenVDB
       quasivol render FILE.quasi    render a project to images
       quasivol video FOLDER OUT.mp4 make a video from rendered pictures
       quasivol project COMMAND      show, pack or unpack project files
       quasivol export FILE          make a mesh (GLB, OBJ, PLY, STL) from a baked volume
       quasivol mesh FILE            take an animated mesh out of a .blend, FBX, ... for Fractalize
       quasivol selftest FILE.vdb    compare the graphics card with the processor

Every command explains itself with --help.
)";

// The first word chooses the command. A project, or nothing, opens the app.
int main(int argc, char** argv) {
  qv::reportCrashes();
  const std::string cmd = argc > 1 ? argv[1] : "serve";
  const std::vector<std::string> args(argv + std::min(argc, 2), argv + argc);
  try {
    if (cmd == "serve") return qv::serveMain(args);
    if (cmd == "open") return qv::serveMain(args.empty() || args[0].empty() ? std::vector<std::string>{"--window"} : std::vector<std::string>{"--window", "--file", args[0]});
    if (cmd.size() > 6 && cmd.compare(cmd.size() - 6, 6, ".quasi") == 0) return qv::serveMain({"--file", cmd});
    if (cmd == "bake") return bakeMain(argc - 1, argv + 1);
    if (cmd == "render") return qv::renderMain(args);
    if (cmd == "project") return qv::projectMain(args);
    if (cmd == "export") return qv::exportMain(args);
    if (cmd == "mesh") return qv::meshMain(args);
    if (cmd == "headless") return qv::headlessMain(args);
    if (cmd == "video") return qv::videoMain(args);
    if (cmd == "selftest") return qv::selfTest(args);
    if (cmd == "--version" || cmd == "version") return std::printf("%s\n", qv::kVersion), 0;
    const bool help = cmd == "--help" || cmd == "-h" || cmd == "help";
    std::fprintf(help ? stdout : stderr, kUsage, qv::kVersion);
    return help ? 0 : 2;
  } catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
  }
}
