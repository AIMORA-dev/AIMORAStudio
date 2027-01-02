# AIMORA Studio

[![Studio CI](https://github.com/AIMORA-dev/AIMORAStudio/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/AIMORA-dev/AIMORAStudio/actions/workflows/ci.yml)
[Platform architecture](https://github.com/AIMORA-dev/AIMORAPlatform) · [Engineering manual](https://aimora-dev.github.io/AIMORAResources/)

AIMORA Studio is the desktop editor for power system diagrams. Build a single-line diagram, insert equipment and inspect its properties. In a packaged installation, you can also launch a licensed study.

The editor uses C++20 and Qt Widgets. It communicates with a separate engineering service through the [native client protocol](packages/protocol/). See the [client configuration](packages/protocol/include/aimora/studio/protocol/client_configuration.hpp) for the connection settings. For a study you can explore in a browser, open the [breaker voltage example](https://aimora-dev.github.io/switching/).

## Sign in to the desktop editor

Open **AIMORA Center** from the sign-in dialog. Sign in with your AIMORA account, check that the eight characters in your browser match Studio, and approve. Return to Studio and select **Continue** within five minutes. A valid device license can open a matching packaged installation offline until the subscription expires.

Choose **Remember me** in Center to reconnect online for up to one year on a personal computer. Studio uses Windows Credential Manager, macOS Keychain or Linux Secret Service. On Linux, install the system `secret-tool` utility and unlock the desktop keyring to save a sign-in. If the keyring is unavailable, you can still sign in for the current session. Use `--switch-account` to sign in with a different account. Sign out in Center to end online reconnection. If the code expires, select **Get a new code**.

In compatible packaged builds, choose **Activate AIMORA** on startup or **License → Activate AIMORA** in the editor. Match the displayed code in Center and accept the approved agreement. After accepting a renewal, choose **License → Install renewal**. If Windows blocks the assistant, use the signed installer’s publisher-verification instructions or ask your administrator.

A free account opens the editor. Production simulations also require [separate activation](https://github.com/AIMORA-dev/.github/blob/main/ACCESS.md). Public source checks and noninteractive smoke tests remain available without signing in.

## Review an AI proposal

Open an editable drawing and choose **Tools → Review AI proposal**. Select a drawing annotation or one balanced load and scenario. Check the visible coordinates, view, revision and selected values before choosing **Start local review**. Share the temporary folder path only with a trusted local assistant using [AIMORA Skills](https://github.com/AIMORA-dev/AIMORASkills). Keep the dialog open.

Studio waits five minutes for one line, rectangle or load suggestion. Check the dashed drawing preview before applying an annotation. For a load, choose **Review demand** and inspect the nominal calculation before applying. This option requires the compatible balanced feeder and calculator service. Review any manually typed ratings separately.

Cancel to discard a proposal. If the project or view changes, start again. Studio removes the temporary folder on receipt or normal exit from the review. Do not store other files there. Save changes yourself. No project files, credentials or service tokens are included in the review context. Your assistant may send the shared values to its provider.

## Run a licensed study

Desktop integration is under test on Windows, macOS and Linux. Customer distribution remains on hold.

In a packaged Studio installation with the licensed runtime, choose **Studies → Run licensed study**. Select a trusted Julia study file and confirm the filename. The runtime checks your license and account before reading the script. Output appears in the study window. Relative paths start in the script folder. Save any results you need before closing the window.

Use **License → Install renewal** after accepting renewed terms in Center. For a new agreement, choose **License → Activate AIMORA**. This command runs a script independently of the open drawing.

## Current status

GUI030 delivers the first visible native application shell:

- native `QApplication` and `QMainWindow`;
- drawing-first workspace with only the menubar visible by default;
- File, Edit, View, Draw, Modify, Electrical, Studies, Results, Output, Tools, and Help menus;
- hidden-on-start Project Browser, Inspector, and Command Line dock panels;
- dock, float, pin, hide, restore, reset, and corrupt-layout recovery behavior;
- persisted `system`, `light`, and `dark` appearance modes;
- semantic theme tokens with committed light/dark fixtures and contrast checks;
- high-DPI pass-through policy;
- native About dialog;
- offscreen shell smoke tests and Qt Test automation.

The connected equipment section below covers workflows added after the initial shell.

## Insert equipment

In an editable model, point at the insertion location and type **breaker**, **cable** or **load**. You can also double-click empty space, press **Insert** or use **+ Add Equipment** for a preview at the center. Choose a result with the arrow keys. Press **Enter** or click a result once to place the default at the preview. The pointer can travel over the results without changing the insertion point. Use Ctrl+Shift+click to toggle an underlying route where it overlaps an equipment body. Select the equipment to edit **Model** and its inputs in the Inspector. An explicit variant such as **3w** asks for required values before placement.

Choose **Repeat** or press **Shift+Enter** to preview another item from the last family. Press **R** to rotate, click or press **Enter** to place, or press **Esc** to cancel. View-only results explain the restriction. Switch from a paper sheet to a model to edit equipment.

For a three-phase AC drawing such as Pump Station, search for **3w** to preview the three-winding transformer. Check **Model** and the terminal list in the Inspector and enter the tertiary voltage and rating. Dragging a model family from the library also opens its preview. Confirm the location after entering the required data. Selecting a placed transformer exposes additional nameplate data and winding load combinations. Clear incompatible values before changing models. A connected winding cannot be removed.

After placement, choose **Model** in the Inspector to preview the proposed symbol and terminals. Use **Find input** to jump to a rating or table. Double-click an editable cell or select it and press **F2** (**Fn+F2** on a Mac using media keys). Enter all values in each populated row. Choose **Apply** to commit or **Revert** to discard pending edits. Only committed terminals can be wired. Pump Station supports drawing edits and has no transformer study adapter.

Drag a selected symbol to move it, or use **Move by…** and enter a displacement such as `4,2` in drawing units. Drag its size grip or use **Symbol size…** with a factor such as `1.5` to enlarge that projection by 50% about its center. Zoom changes only the view.

If a larger symbol would collapse or reverse an attached lead, reduce the factor or move the adjacent bend first. When a wire crosses a label, check the status bar and the sheet preview. Adjust the placement or undo the move before plotting. The warning checks the text bounds and can flag space between characters.

Snapping equipment aligns a terminal. Use **Electrical Connection (Wire)** to connect two open terminals or extend an existing junction. A cable has its own identity and physical length. Moving the cable drawing leaves its specified length unchanged. A drafting line does not connect equipment.

## Equipment integration checks

The connected Qt test uses the local Julia Service, a temporary writable copy of `AIMORAResources/AIMORACases/examples/core/industrial_feeder/pump_station.aimora.yaml` and a new compact drawing. Use the same workspace revisions for Studio, Platform, Resources and the Engine. Configure the sibling Service environment first. To include the calculated series RLC regression, set `AIMORA_STUDY_SOLVER_PATH` to an installed production backend before configuring CMake and keep it set through CTest. A public checkout without that backend can run the drawing checks. Run from the workspace root with a desktop session and Qt on the application search path.

### macOS

```sh
export AIMORA_NATIVE_JULIA_EXECUTABLE="$(command -v julia)"
export AIMORA_NATIVE_SERVICE_PROJECT="$PWD/AIMORAPlatform/AIMORAService"
export JULIA_NUM_THREADS=1 OPENBLAS_NUM_THREADS=1 QT_QPA_PLATFORM=cocoa QTEST_FUNCTION_TIMEOUT=1800000
cmake -S AIMORAStudio -B AIMORAStudio/build -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release -DAIMORA_NATIVE_JULIA_EXECUTABLE="$AIMORA_NATIVE_JULIA_EXECUTABLE" -DAIMORA_NATIVE_SERVICE_PROJECT="$AIMORA_NATIVE_SERVICE_PROJECT"
cmake --build AIMORAStudio/build --config Release --target aimora_studio_julia_drafting_tests
ctest --test-dir AIMORAStudio/build -C Release -R '^aimora[.]julia-(equipment[.]|drafting[.]quickInsertEquipment$)' --no-tests=error --output-on-failure
```

### Windows PowerShell

```powershell
$env:AIMORA_NATIVE_JULIA_EXECUTABLE = (Get-Command julia.exe).Source
$env:AIMORA_NATIVE_SERVICE_PROJECT = (Resolve-Path AIMORAPlatform/AIMORAService).Path
$env:JULIA_NUM_THREADS = '1'
$env:OPENBLAS_NUM_THREADS = '1'
$env:QT_QPA_PLATFORM = 'windows'
$env:QTEST_FUNCTION_TIMEOUT = '1800000'
cmake -S AIMORAStudio -B AIMORAStudio/build -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release "-DAIMORA_NATIVE_JULIA_EXECUTABLE=$env:AIMORA_NATIVE_JULIA_EXECUTABLE" "-DAIMORA_NATIVE_SERVICE_PROJECT=$env:AIMORA_NATIVE_SERVICE_PROJECT"
cmake --build AIMORAStudio/build --config Release --target aimora_studio_julia_drafting_tests
ctest --test-dir AIMORAStudio/build -C Release -R '^aimora[.]julia-(equipment[.]|drafting[.]quickInsertEquipment$)' --no-tests=error --output-on-failure
```

For multi-configuration generators the executable is in the configuration subdirectory, such as `tests/Release`. For single-configuration generators use `tests` directly. The connected checks require a working Service process. The ordinary Qt-only test matrix does not establish this result.

## Frozen desktop architecture

```text
AIMORAStudio
    C++20
    Qt 6.11.2 Widgets
    CMake 3.28 or newer
    native Windows, macOS, and Linux application
            |
            | authenticated local socket or named pipe
            v
AIMORAService.jl
    canonical project, revisions, transactions, schemas, jobs, and artifacts
            |
            | bounded worker protocol
            v
AIMORA study worker
    AIMORA.jl and AIMORASolvers.jl numerical execution
```

The primary desktop application has no Electron, Chromium, Node.js runtime, Tauri, Rust, React, TypeScript, browser webview, Qt Quick, or QML dependency. Julia is not embedded into the GUI process for the first release.

## Repository layout

```text
apps/studio/           Native application target and startup policy
packages/core/         Product/version and common native foundation
packages/protocol/     Bounded generated-client configuration boundary
packages/canvas/       Renderer-neutral viewport foundation
packages/inspector/    Native panel-state foundation
packages/commands/     Deterministic command registry foundation
packages/themes/       Theme modes, tokens, palette, persistence, controller
packages/shell/        Main window, menus, drawing surface, docks, layout state
cmake/                 Warnings, analysis, sanitizers, install, contracts
tests/                 Native unit, shell, fixture, and source-structure tests
dependencies/          Exact Qt/tooling and licence inventory
```

No package in this repository owns physical equipment equations, topology, units, readiness, study calculations, result validity, or full project state.

## Build

On Ubuntu 24.04, install the development libraries Qt GUI needs before configuring CMake.

```bash
sudo apt-get update
sudo apt-get install -y libglvnd-dev libxkbcommon-dev libegl-dev libvulkan-dev
```

Prerequisites:

- CMake 3.28 or newer;
- a C++20 compiler supported by the selected Qt build;
- Qt 6.11.2 with Core, Gui, Widgets, Network, PrintSupport, Concurrent, and Test;
- Ninja for the supplied local presets, or another CMake generator when configuring manually.

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

A generator-neutral manual build is also supported:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Run the application:

```bash
./build/apps/studio/aimora-studio
```

Run the committed light/dark shell smoke target:

```bash
cmake --build build --target aimora_studio_smoke
```

Useful command-line options:

```text
--theme system|light|dark
--reset-workspace
--windowed
--shell-smoke
--architecture
--version
```

## Shell behavior

The first launch opens maximized unless a valid saved workspace exists or `--windowed` is supplied. Only the menubar and central drawing surface are visible initially.

Use **View** to show:

- Project Browser — `Ctrl+Shift+E`;
- Inspector — `F4`;
- Command Line — `Ctrl+9`.

Each panel can dock, float, hide, or be pinned through its native context action. Window geometry, dock state, and pin state are user settings and never enter the engineering project or physical hash.

The View menu also selects system, light, or dark appearance and can reset corrupted or unwanted workspace layout. Screen appearance is independent of future paper-space, plot-style, PDF, and DXF semantics.

## Quality gates

The repository includes:

- strict GCC, Clang, and MSVC warnings;
- optional warnings-as-errors;
- `.clang-format` and `.clang-tidy`;
- AddressSanitizer and UndefinedBehaviorSanitizer configuration;
- Qt Test coverage of foundation, themes, menus, docks, persistence, recovery, and rendering;
- committed semantic light/dark fixtures;
- CMake source-tree, formatting, and fixture verification scripts;
- installation/export and archive-package foundations;
- native CI definitions for Windows, macOS, and Linux.

No implementation script or source used by GUI030 is kept only in a temporary directory. The application, CMake verification scripts, fixtures, tests, and CI definition are tracked in this repository.

See [ARCHITECTURE.md](ARCHITECTURE.md) for the frozen ownership and future product boundary.

[Contributing](CONTRIBUTING.md) · [Release notes](CHANGELOG.md) · [Citation](CITATION.cff)

## Using AI tools

AI tools and agents may help you learn AIMORA, run studies and build noncommercial projects. Commercial use, including commercial AI training, needs written permission. Keep license and attribution notices, and do not use AI to bypass activation or obtain the private solver. See the [AI use policy](https://github.com/AIMORA-dev/.github/blob/main/AI-USE.md).

## Licence

This repository's AIMORA-authored content is distributed under the PolyForm Noncommercial License 1.0.0. Research, education, personal study, public-interest noncommercial use, and other purposes permitted by that licence are free; commercial use requires a separate [written agreement](https://aimora-access.ahmelkholy.workers.dev/contact). Interactive Studio sign-in and production runtime activation are described above. Clearly identified third-party material retains its own terms, and copies received under an earlier licence retain those prior grants.

Sheet previews and PDF export use the four bundled DejaVu Sans faces. The unmodified fonts come from [DejaVu Fonts](https://dejavu-fonts.github.io/) via Arch Linux `ttf-dejavu 2.37+18+g9b5d1b2f-8`. The [font licence and notices](packages/shell/resources/dejavu/LICENSE) travel with the application and are installed under `share/licenses/AIMORAStudio/DejaVu`. Studio registers the faces for its own process only.

Qt is an independent third-party dependency. Each distributed build must record the exact Qt edition, version, modules, licence route, notices, source/relinking obligations where applicable, and dependency inventory. This repository does not provide legal advice.
