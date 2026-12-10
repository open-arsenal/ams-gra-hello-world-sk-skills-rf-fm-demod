# Contributing to RF FM Demod


## Prerequisites


Install the following tools for container and version-control operations:

- [Podman](https://podman.io/getting-started/installation) (or Docker)
- [podman-compose](https://github.com/containers/podman-compose) (`pip install podman-compose`)
- Git
- GNU Make


For default native host execution (`CONTAINER=0`), also install:

- A C++20 compiler (`gcc-c++` or Clang), CMake (`3.25` or newer), and Ninja (`ninja-build`)
- `clang-format` (`clang-tools-extra`, required by `scripts/format.sh` and `scripts/check_format.sh`)
- Python 3 (runs `scripts/generate_licenses.py`, `scripts/validate_rf_mel.py`, and CTest Python scripts)
- `readelf` (`binutils`, required by `scripts/validate_rf_mel.py`)
- [vcpkg](https://github.com/microsoft/vcpkg) at `VCPKG_ROOT` (defaults to `/opt/vcpkg`, pinned via `VCPKG_REF` in [`Containerfile`](Containerfile) and `builtin-baseline` in [`vcpkg.json`](vcpkg.json)). Manifest packages install in `VCPKG_INSTALLED_DIR` (`/build/vcpkg_installed` or `build/vcpkg_installed`): `boost-beast`, `boost-geometry`, `boost-ublas`, `boost-uuid`, `gtest`, `nlohmann-json`, and `spdlog`
- Optional host tools: Doxygen and Graphviz (`dot`) for native `make doc` builds, and `ffplay` for local TCP Pulse-Code Modulation (PCM) audio playback


For containerized execution (`CONTAINER=1`) and continuous integration, `make build-builder-image` builds `rf-fm-demod-builder:latest` and `rf-fm-demod-dev:latest` from [`Containerfile`](Containerfile). Those images include the C++20 toolchain, CMake, Ninja, `clang-format`, Doxygen, Graphviz, Python 3, `binutils`, `/opt/vcpkg`, and `/build/vcpkg_installed`.


## Building and testing locally


RF FM Demod uses the Unified Makefile Contract (`CONTAINER ?= 0`). By default, Make targets run directly on the host. When `CONTAINER=1` is set, Make runs commands inside the `rf-fm-demod-dev:latest` Podman container with the repository mounted at `/workspace`.


Target prerequisites run `ensure-interfaces` to resolve Agile Mission Suite (AMS) interface headers and the Radio Frequency (RF) MFA Encapsulation Layer (MEL) shared library:

- If `vendor/ams-interfaces/` is missing or incomplete on the host, `ensure-interfaces` copies `interfaces/rf-mel`, `interfaces/common-mel`, `libraries/ams-math`, and `libraries/ams-vita` from `/build/vendor/ams-interfaces` (inside the builder container) or clones them from Git. Container builds (`podman build -f Containerfile .`) fetch these repositories directly inside `Containerfile`.
- If `vendor/libs/librf_mel.so` is absent on the host, `ensure-interfaces` copies it from `/build/vendor/libs/librf_mel.so` or downloads `SQUALL_MEL_PACKAGE_URL` (failing fast on error) and validates it with `scripts/validate_rf_mel.py`. Container builds stage `/usr/lib64/libsquall_rf_mel.so` directly from `SQUALL_MEL_IMAGE` (`FROM ${SQUALL_MEL_IMAGE} AS squall-mel`).

```bash
# Run the full verification gate before opening a Merge Request (MR)
make gate

# Run the fast verification gate during iteration
make gate-fast

# Configure CMake with Ninja and compile all binaries and test targets into build/
make build

# Check C++ formatting with clang-format and compile all CMake targets
make check-fast
make check

# Compile all targets and run the CTest suite
make test-fast
make test

# Format all C++ headers and sources under include/, src/, tests/, and scripts/
make fmt

# Verify C++ formatting without modifying files
make fmt-check

# Verify that root governance files exist
make audit

# Generate THIRD_PARTY_LICENSES.html from installed vcpkg package copyright files
make licenses

# Generate Doxygen HTML API documentation into docs/api/
make doc

# Remove build artifacts, generated docs, license reports, SBOMs, and local vcpkg outputs
make clean
```

| Target | Command / behavior |
|---|---|
| `make gate` | Runs `check`, `test`, and `audit`. Run this target before opening an MR. |
| `make gate-fast` | Runs `check-fast` and `test-fast` for fast local feedback. |
| `make build` | Runs `ensure-interfaces`, configures CMake with Ninja (`CMAKE_BUILD_TYPE ?= Debug`), and builds all targets in `build/`. |
| `make check-fast` | Runs `ensure-interfaces`, checks formatting (`bash scripts/check_format.sh`), and compiles all CMake targets. |
| `make check` | Runs `check-fast`. |
| `make test-fast` | Runs `ensure-interfaces`, compiles all CMake targets, and runs `ctest --test-dir build --output-on-failure`. |
| `make test` | Runs `ensure-interfaces`, compiles all CMake targets, and runs `ctest --test-dir build --output-on-failure`. |
| `make fmt` | Formats `.h`, `.hpp`, and `.cpp` files under `include/`, `src/`, `tests/`, and `scripts/` (`bash scripts/format.sh`). |
| `make fmt-check` | Verifies `.h`, `.hpp`, and `.cpp` formatting with `clang-format --dry-run --Werror` (`bash scripts/check_format.sh`). |
| `make audit` | Verifies that `LICENSE`, `INTENT.md`, `README.md`, and `CONTRIBUTING.md` exist at the repository root. |
| `make licenses` | Runs `python3 scripts/generate_licenses.py` to generate `THIRD_PARTY_LICENSES.html`. |
| `make doc` | Runs `ensure-interfaces` and builds Doxygen HTML API documentation into `docs/api/` (`cmake --build build --target docs`). |
| `make clean` | Removes `build`, `dist`, `docs/api`, `THIRD_PARTY_LICENSES.html`, `sbom-*.cdx.json`, and `vcpkg_installed`. |


The [`Makefile`](Makefile) also provides `host-*`, `dev-*`, and `image-*` compatibility aliases that delegate to the canonical targets above.


### Containerized execution and image builds


To run Make targets inside the Podman development container or build container images locally:

```bash
# Build the builder and development images (rf-fm-demod-builder:latest and rf-fm-demod-dev:latest)
make build-builder-image

# Run verification gates inside rf-fm-demod-dev:latest
make gate-fast CONTAINER=1
make gate CONTAINER=1

# Build the production runtime image (rf-fm-demod:latest)
make build-runtime-image
make image
```


### RF MEL validation and integration smoke testing


Use the specialized validation targets when staging an RF MEL provider shared library or verifying end-to-end runtime integration:

```bash
# Validate the staged RF MEL ELF shared library (defaults to vendor/libs/librf_mel.so)
make validate-rf-mel
make rf-mel-artifact-validate

# Verify the canonical runtime artifact path and validate its ELF header and symbol exports
make rf-mel-runtime-artifact-path-check
make rf-mel-runtime-artifact-validate

# Build the development image and run the Compose-backed Squall RF MEL smoke test
make integration-smoke
```


`scripts/validate_rf_mel.py` verifies that `vendor/libs/librf_mel.so` is a non-empty Executable and Linkable Format (ELF) shared object for the target architecture. It also checks that the library exports `createAdminMEL`, `createC2MEL`, and `createDataMEL`. `make integration-smoke` runs `python3 tests/integration-smoke/run.py` using pre-staged `vendor/libs/librf_mel.so`, `rf-fm-demod-dev:latest`, `SQUALL_RF_IMAGE`, `SQUALL_COULOIR_IMAGE`, and `LA_CAL_HARNESS_IMAGE`.


### Running the service locally


Use the Compose targets to run the skill service defined in [`compose.yaml`](compose.yaml):

```bash
# Start the configured runtime image (podman-compose up)
make compose-up

# Build the runtime image from local source and start the service
# (podman-compose -f compose.yaml -f compose.build.yaml up --build)
make compose-build-up

# Start the development Compose overlay with /workspace mounted
# (podman-compose -f compose.yaml -f compose.dev.yaml up --build)
make compose-dev-up

# Run with the Hardware-in-the-Loop (HITL) configuration overlay
podman-compose -f compose.yaml -f compose.hitl.yaml up
```


## Code style and testing guidelines


### Code style and linting


- Format all C++ headers and sources (`.h`, `.hpp`, and `.cpp` under `include/`, `src/`, `tests/`, and `scripts/`) with `clang-format` using `make fmt`.
- Verify formatting with `make fmt-check` (`clang-format --dry-run --Werror`, included in `make check-fast` and `make check`).
- Write standard C++20 code (`CMAKE_CXX_STANDARD 20`, `CMAKE_CXX_EXTENSIONS OFF` in [`CMakeLists.txt`](CMakeLists.txt)).
- Resolve all compiler warnings. [`CMakeLists.txt`](CMakeLists.txt) enforces `-Wall -Wextra -Wpedantic -Werror` on GNU and Clang compilers through the `rf_fm_demod_warnings` target.
- Document public headers and runtime interfaces with Doxygen comments (`Doxyfile.in`). Verify that `make doc` builds `docs/api/` cleanly.
- When changing C++ dependencies, keep [`vcpkg.json`](vcpkg.json) and `VCPKG_REF` in [`Containerfile`](Containerfile) synchronized.


### Testing guidelines


- Test observable behavior, edge cases, and failure paths rather than internal implementation details.
- Run the CTest suite with `make test` or `make test-fast`. [`CMakeLists.txt`](CMakeLists.txt) registers GoogleTest suites (`fm_demod_test`), `rf_mel_loader_smoke_missing_library`, and `rf_mel_artifact_validator`.
- Prefer inline test inputs or established repository fixtures over ad-hoc external files. Repository fixtures include the signed 16-bit In-Phase and Quadrature (IQ) capture and golden audio in `tests/iq-data/` and mock MEL libraries in `tests/`.
- Do not grep source code, logs, or command output as test assertions.
- Do not test file existence or repository directory structure in unit tests.
- Cover one logical concept per test with a descriptive name.
- Use test doubles (`la-cal-mock-server` for Open Mission Systems (OMS) WebSocket Protocol (OWP) smoke tests and mock MEL shared libraries) for isolated tests. If you modify RF MEL loading, Digital Signal Processing (DSP), or Command and Control (C2) reporting, run `make integration-smoke`.


## Merge request guidelines


Before opening an MR, verify the following requirements:

1. **Full gate passes:** Run `make gate` (`make gate-fast` during iteration). Confirm that all formatting checks, builds, CTest suites, and root governance audits succeed.
2. **Code is formatted and warning-free:** Run `make fmt`. Run `make check` to confirm `clang-format` and the C++20 compiler (`-Wall -Wextra -Wpedantic -Werror`) report zero warnings.
3. **Tests cover the change:** Add or update behavioral tests in `tests/` for new logic and failure paths. If you modify RF MEL integration, audio streaming, or Universal Command and Control Interface (UCI) reporting, run `make integration-smoke`.
4. **Documentation is updated:** If you change configuration, interfaces, or runtime behavior, update [`README.md`](README.md) and affected files under [`docs/`](docs/).
5. **Commit messages are clear:** Describe what changed and why.


On merge requests and `main`, the CI pipeline ([`.gitlab-ci.yml`](.gitlab-ci.yml) via `ci-components/hwsk-service`) runs the following stages:

- Downloads and validates `libsquall_rf_mel-${SQUALL_MEL_VERSION}-el10-${ARCH}.so` into `vendor/libs/librf_mel.so`, clones `vendor/ams-interfaces/` when absent, and builds `amd64` and `arm64` builder images.
- Runs `make gate` in the `validate` stage inside the architecture-matched builder image.
- Builds `amd64` and `arm64` runtime images.
- Runs container scanning, secret detection, Static Application Security Testing (SAST), and Infrastructure as Code (IaC) SAST in the `security` stage.
- Assembles multi-architecture builder and runtime image manifests.
- Generates CycloneDX Software Bill of Materials (SBOM) artifacts for `amd64` and `arm64` runtime and builder images.


All required CI jobs must pass before merge.


## Licensing


RF FM Demod is licensed under the Apache License 2.0. See [`LICENSE`](LICENSE) and [`INTENT.md`](INTENT.md).


Third-party C++ dependencies (`boost-beast`, `boost-geometry`, `boost-ublas`, `boost-uuid`, `gtest`, `nlohmann-json`, and `spdlog`) are declared in [`vcpkg.json`](vcpkg.json) and pinned via `builtin-baseline` in [`vcpkg.json`](vcpkg.json) and `VCPKG_REF` in [`Containerfile`](Containerfile).


`make licenses` runs `python3 scripts/generate_licenses.py`. It collects copyright notices from installed vcpkg packages (`vcpkg_installed/*/share/*/copyright`) into `THIRD_PARTY_LICENSES.html`.
