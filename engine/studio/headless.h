// Bakes and renders without the window: the project is saved and the app closes, a small
// program of its own does the work with the whole computer to itself, and then it opens
// the app again. Opening the app meanwhile shows how far it is.
#pragma once

#include <string>
#include <vector>

#include "jobs.h"
#include "json.h"

namespace qv {

// Starts the program that does the work once this one has ended.
// task: kind, title, argv, info, project, reopen (a command, may be empty), remove (a folder to delete afterwards).
void startHeadless(Json task);
// The last such work: state (running, done, failed, stopped), project, job, pictures. Null if there is none.
Json headlessState();
void stopHeadless();
// A terminal window that shows how far the work is.
bool showHeadlessProgress(std::string& err);
void clearHeadless();
// From now on this program shows the work, so the app isn't opened a second time.
void watchHeadless();
// The command that starts this program again, also for an AppImage, whose files vanish when it ends.
std::string lastingPath();
// quasivol headless TASK.json
int headlessMain(const std::vector<std::string>& args);

}  // namespace qv
