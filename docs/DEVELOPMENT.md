# Native Studio development

AIMORA Studio uses the same CMake source and native development commands on Windows, Linux (including Arch Linux), and macOS; WSL is not required. Each operating system needs its own native compiler, Qt kit, and build output. A shared build configuration does not itself qualify a platform: each release still requires that platform's native build, tests, installation, and user journeys.

## Pinned toolchain

Use the exact Qt version and module policy in [`../dependencies/qt-lock.json`](../dependencies/qt-lock.json); do not silently substitute a system Qt version. CMake requires version 3.28 or newer, Ninja, and a C++20 compiler compatible with the selected Qt kit.

The Windows x64 MinGW Qt kit must use its matching MinGW toolchain. For Qt 6.11.2, use Qt's MinGW-w64 13.1 toolchain. The SDK must include the runtime modules in the lock, Qt Test, private GUI headers, and ShaderTools for the current renderer's shader build. Qt's [Windows configurations](https://doc.qt.io/qt-6/windows.html) define the supported compiler and operating system combinations.

Linux and macOS use the equivalent native Qt 6.11.2 kit and a compatible host compiler. Arch Linux may use `pacman` for CMake, Ninja, and compiler prerequisites, but the Qt kit must still match the pinned version and compiler ABI.

## Select the local Qt kit

Set `AIMORA_QT_ROOT` to the Qt kit directory containing `lib/cmake/Qt6/Qt6Config.cmake`. Keep SDKs outside the repository; no developer-specific absolute path is stored in CMake files.

Run the same commands from `AIMORAStudio` on Windows, Linux, or macOS to provision the locked SDK and run native development commands without shell-specific activation:

```text
julia tools/install-native-qt.jl
julia tools/native-dev.jl -- cmake --preset native
make quality
make install-check
```

For a non-default SDK location, use `--sdk-root DIRECTORY` with both Julia entry points, or `SDK_ROOT=DIRECTORY` with Make. For an independently provisioned Qt kit, use `--qt-root KIT` with the command wrapper or `AIMORA_QT_ROOT=KIT` with Make:

```text
julia tools/native-dev.jl --qt-root /path/to/Qt/6.11.2/gcc_64 -- cmake --preset native
make quality AIMORA_QT_ROOT=/path/to/Qt/6.11.2/gcc_64
```

Use the actual installation paths chosen on that host. The Julia wrapper selects the Qt runtime, plugin paths, and matching managed Windows MinGW toolchain only for its child command; it never changes the parent terminal or global PATH. Linux and macOS require a compatible host compiler. Changing compiler after configuration requires a fresh build directory. The two former PowerShell helpers have been replaced, not retained as parallel implementations.

## Configure, build, and test

From `AIMORAStudio`, without shell-specific environment setup:

```text
make configure
make build
make test
```

The preset uses an isolated `build/native` directory, enables CTest and warnings as errors, and exports compile commands. The existing `dev`, `release`, `quality`, and `sanitizers` presets remain available. Each operating system creates its own build; use separate checkouts or build directories for different compiler kits and architectures.

## Installed shell qualification

Windows installation deploys the selected Qt kit's runtime libraries, native plugins, and compiler runtime through Qt's CMake deployment API. Julia and canonical engineering packages remain separate prerequisites; this does not bundle a second engineering runtime.

After installation, run the repository-owned check with the actual installed executable path:

```sh
cmake -DAIMORA_INSTALLED_EXECUTABLE=/path/to/installed/aimora-studio -P cmake/VerifyInstalledShell.cmake
```

On Windows, the executable ends in `.exe`. The check runs both light and dark shell startup, clears external Qt plugin overrides, and on Windows removes SDK and compiler directories from PATH. It uses the native platform plugin, not the offscreen test plugin; Linux and macOS require a native display session. Passing this check proves installed shell startup only, not a complete installer, connected Julia journey, signing, or cross-platform qualification.

## Sanitizer development

