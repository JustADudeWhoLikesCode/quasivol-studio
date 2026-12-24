# Taking part

Reports, ideas and changes are welcome. Please be kind to each other: [how we treat people here](CODE_OF_CONDUCT.md).

**Reporting a problem.** Say what you did, what you expected and what happened, with your system and the version
(**Help > About**, or `quasivol --version`). A small `.quasi` file that shows it helps most. Check what is in a project
before you share it: unless its volumes are packed, it names the folders of the files it uses.

**Changing the program.**

1. `make` builds it, `build/quasivol serve --stay` runs it. The page in `ui/` is read from disk, so after changing it a reload is enough.
2. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) says where things are.
3. `make test` must pass. Add a check for what you fix; `tests/run.py` has many small ones to copy from.
4. Reading a new kind of file, or a new part of one? Check every number in it, and add it to `check_hostile_files`.
5. New shortcut? `node tests/ui.mjs shortcuts > docs/SHORTCUTS.md`.
6. New setting? Give it a hover text in `ui/hints.js`, and a line in the guide if it isn't obvious.

**What fits.** No new dependencies unless there is no other way. Nothing that contacts the internet. Settings that few people
need go under *Advanced*. Volumes must be the same, bit for bit, however many threads calculate them.

**License.** What you contribute is published under the project's [MIT license](LICENSE). Only send what you may give away:
your own work, or work under a compatible license that you name. Code from Blender (GPL) can't be used.

**Security problems.** Please don't report them in public, see [SECURITY.md](SECURITY.md).
