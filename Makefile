# Portable native build entrypoint: `make quality` builds and tests the strict preset.
# Set AIMORA_QT_ROOT on Linux/macOS when Qt is outside the platform's standard paths.
.DEFAULT_GOAL := build

BUILD_JOBS ?= 2
INTEGRATION_JOBS ?= 3
ifeq ($(filter $(INTEGRATION_JOBS),1 2 3),)
$(error INTEGRATION_JOBS must be 1, 2, or 3)
endif
PRESET ?= native
JULIA ?= $(shell julia --startup-file=no -e 'print(joinpath(Sys.BINDIR, Sys.iswindows() ? "julia.exe" : "julia"))')
JULIA := $(JULIA)
SDK_ROOT ?=
QT_COMPILER ?= default
INSTALL_DIR ?= $(abspath build/install-$(PRESET))
SANITIZER_BUILD_DIR ?= build/sanitizer
NATIVE_ENV = "$(JULIA)" --startup-file=no tools/native-dev.jl --compiler "$(QT_COMPILER)" $(if $(strip $(SDK_ROOT)),--sdk-root "$(SDK_ROOT)",) $(if $(strip $(AIMORA_QT_ROOT)),--qt-root "$(AIMORA_QT_ROOT)",) --
AIMORA_SERVICE_PROJECT ?= $(abspath ../AIMORAPlatform/AIMORAService)
AIMORA_PROJECT_PACKAGE ?= $(abspath ../AIMORAPlatform/AIMORAProject)
AIMORA_DRAWING_FIXTURE ?= $(AIMORA_PROJECT_PACKAGE)/test/native_drawing_fixture.jl
CASE ?= canonicalDrawingCommitsSavesAndReopensThroughNativeTransport

.PHONY: qt-install bootstrap-test configure build test install install-check sanitize sanitize-integration quality integration integration-case release clean

CMAKE_CONFIGURE = $(NATIVE_ENV) cmake --preset $(PRESET)

qt-install:
	"$(JULIA)" --startup-file=no tools/install-native-qt.jl --compiler "$(QT_COMPILER)" $(if $(strip $(SDK_ROOT)),--sdk-root "$(SDK_ROOT)",)

configure:
	$(CMAKE_CONFIGURE)

bootstrap-test:
	"$(JULIA)" --startup-file=no tests/native_qt_bootstrap_tests.jl

build: configure
	$(NATIVE_ENV) cmake --build --preset $(PRESET) --parallel $(BUILD_JOBS)

test: build bootstrap-test
	$(NATIVE_ENV) ctest --preset $(PRESET)

install: build
	$(NATIVE_ENV) cmake --install build/$(PRESET) --prefix "$(INSTALL_DIR)"

install-check: install
	"$(JULIA)" --startup-file=no tools/check-installed-studio.jl "$(INSTALL_DIR)"

sanitize: bootstrap-test
	$(NATIVE_ENV) cmake -S . -B "$(SANITIZER_BUILD_DIR)" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON -DAIMORA_WARNINGS_AS_ERRORS=ON -DAIMORA_ENABLE_SANITIZERS=ON
	$(NATIVE_ENV) cmake --build "$(SANITIZER_BUILD_DIR)" --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --test-dir "$(SANITIZER_BUILD_DIR)" --output-on-failure -E julia

sanitize-integration: bootstrap-test
	$(NATIVE_ENV) cmake -S . -B "$(SANITIZER_BUILD_DIR)" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON -DAIMORA_WARNINGS_AS_ERRORS=ON -DAIMORA_ENABLE_SANITIZERS=ON -DAIMORA_NATIVE_JULIA_EXECUTABLE="$(JULIA)" -DAIMORA_NATIVE_SERVICE_PROJECT="$(AIMORA_SERVICE_PROJECT)" -DAIMORA_NATIVE_DRAWING_FIXTURE="$(AIMORA_DRAWING_FIXTURE)" -DAIMORA_NATIVE_INTEGRATION_CASE=
	$(NATIVE_ENV) cmake --build "$(SANITIZER_BUILD_DIR)" --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --test-dir "$(SANITIZER_BUILD_DIR)" --output-on-failure --parallel 1 -R "^aimora[.]julia"

quality: bootstrap-test
	$(NATIVE_ENV) cmake --preset quality -DAIMORA_NATIVE_JULIA_EXECUTABLE= -DAIMORA_NATIVE_SERVICE_PROJECT= -DAIMORA_NATIVE_DRAWING_FIXTURE= -DAIMORA_NATIVE_INTEGRATION_CASE=
	$(NATIVE_ENV) cmake --build --preset quality --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --preset quality

integration:
	$(NATIVE_ENV) cmake --preset quality -DAIMORA_NATIVE_JULIA_EXECUTABLE="$(JULIA)" -DAIMORA_NATIVE_SERVICE_PROJECT="$(AIMORA_SERVICE_PROJECT)" -DAIMORA_NATIVE_DRAWING_FIXTURE="$(AIMORA_DRAWING_FIXTURE)" -DAIMORA_NATIVE_INTEGRATION_CASE=
	$(NATIVE_ENV) cmake --build --preset quality --target aimora_studio_julia_drafting_tests --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --test-dir build/quality --output-on-failure --parallel $(INTEGRATION_JOBS) -R "^aimora[.]julia-drafting"

integration-case:
	$(NATIVE_ENV) cmake --preset quality -DAIMORA_NATIVE_JULIA_EXECUTABLE="$(JULIA)" -DAIMORA_NATIVE_SERVICE_PROJECT="$(AIMORA_SERVICE_PROJECT)" -DAIMORA_NATIVE_DRAWING_FIXTURE="$(AIMORA_DRAWING_FIXTURE)" -DAIMORA_NATIVE_INTEGRATION_CASE="$(CASE)"
	$(NATIVE_ENV) cmake --build --preset quality --target aimora_studio_julia_drafting_tests --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --test-dir build/quality --output-on-failure --parallel 1 -R "^aimora[.]julia-drafting"

release: bootstrap-test
	$(NATIVE_ENV) cmake --preset release
	$(NATIVE_ENV) cmake --build --preset release --parallel $(BUILD_JOBS)
	$(NATIVE_ENV) ctest --preset release

clean:
	$(NATIVE_ENV) cmake --build --preset $(PRESET) --target clean
