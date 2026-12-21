# Possible improvements to the code

← Back to [the to-do list](../TODO.md) · [Development](development.md)

A quick survey of the code as of 0.3.5-beta.2 (2026-12-21), and a list of things that could be better. These are about
the code itself (structure, tooling, upkeep), not features or bugs: those are in [the to-do list](../TODO.md). Nothing
here is urgent or decided; an item that gets picked up moves to the to-do list.

The figures come from a fast pass with `wc` and `grep`, not a full review: treat them as pointers to where to look.

## The code at a glance

| | |
|---|---|
| Source | 64 `.cpp` and 61 `.h` files in `src/`, about 61,000 lines (7,100 of them headers) |
| Tests | 24 test programs and the installer test in `tests/`, about 17,000 lines |
| Language and libraries | C++17, Qt 6.4 or newer (Core, Gui, Widgets), GIO, xcb, libsecret |
| Programs | `kes`, `kes-admin-helper` (runs as root through pkexec), `kes-setup` (a shell script) |
| Build | CMake; everything but `main.cpp` and `version.cpp` is compiled once and shared by `kes` and the tests |

How it's put together (more in [Development](development.md), "Architecture" and "Layout"):

- **One main window class, split over files.** `MainWindow` is in `app.cpp`, `actions.cpp`, `opening.cpp` and
  `incoming.cpp`; each tab holds a `Pane` (`pane.cpp`) over a folder model (`fsmodel.cpp`).
- **A file engine and a job queue.** `fileops.cpp` (the largest file, 3,200 lines) does copy, move, delete and
  merge with part names and atomic renames; `jobs.cpp` queues the work and its windows show it.
- **Wrappers around command-line tools.** Archives, media conversion, PGP, signatures, disk images and checksums run
  external tools through `proc.cpp` and read their output.
- **Several processes that talk.** Each Kestrel is its own process; the tower (`atc.cpp`) passes messages between them
  over D-Bus.
- **Tools as windows.** Find Duplicates, Disk Usage, Compare / Sync, the viewer, the paint editor, the archive browser
  and others each live in one file with their window.

The largest files: `fileops.cpp` 3,222 · `widgets.cpp` 2,530 · `app.cpp` 2,297 · `viewer.cpp` 2,285 ·
`archive.cpp` 2,239 · `util.cpp` 2,215 · `pane.cpp` 2,022.

What's already in good shape, so it isn't listed below: the build has no compiler warnings with `-Wall -Wextra`; there
are no `TODO` or `FIXME` notes left in `src/`; CI runs the whole suite on two Ubuntu releases, and again with ASAN and
UBSAN; settings, menu entries, modal calls and untranslated texts are each checked by a test; a blocked UI thread is
rare (see "Waiting on the UI thread").

## Structure

- [ ] **Split `util.cpp` by subject.** It's 2,200 lines in eleven sections that have little to do with each other:
  errors, paths, the file system, strings, file types, icons, the theme, the GTK theme's colours, applications (GIO),
  the trash on every drive, bookmarks. 55 files include `util.h`, so a change to any section rebuilds nearly
  everything. The sections are already marked; each could become its own file (`trash.cpp`, `theme.cpp`, `apps.cpp`…)
  with `util.h` kept for what's truly shared.
- [ ] **Separate the file engine from its windows.** `fileops.h` declares the engine (`Task`, `Job`, `Entry`,
  `DirStats`) alongside widgets (`TaskPanel`, `PulseBar`, `ConflictDialog`). Tests and tools that only want to copy a
  file pull in the widgets too. Moving the widgets out would also let the engine be tested, and one day reused,
  without a GUI.
- [ ] **Split `widgets.cpp`.** At 2,500 lines it's a second catch-all (the sidebar and its sections among other
  things). The sidebar is big enough for its own file.
- [ ] **Shrink the two longest functions.**
  - `PreferencesDialog::make_custom` ([prefswin.cpp](../src/prefswin.cpp), about 585 lines) is a chain of
    `if (key == …)` blocks, one per custom setting. One small function per setting, looked up by key, would make each
    readable alone and make a missing one a test failure rather than a blank row.
  - `MainWindow::build_menu` ([app.cpp](../src/app.cpp), about 450 lines) builds every entry of the right-click
    menus. Grouping it by section (open, clipboard, archive, tools…) would make each part easier to find and to match
    against [context-menus.md](context-menus.md).
  - Another 16 functions are over 150 lines, most of them window constructors (`CompressDialog`, `VideoDialog`,
    `SyncWindow`, `LinkWindow`, `ArchiveBrowser`, `Pane`): candidates for a `build_ui()` split, when they're next
    touched.
- [ ] **Fewer files reaching into `MainWindow`.** 22 source files include `app.h`, and the shared state (`WINDOWS`,
  `CHOOSERS`, `g_thumbs`) is global. Tool windows mostly need a few things from the main window (open a folder,
  start a job, a parent for messages); a small interface for those would loosen the tie and speed up rebuilds.
