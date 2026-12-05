# PrioMode

[![Windows build, test, and release](https://github.com/Eabusham2/PrioMode/actions/workflows/build.yml/badge.svg)](https://github.com/Eabusham2/PrioMode/actions/workflows/build.yml)

One small native Windows app that does what three of my tools did separately:

| Tab | Came from | What it does |
| --- | --- | --- |
| **Game mode**, Presets, Whitelist, Blacklist, Processes | [game-mode](https://github.com/Eabusham2/game-mode) | One switch (Ctrl+Alt+G) that keeps closing background junk while it is ON: Smart, Aggressive, Risk and Nuclear modes, presets, lists, dry run, service sweeping, restore on OFF. |
| **Game priority** | [MaxPrioGames](https://github.com/Eabusham2/MaxPrioGames) | Recognized games (110-game catalog, Steam/Epic discovery, Minecraft Java from its command line) and programs you add run at Realtime priority on every CPU. The old values come back when they close or PrioMode quits. |
| **Saved priorities** | [task-prio-memory](https://github.com/Eabusham2/task-prio-memory) | Remember a priority and/or CPU affinity for any program by exe name; it is applied every time that program starts. |

It is one `PrioMode.exe`: native C and C++ on Win32, no runtime, no service, no driver,
one tray icon, one settings folder.

## How the three work together

- **Game mode never closes a game.** Anything Game priority recognizes joins game mode's
  never-close tier, in every mode, even if it is blacklisted. Nuclear mode's promise to keep
  "detected games" now covers games you have alt-tabbed out of, not just the window in front.
- **Game mode keeps programs you saved a priority for**, unless you blacklisted them.
  Order: blacklist > saved priority > presets > mode rules.
- **A saved priority beats Game priority** for the values it sets. A game with a saved CPU
  list still gets Realtime; a game with a saved priority gets that priority instead.
- **On quit**, values Game priority set are restored (as MaxPrioGames did). Values from a
  saved priority stay (as Task Priority Memory did).
- **Set priority...** on the Processes tab opens the saved-priority editor for that process,
  with Apply now and Save, which replaces Task Priority Memory's Processes tab.
- The tray menu has game mode's ON/OFF and modes plus MaxPrioGames' "add an open window".
- **Run at Windows startup** uses MaxPrioGames' Task Scheduler logon task. It starts the app
  elevated in the tray without a UAC prompt, which GameMode's Run-key entry could not do.

## Settings

Everything lives in `%LOCALAPPDATA%\PrioMode`:

| File | Format | Imported on first run from |
| --- | --- | --- |
| `gamemode.ini` | GameMode's INI | `%USERPROFILE%\.gamemode\config.ini` |
| `games.ini` | MaxPrioGames' INI | `%LOCALAPPDATA%\MaxPrioGames\settings.ini` |
| `rules.json` | Task Priority Memory's `rules.json` | `%APPDATA%\TaskPrioMemory\rules.json` (+ `settings.json`) |

The old apps' files are only read, never changed.

## Command line

```text
PrioMode.exe --tray | --startup     start hidden in the tray
PrioMode.exe --show                 show the running copy
PrioMode.exe --quit                 ask the running copy to exit (restores game priorities)
PrioMode.exe --enable-startup       register the logon task, then exit
PrioMode.exe --disable-startup      remove it, then exit
PrioMode.exe --smoke-test r.json    self-test used by CI
PrioMode.exe --benchmark N r.json   idle footprint used by CI
```

Requires Windows 10 1809 or later, or Windows 11, x64. It asks for administrator rights to
close programs, stop services and set Realtime priority, like GameMode and MaxPrioGames did.

## Download

Every green build of `main` is published as a release with the exe, SHA-256 sums, the
smoke-test and integration reports, and the measured footprint:
[latest release](https://github.com/Eabusham2/PrioMode/releases/latest).

## Build and test

Visual Studio 2022 with C++ and CMake:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
./scripts/Test-PrioMode.ps1 -Executable ./build/Release/PrioMode.exe -Helper ./build/Release/backend_helper.exe
./scripts/Measure-Footprint.ps1 -Executable ./build/Release/PrioMode.exe
```

CI runs all of it on a Windows VM for every push:

- MaxPrioGames' own tests (catalog, Steam cache parser, matching, settings, and real
  Realtime/affinity/restore on a disposable process), now run against PrioMode's engine.
- Saved priorities on a real process: applied once, Apply all now, re-apply continuously,
  disabled rules, kept on quit, and combined with a game target.
- Game mode's verdicts with and without PrioMode's protection, on a real process.
- The rules file format, including Task Priority Memory files.
- The app itself: settings import from all three apps, every tab, the pickers and editor,
  single instance, tray start, `--quit`, the startup task, and an end-to-end run where game
  mode closes a blacklisted program but keeps a blacklisted game that is held at Realtime.
- An idle footprint measurement with limits on CPU, memory and threads.

## Repository layout

```text
originals/game-mode/         the three original repositories, unchanged,
originals/MaxPrioGames/      imported with their full git history
originals/task-prio-memory/
src/gamemode/   GameMode files PrioMode changed (window host, engine hook, settings path)
src/priority/   MaxPrioGames files PrioMode changed (engine + saved rules, settings path, startup task name)
src/rules/      Task Priority Memory's rule model and rules.json, ported to C++
src/app/        the two new tabs, the rule editor, and the bridge between C and C++
tests/, scripts/
```

Code that did not need changes compiles straight from `originals/`. Each copied file starts
with a comment that lists what changed.

## License

[MIT](LICENSE). Game names belong to their owners.