The default Windows Qt kit uses MinGW. Use `julia tools/install-native-qt.jl --compiler msvc` or `make qt-install QT_COMPILER=msvc` to provision the matching MSVC Qt kit when Visual Studio BuildTools with the C++ workload is installed; Julia imports the vendor-provided developer environment into the child process without changing the parent shell. Use `make sanitize QT_COMPILER=msvc` for Windows native AddressSanitizer checks and `make sanitize-integration QT_COMPILER=msvc` for the connected Julia workflows. Linux/macOS use `make sanitize` with the native compiler's AddressSanitizer/UndefinedBehaviorSanitizer runtime. Override `SDK_ROOT` and `SANITIZER_BUILD_DIR` to use isolated SDK and build directories. The native-only target deliberately excludes Julia-connected tests; the integration target requires the sibling Platform checkout. MSVC provides ASan here, not UBSan or a leak-sanitizer claim, and prebuilt Qt itself is not instrumented.

## Native host readiness

Install Julia, CMake 3.28+, and Ninja first; Linux and macOS additionally need a compatible native C++ compiler and platform development libraries. `make qt-install` or `julia tools/install-native-qt.jl` reads the Qt lock and verifies repository metadata and downloaded archives against SHA-256 values obtained from `download.qt.io`. These publisher-provided hashes protect transfer integrity, not independent publisher authentication. Windows derives its matching MinGW compiler from Qt's dependency metadata. SDK defaults are `%LOCALAPPDATA%/AIMORA/Qt`, `$XDG_DATA_HOME/AIMORA/Qt` (or `~/.local/share/AIMORA/Qt`) on Linux, and `~/Library/Application Support/AIMORA/Qt` on macOS; downloaded archives are cached in the SDK's `.downloads` directory. New receipts use TOML and record URLs and hashes; the command wrapper also accepts the previous Windows JSON receipt after checking the actual locked Qt version.

The bootstrap uses Qt's public package archives and Julia standard libraries; it does not need PowerShell, Bash, Python, a Qt Account, or `aqtinstall`. Automatic kit selection covers Windows x64 MinGW, Linux x64/GCC and ARM64/GCC when the locked publisher repository provides that kit, and the macOS universal Clang kit. Existing unmanaged SDK directories are not overwritten. The official graphical installer and manually provisioned native kits remain supported through `--qt-root`; Windows ARM64/MSVC requires such a compatible manual kit and compiler environment. A shared script does not prove installation on an untested architecture; native qualification remains required.

Do not disable archive hash or signature checks to work around a blocked mirror. If the official installer cannot reach its repository, repair the host proxy/mirror path or use an approved CI/build host; an incomplete Qt SDK is not a ready environment.

## Drafting precompilation

The Service package has a bounded PrecompileTools workload for common canonical drafting transactions. Provision and precompile the Service environment before an interactive session; the first cache build is setup work and must be reported separately from service startup and first-edit latency. Its temporary drawing is not a user project, and it starts neither a service listener nor a study worker. Julia's ordinary package and dependency invalidation still applies after source changes; no machine-specific system image is required.

Precompilation reduces admitted first-use costs but does not qualify all commands, eliminate every cold compilation, or prove rendering and IPC budgets. Keep cold and warm timing evidence separate.

From the workspace root, measure Service package load, create, first curve transactions and save/reopen without loading the Test framework:

```sh
julia --startup-file=no --history-file=no --threads=1 --project=AIMORAPlatform/AIMORAService AIMORAPlatform/AIMORAService/test/drafting_startup_profile.jl
```

The profile uses an isolated temporary project and checks reopened scene equality. Its JSON timings are local Service measurements, not native IPC or displayed-frame latency; report cache-generation cost separately and do not compare different harnesses as an equal-workload speedup.

## Connected drafting checks

Run `make quality` for the native warning, static-analysis, and ordinary CTest checks. Run `make integration` for all Julia-connected drafting journeys, or `make integration-case CASE=nativeDimensionsTablesAndHatchesRoundTrip` for one named journey. These commands work with GNU Make on Windows, Linux, and macOS; select the host's Qt kit as described above.

The connected gate discovers the executable QtTest journeys and registers each as a separate CTest case. Every case owns an isolated temporary workspace and service endpoint. `INTEGRATION_JOBS` defaults to three and accepts only one, two, or three; each Julia service and BLAS runtime uses one thread. Use `make integration INTEGRATION_JOBS=1` when available host memory requires serial execution. Keep the aggregate service and test memory within the workspace's 14 GiB development ceiling.