- [ ] **One helper instead of copies.** `static QIcon icon(const QStringList &)` is written out in both `app.cpp` and
  `pane.cpp`. Worth a look for other small helpers repeated across the tool windows (rows of buttons, notes, option
  grids).

## Waiting on the UI thread

- [ ] **Two nested event loops.** Dragging files out of an archive ([archivewin.cpp](../src/archivewin.cpp),
  [archivebrowser.cpp](../src/archivebrowser.cpp)) extracts in a thread while the caller spins
  `processEvents()` until it's done. It keeps the windows drawing, but anything can run inside that loop: the window
  being closed, a second drag, a setting changing. Worth checking what each loop assumes is still alive when it
  returns, and that the `done` flag the two threads share is safe to share. A callback when the extraction ends is
  the cleaner form where the drag protocol allows it.
- [ ] **A wait of up to 3 seconds for `python3`.** Reading the GTK theme's colours (the path for Qt before 6.5,
  [util.cpp](../src/util.cpp)) can wait synchronously for a `python3` process at startup. Check how long it really
  takes on a cold start there, and whether the first window could open in the built-in colours and be recoloured when
  the answer arrives.

## Memory and lifetimes

- [ ] **Raw `delete` in about 48 places.** Most Qt objects are owned by their parent, but what's deleted by hand is
  where leaks and double frees come from. Go through them: `std::unique_ptr`, a Qt parent or `deleteLater()` where
  one fits.
- [ ] **C-style buffers.** `malloc`/`free` and C string calls appear in a handful of files (`util.cpp`,
  `overview.cpp`, `dialogs.cpp`, `archive_ui.cpp`), largely around GLib calls that hand back memory to free. A small
  owning wrapper for GLib strings and objects (free on scope exit) would remove a class of leaks on early returns.
- [ ] **A thread sanitizer run.** The suite runs under ASAN and UBSAN but not TSAN (see [the tests'
  README](../tests/README.md)), while threads and locks are used in about 20 files (thumbnails, the copy engine, slow
  drives, the tape buffer, the admin session). Even a TSAN run of only the tests that don't need what blocks it
  (`fileops`, `jobs`, `slow`) would cover the code most likely to race.

## Tooling

- [ ] **Static analysis in CI.** Nothing runs `clang-tidy` or `cppcheck`. A small, agreed set of checks
  (`bugprone-*`, use-after-move, dangling references in lambdas, missing `override`) as a CI job that doesn't block
  the package at first would catch what the compiler's warnings don't.
- [ ] **A second compiler.** Everything is built with GCC. A Clang build in CI (even without running the tests) finds
  a different set of warnings and keeps the code portable.
- [ ] **Know what the tests cover.** There are about 17,000 lines of tests but no coverage figure. One `gcov`/`lcov`
  run would show which files the suite hardly reaches. A first guess from file names alone: `uwp.cpp`,
  `focus.cpp` and `sharing.cpp` are barely mentioned in the tests.
- [ ] **Fuzz the parsers.** `metadata.cpp` (EXIF and PNG, 1,600 lines) and the listings read from archive tools
  (`archive.cpp`) take in files and output Kestrel doesn't control. The fixtures have hand-made hostile archives; a
  fuzzer (libFuzzer or AFL++ on `metadata::` and the listing parsers) would go further for little code. This fits
  with the to-do list's security review of the admin helper.
- [ ] **A formatting standard written down.** There's no `.clang-format` or `.editorconfig`. The style is consistent
  today because one hand writes it; a config file keeps it so and settles it for contributors.
- [ ] **Precompiled headers.** With 125 files and the Qt headers in most of them, `target_precompile_headers` for the
  common Qt includes would likely cut a clean build noticeably (ccache already helps rebuilds). Measure before
  keeping it.

## Tests and test hooks

- [ ] **Test hooks in one place.** `src/` reads 19 different `KESTREL_TEST_…` environment variables, spread over
  15 files (most in `fileops.cpp`, `drives.cpp` and the admin helper). List them in one header with a line each on
  what they hold or fake, and decide whether a released build should honour them at all: the admin helper, which runs
  as root, most of all.
- [ ] **Very large test files.** `test_fileops.cpp` is 2,400 lines and five more are over 1,000. A failure is harder
  to find and a single test takes longer to rerun. Splitting by subject (copy, move, merge, tape, links) would also
  let them run in parallel.
- [ ] **Other environment variables documented.** Apart from the test hooks, `src/` reads the environment in about 24
  places. A short table in [Development](development.md) of which variables Kestrel looks at, and why, would help
  both users and debugging.

## Already on the to-do list

These would have been on this list, but are planned there in more detail:

- Check the file-safety guarantees, path by path.
- Security review of the admin helper.
- A tool check: which external tools work, in its own CI job.
- Every cache inside Kestrel's cache folder.
