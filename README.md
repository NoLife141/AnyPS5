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

The native Windows and Linux launcher manages your game library, prepares runtimes, and reports shader precook progress. In **Runtime setup**, choose your AnyKyty checkout or existing tools. Use **Add a game** to point the launcher at your local game files. **Upstream** lets you clone a branch, with `AnyKyty` selected by default.

In **Launcher setup**, you can open the active profile folder or turn off **Check for updates at startup**. The launcher compares its build version with the raw [VERSION](https://raw.githubusercontent.com/simnJS/AnyPS5/launcher/VERSION) file.

<p><img src="docs/images/launcher-library.png" alt="AnyKyty Launcher library with the three demo games" width="680"></p>

<p><img src="docs/images/launcher-shaders.png" alt="Shader preparation for Night Circuit with sample precook activity" width="680"></p>

## Build and run

Use CMake 3.28+, Ninja, a C++20 compiler, and Qt 6.4+ with Core, Gui, Widgets, and Network. On Windows, use an x64 Visual Studio developer shell and a Qt kit built with `-static -static-runtime`. Add `-DCMAKE_PREFIX_PATH=<Qt kit>` to the first command when Qt is outside CMake’s search path.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
cmake --install build --prefix dist
```

Open `dist/anykyty-launcher.exe` on Windows or `dist/bin/anykyty-launcher` on Linux.

## Agent commands

Open the launcher first. Run these commands from the directory containing the agent, using `./anykyty-agent` on Linux or `.\anykyty-agent.exe` in PowerShell. Use `--data-dir` on both programs when working with a separate profile.

```text
./anykyty-agent games
./anykyty-agent status
./anykyty-agent prepare GAME_ID
./anykyty-agent launch GAME_ID
./anykyty-agent cook GAME_ID --seconds 3600
./anykyty-agent recent-log
./anykyty-agent stop-cook
./anykyty-agent close-game
```
