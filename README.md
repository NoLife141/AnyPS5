<div align="center">

# AnyKyty

**PS5 games as native Linux and Windows programs, with the Kyty graphics core on Vulkan.**

[![CI](https://img.shields.io/github/actions/workflow/status/simnJS/AnyPS5/anykyty.yml?branch=AnyKyty&label=CI&logo=githubactions&logoColor=white)](https://github.com/simnJS/AnyPS5/actions/workflows/anykyty.yml)
[![Licence: GPL-2.0](https://img.shields.io/badge/licence-GPL--2.0-blue)](LICENSE)
[![Platforms: Linux, Windows](https://img.shields.io/badge/platforms-Linux%20%7C%20Windows-0a7bbb)](https://github.com/simnJS/AnyPS5/blob/AnyKyty/docs/dev/START_HERE.md#build)
[![GPUs: NVIDIA, AMD](https://img.shields.io/badge/GPUs-NVIDIA%20%7C%20AMD-555555)](https://github.com/simnJS/AnyPS5/blob/AnyKyty/README.md#status)
[![Good first issues](https://img.shields.io/github/issues/simnJS/AnyPS5/good%20first%20issue?label=good%20first%20issues&color=7057ff)](https://github.com/simnJS/AnyPS5/issues?q=is%3Aissue+is%3Aopen+label%3A%22good+first+issue%22)
[![Discussions](https://img.shields.io/github/discussions/simnJS/AnyPS5?label=discussions)](https://github.com/simnJS/AnyPS5/discussions)
[![Managed with HangarAI](https://img.shields.io/badge/managed%20with-HangarAI-7aa2f7?labelColor=14151d&logo=data:image/svg%2bxml;base64,77u/PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHZpZXdCb3g9IjAgMCAxMDI0IDEwMjQiIHdpZHRoPSIxMDI0IiBoZWlnaHQ9IjEwMjQiIHJvbGU9ImltZyIgYXJpYS1sYWJlbD0iSGFuZ2FyQUkiPgogIDxkZWZzPgogICAgPGxpbmVhckdyYWRpZW50IGlkPSJ0aWxlIiB4MT0iMCIgeTE9IjAiIHgyPSIwLjQyIiB5Mj0iMSI+CiAgICAgIDxzdG9wIG9mZnNldD0iMCIgc3RvcC1jb2xvcj0iIzI0MjczOSIgLz4KICAgICAgPHN0b3Agb2Zmc2V0PSIxIiBzdG9wLWNvbG9yPSIjMTQxNTFkIiAvPgogICAgPC9saW5lYXJHcmFkaWVudD4KICA8L2RlZnM+CiAgPHJlY3Qgd2lkdGg9IjEwMjQiIGhlaWdodD0iMTAyNCIgZmlsbD0idXJsKCN0aWxlKSIgLz4KICA8cmVjdCB4PSIyMDAiIHk9IjIwMCIgd2lkdGg9IjI2MCIgaGVpZ2h0PSI2MjQiIGZpbGw9IiM3YWEyZjciIC8+CiAgPHJlY3QgeD0iNTM4IiB5PSIyMDAiIHdpZHRoPSIyODYiIGhlaWdodD0iMjYwIiBmaWxsPSIjYzBjYWY1IiAvPgogIDxyZWN0IHg9IjUzOCIgeT0iNTM4IiB3aWR0aD0iMjg2IiBoZWlnaHQ9IjI4NiIgZmlsbD0iI2MwY2FmNSIgLz4KPC9zdmc+Cg==)](https://hangarai.dev)

**[Start here](https://github.com/simnJS/AnyPS5/blob/AnyKyty/docs/dev/START_HERE.md)** · **[Roadmap](https://github.com/simnJS/AnyPS5/issues?q=is%3Aissue+is%3Aopen+in%3Atitle+%22Start+here%22)** · **[Test a game](https://github.com/simnJS/AnyPS5/issues/141)** · **[Architecture v2](https://github.com/simnJS/AnyPS5/issues/168)**

</div>

AnyKyty takes a PS5 game you dumped yourself and turns it into a program your PC runs directly: no emulator, no virtual machine. The [AnyPS5](https://github.com/boykopovar/AnyPS5) [relinker](https://github.com/simnJS/AnyPS5/tree/AnyKyty/core/relinker) converts the game once, AnyPS5's [system libraries](https://github.com/simnJS/AnyPS5/tree/AnyKyty/core/libs/prx) answer its calls, and the Kyty graphics core turns its GPU work into Vulkan. It is young and experimental, built from source, and moving fast.

## Launcher

<p><img src="docs/images/launcher-library.png" alt="AnyKyty Launcher library with a fake title" width="680"></p>

<p><img src="docs/images/launcher-shaders.png" alt="Shader preparation: the nine precook steps with their state, time and live log" width="680"></p>

## Build and run

Use CMake 3.28+, Ninja, a C++20 compiler, and Qt 6.4+ with Core, Gui, Widgets, and Network (and Test for the tests). On Windows, use an x64 Visual Studio developer shell and a Qt kit built with `-static -static-runtime`. Add `-DCMAKE_PREFIX_PATH=<Qt kit>` to the first command when Qt is outside CMake’s search path.

On Debian or Ubuntu, install the build dependencies first:

```sh
sudo apt-get install -y cmake ninja-build g++ qt6-base-dev qt6-base-dev-tools libgl-dev
```

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build
cmake --install build --prefix dist
```

Open `dist/anykyty-launcher.exe` on Windows or `dist/bin/anykyty-launcher` on Linux. On Linux, `cmake --install build --prefix ~/.local` puts the launcher in `~/.local/bin` and adds it, with its icon, to the application menu.

## First run

The first start asks for two folders:

- the **AnyKyty build folder**, the one you built AnyKyty in. The launcher reads the source checkout from its `CMakeCache.txt`, and finds the relinker, the runtime libraries and the precook tools from there;
- the **game folder**, the folder of the converted title. The launcher finds the executable in it, the data folder `app0`, and the title ID and version in `app0/sce_sys`.

Everything else has a default that Runtime setup and Edit game can change. The launcher keeps its library in `~/.local/share/AnyKyty/Launcher` on Linux (`$XDG_DATA_HOME` is honoured) and in `%LOCALAPPDATA%\AnyKyty\Launcher` on Windows; `--data-dir` or `ANYKYTY_LAUNCHER_HOME` choose another folder.

## Shader preparation

The Shaders page runs the precook of [docs/user/PRECOOK.md](https://github.com/simnJS/AnyPS5/blob/AnyKyty/docs/user/PRECOOK.md) as nine visible steps. **Prepare shaders** runs them in order. The list shows each step's state (pending, running, done, failed or skipped), its time, and what it found; the log under it follows the running step, and a click on a step shows that step's log. The total is at the top of the list.

| Step | What the launcher runs | Skipped when |
|---|---|---|
| 1. Build the precook tool and read the stamp | `tools/precache/build-precache <build> <store>/precache-tool`, then `cache_store.py stamp <build>` | the tool is newer than the build and holds the same stamp header |
| 2. Name the title | nothing: the stem is `<TITLE_ID>_<APP_VER>` | never |
| 3. Collect what to precook | `precache inventory` (with `--auto-bindings`, `--program-recipes` and the effect bundle when there is one), `precache prepare`, `precache prepare-graphics` | the same data folder and executable were already scanned, and the tool did not change |
| 4. Fill the store | `cache_store.py init` for each manifest, and for the manifest of earlier play when the game folder has one; `status` | the store already holds those exact files |
| 5. Precook on the GPU | `cache_store.py prepare` for a new work folder, `driver-cache-env`, `signature`, then `kyty_precache` under `gdb` with `crash_gdb.py`, `nice` and `systemd-run --user --scope -p MemoryMax=…` | the same stamp was precooked with the same shared manifest |
| 6. Recover after a driver crash | on exit 139 with a `[precook-crash]` line: `cache_store.py refuse <hash>` and `drop <hash>`, then step 5 again | the driver did not crash |
| 7. Keep the result under the stamp | `cache_store.py import-stamp`, `index-binaries`, `status` | already kept for this stamp and manifest |
| 8. Start the title with it | `cache_store.py prepare <game>/_PipelineCache` | the game's cache already holds this stamp |
| 9. Check that nothing compiles in game | `tools/kyty_precook_audit.py <session log> --require-zero`, after the next session | no session is waiting to be checked: it shows the last result |

The store is `precook-store` in the game folder unless Edit game names another folder (step 5 needs up to 100 GB). The effect bundle is optional: name it in Edit game if the title has one. Without it, step 3 runs without `--graphics-bundle` and the graphics stages are built in game. When the game's `app0` is a folder of links into another folder, the scan reads that folder, because the inventory skips links.

- **Stop** stops the running step. During step 5 it sends one SIGTERM to `kyty_precache`, which finishes the compilations in flight, saves, and exits; never kill it harder. **Prepare shaders** then skips what is done and step 5 resumes where it stopped. A run that reaches its time limit (exit 124) resumes the same way.
- A driver crash is recovered without help: step 6 refuses the shader that `crash_gdb.py` named and step 5 resumes. Without `gdb` the crash cannot name the shader, and the step fails with what to do next.
- **Options → CPU steps only** runs steps 1 to 4, which need no GPU.
- After step 8, **Play** starts the title with the precook's driver cache settings and `KYTY_RT_STATS=0`, without `DISPLAY` in a Wayland session. The first session runs with the compile audit on. When the title exits, the launcher merges the session into the store (`cache_store.py merge`, with `--recover` after a crash) and step 9 reports the pipeline compilations and the shader translations that happened in game. Without Wayland the title keeps `DISPLAY`, so it does not share the driver cache written by the precook; the step says so.
- The steps run on Linux. On Windows the page says so; use `tools/precache/precook_gui.py` there.

## Follow a precook started elsewhere

Every precook, whether the **Prepare shaders** button or `anykyty-agent cook` starts it, runs the same step runner and records itself in `$XDG_STATE_HOME/anykyty/precook/` (default `~/.local/state/anykyty/precook/`; `%LOCALAPPDATA%\AnyKyty\precook` on Windows):

- `<stem>.json` is rewritten atomically (temporary file, then rename) at every change and at least every 2 seconds. It holds the schema version, the stem, the stamp, the store, the pid, `started_at` and `updated_at` (milliseconds since the epoch), the nine steps (state, start, end, detail, path of the log), the progress (`done`, `total`, `unit`, `eta_seconds`, read from the `precook-progress` lines of `kyty_precache`; null when the tool gives none) and, once it ended, the result (`finished`, `failed` or `stopped`, with a message).
- `<stem>.logs/<n>-<step>.log` is the log of each step, a plain file you can `tail -f`.
- `<stem>.lock` keeps one run per stem. A second run is refused with the pid of the first, from the button as from the CLI.

The launcher watches that folder. A run is **active** when its pid is alive and `updated_at` is under 10 seconds old. The Shaders page then shows it live, with the same step list, log, progress and total, and "Started outside the launcher (pid N)". **Prepare shaders** stays off while it runs. **Stop** sends SIGTERM to that pid: the runner stops at a clean point (during step 5, `kyty_precache` finishes its compilations and saves), and the next run resumes. A run started by another launcher window can only be stopped from that window. A run whose pid died without an end shows "Interrupted at step n", and **Prepare shaders** resumes it. A run whose title is not in the library still shows, named by its stem, follow only.

<p align="center"><img src="docs/images/launcher-follow.png" alt="The Shaders page following a precook started by anykyty-agent, with fake data" width="860"></p>

## Agent commands

`cook`, `status` and `stop` do not need the launcher window. The other commands talk to the open launcher; use `--data-dir` when working with a separate profile. Run them from the directory containing the agent, using `./anykyty-agent` on Linux or `.\anykyty-agent.exe` in PowerShell.

```text
./anykyty-agent cook GAME_ID                  # the nine steps of a library game, with their live log
./anykyty-agent cook --build ~/AnyKyty/build --game ~/Games/a-title
./anykyty-agent cook --build B --game G --app0 G/app0 --store S --bundle FILE --title ID --version V
./anykyty-agent cook GAME_ID --cpu-only       # steps 1 to 4, no GPU
./anykyty-agent cook GAME_ID --seconds 28800 --no-log --detach
./anykyty-agent status [--all]                # active and last runs, steps and progress
./anykyty-agent stop [STEM]                   # SIGTERM at a clean point; cook again to resume
./anykyty-agent games
./anykyty-agent prepare GAME_ID
./anykyty-agent launch GAME_ID
./anykyty-agent recent-log
./anykyty-agent close-game
./anykyty-agent launcher-status
```

`cook` reads nothing from the launcher's saved settings except the game you name with `GAME_ID`; every path can be given on the command line, and an option overrides the library. Without `GAME_ID`, `--build` and `--game` are enough: the checkout, the executable, the data folder (`app0` in the game folder), the title ID and the version are found as in the launcher, and the store is `precook-store` in the game folder. `cook` prints each step when it starts and when it ends, with its time and result, and the log of the running step unless `--no-log`. Exit codes: 0 done, 1 failed, 2 wrong usage, 3 stopped (run it again to resume), 4 another run of the same title is active. SIGTERM and SIGINT stop it at a clean point like **Stop** does; send them once.

## Network and privacy

The launcher sends nothing over the network unless you turn on **Check for launcher updates at startup** in Launcher setup; it is off by default. When on, it sends one HTTPS GET request for the launcher's `VERSION` file on GitHub at each start, with these headers and no others: `Accept: text/plain`, `Accept-Encoding`, `Accept-Language: en-US`, `Cache-Control: no-cache`, `Pragma: no-cache`, `User-Agent: Mozilla/5.0`. GitHub sees your IP address. The launcher has no telemetry: the progress it shows is read from the logs of the processes it starts, on your PC. Clone, Check upstream and Fast-forward run `git` against the AnyKyty repository only when you press them.

## Linux notes

- Sparse Btrfs archives (`.tar`) open only on Windows. On Linux, mount the image yourself and choose **Mounted external App0 folder** in Edit game.
- **Build runtime** configures with `gcc` and `g++`, as [BUILD.md](https://github.com/simnJS/AnyPS5/blob/AnyKyty/docs/dev/BUILD.md) does.
- The precook needs `python3` (3.11 or newer), `gdb` to recover from driver crashes, and `systemd-run` for its memory ceiling; without `systemd-run` it runs without a ceiling and says so.
