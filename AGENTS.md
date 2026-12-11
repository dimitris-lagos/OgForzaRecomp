# Notes for contributors and coding agents

- **Runtime changes belong in the submodule's repository**, the
  [xboxrecomp fork](https://github.com/dimitris-lagos/xboxrecomp), one
  change per commit, then the submodule is moved to the new commit here.
  Changes that help other titles are proposed upstream
  ([sp00nznet/xboxrecomp](https://github.com/sp00nznet/xboxrecomp)).
- **This repository holds only the game project** (`forza/`), the build
  script, docs and the old-PC material (`retro/`).
- **Never commit** the game's files (XBE, media), code generated from them
  (`work/`, `forza/src/gp/`), saves, console keys or EEPROMs, builds or logs,
  or personal paths. Tests and examples use synthetic data only.
- **Clean-room code only**: original work or MIT-compatible sources. No code,
  headers or tables copied from the Xbox SDK, the kernel or GPL projects;
  they may be read to understand behaviour.
- A change is done when `build.cmd` builds from a clean clone and the game
  reaches a race.
