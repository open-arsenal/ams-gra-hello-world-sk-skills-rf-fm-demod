# ==============================================================================
# RF FM Demod Makefile (Unified Interface with Container Switch)
# ==============================================================================

SHELL := /usr/bin/env bash

# Execution Mode: 0 = native direct execution (default), 1 = wrap in Podman dev container
CONTAINER  ?= 0
IMAGE_NAME ?= rf-fm-demod
TAG        ?= latest

DEV_IMG     ?= $(IMAGE_NAME)-dev:$(TAG)
BUILDER_IMG ?= $(IMAGE_NAME)-builder:$(TAG)
RUNTIME_IMG ?= $(IMAGE_NAME):$(TAG)

BUILD_VOL           ?= rf-fm-demod-build
VCPKG_DOWNLOADS_VOL ?= rf-fm-demod-vcpkg-downloads

ifeq ($(CONTAINER),1)
EXEC := podman run --rm \
	$(if $(shell [ -t 0 ] && echo 1),-it,) \
	--userns=keep-id \
	-v $(CURDIR):/workspace:Z \
	-v $(BUILD_VOL):/workspace/build \
	-v $(VCPKG_DOWNLOADS_VOL):/opt/vcpkg/downloads \
	-w /workspace \
	$(DEV_IMG)
else
EXEC :=
endif

# Toolchain configuration
VCPKG_ROOT           ?= /opt/vcpkg
CMAKE_TOOLCHAIN_FILE ?= $(VCPKG_ROOT)/scripts/buildsystems/vcpkg.cmake
CMAKE_BUILD_TYPE     ?= Debug
ifeq ($(CONTAINER),1)
VCPKG_INSTALLED_DIR ?= /build/vcpkg_installed
else
VCPKG_INSTALLED_DIR ?= $(shell if [ -d /build/vcpkg_installed ]; then echo /build/vcpkg_installed; else echo build/vcpkg_installed; fi)
endif
CMAKE_VCPKG_ARG      := $(if $(VCPKG_INSTALLED_DIR),-DVCPKG_INSTALLED_DIR=$(VCPKG_INSTALLED_DIR),)
CMAKE_CONFIGURE      := cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DCMAKE_TOOLCHAIN_FILE=$(CMAKE_TOOLCHAIN_FILE) $(CMAKE_VCPKG_ARG)

# Commands
CMD_BUILD      := $(CMAKE_CONFIGURE) && cmake --build build
CMD_TEST       := $(CMD_BUILD) && ctest --test-dir build --output-on-failure
CMD_TEST_FAST  := $(CMD_TEST)
CMD_FMT        := bash scripts/format.sh
CMD_FMT_CHECK  := bash scripts/check_format.sh
CMD_CHECK_FAST := $(CMD_FMT_CHECK) && $(CMD_BUILD)
CMD_CHECK      := $(CMD_CHECK_FAST)
CMD_AUDIT      := test -f LICENSE && test -f INTENT.md && test -f README.md && test -f CONTRIBUTING.md
CMD_LICENSES   := python3 scripts/generate_licenses.py
CMD_DOCS       := $(CMAKE_CONFIGURE) && cmake --build build --target docs

RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY := vendor/libs/librf_mel.so
RF_FM_SKILL_RF_MEL_LIBRARY ?= $(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)
CI_SERVER_FQDN           ?= gitlab.com
CI_REGISTRY              ?= registry.gitlab.com
CI_API_V4_URL            ?= https://$(CI_SERVER_FQDN)/api/v4
HELLO_WORLD_SK_NAMESPACE ?= open-arsenal/ams-gra/hello-world-sk
ARCH                     ?= $(shell uname -m | sed -e 's/x86_64/amd64/' -e 's/aarch64/arm64/')
SQUALL_MEL_VERSION ?= v2026.10.02
SQUALL_MEL_REGISTRY ?= $(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/sensors/squall
SQUALL_RF_IMAGE ?= $(SQUALL_MEL_REGISTRY)/rf:$(SQUALL_MEL_VERSION)
SQUALL_COULOIR_IMAGE ?= $(SQUALL_MEL_REGISTRY)/couloir:$(SQUALL_MEL_VERSION)
LA_CAL_HARNESS_VERSION ?= v2026.10.02
LA_CAL_HARNESS_IMAGE ?= $(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/test/la-cal-harness:$(LA_CAL_HARNESS_VERSION)
SQUALL_MEL_PACKAGE_PROJECT ?= $(subst /,%2F,$(HELLO_WORLD_SK_NAMESPACE)/sensors/squall)
SQUALL_MEL_PACKAGE_NAME ?= squall
SQUALL_MEL_PACKAGE_URL ?= $(CI_API_V4_URL)/projects/$(SQUALL_MEL_PACKAGE_PROJECT)/packages/generic/$(SQUALL_MEL_PACKAGE_NAME)/$(SQUALL_MEL_VERSION)/libsquall_rf_mel-$(SQUALL_MEL_VERSION)-el10-$(ARCH).so

# ---- Dependency Automation (ensure-interfaces) ----
.PHONY: ensure-interfaces
ensure-interfaces:
	@if [ ! -d "vendor/ams-interfaces/rfmel" ] || [ ! -d "vendor/ams-interfaces/mel" ] || [ ! -d "vendor/ams-interfaces/rfmel/ams-math" ] || [ ! -d "vendor/ams-interfaces/rfmel/ams-vita" ]; then \
		echo "ams-interfaces missing or incomplete in vendor/ams-interfaces/..."; \
		if [ -d "../../interfaces/rf-mel" ] && [ -d "../../interfaces/common-mel" ] && [ -d "../../libraries/ams-math" ] && [ -d "../../libraries/ams-vita" ]; then \
			echo "Copying from local workspace ../../interfaces and ../../libraries..."; \
			mkdir -p vendor/ams-interfaces/rfmel vendor/ams-interfaces/mel; \
			cp -r ../../interfaces/rf-mel/* vendor/ams-interfaces/rfmel/ 2>/dev/null || true; \
			cp -r ../../interfaces/common-mel/* vendor/ams-interfaces/mel/ 2>/dev/null || true; \
			mkdir -p vendor/ams-interfaces/rfmel/ams-math vendor/ams-interfaces/rfmel/ams-vita; \
			cp -r ../../libraries/ams-math/* vendor/ams-interfaces/rfmel/ams-math/ 2>/dev/null || true; \
			cp -r ../../libraries/ams-vita/* vendor/ams-interfaces/rfmel/ams-vita/ 2>/dev/null || true; \
		elif [ -d "/build/vendor/ams-interfaces/rfmel" ]; then \
			echo "Copying from /build/vendor/ams-interfaces..."; \
			mkdir -p vendor/ams-interfaces; \
			cp -r /build/vendor/ams-interfaces/* vendor/ams-interfaces/; \
		else \
			echo "Fetching ams-interfaces from git..."; \
			mkdir -p vendor/ams-interfaces; \
			GIT_AUTH_PREFIX="$${CI_JOB_TOKEN:+gitlab-ci-token:$${CI_JOB_TOKEN}@}"; \
			git clone --depth 1 --branch "v2026.10.02" "https://$${GIT_AUTH_PREFIX}$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/interfaces/rf-mel.git" vendor/ams-interfaces/rfmel; \
			git clone --depth 1 --branch "v2026.10.02" "https://$${GIT_AUTH_PREFIX}$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/interfaces/common-mel.git" vendor/ams-interfaces/mel; \
			git clone --depth 1 --branch "v2026.10.02" "https://$${GIT_AUTH_PREFIX}$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/libraries/ams-math.git" vendor/ams-interfaces/rfmel/ams-math; \
			git clone --depth 1 --branch "v2026.10.02" "https://$${GIT_AUTH_PREFIX}$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/libraries/ams-vita.git" vendor/ams-interfaces/rfmel/ams-vita; \
		fi; \
	fi
	@if [ ! -f "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
		mkdir -p "$$(dirname "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)")"; \
		if [ -f "../../sensors/squall/build-rf/libsquall_rf_mel.so" ]; then \
			echo "Copying libsquall_rf_mel.so from ../../sensors/squall/build-rf..."; \
			cp "../../sensors/squall/build-rf/libsquall_rf_mel.so" "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
		elif [ -f "../../sensors/squall/build/mel/libsquall_rf_mel.so" ]; then \
			echo "Copying libsquall_rf_mel.so from ../../sensors/squall/build/mel..."; \
			cp "../../sensors/squall/build/mel/libsquall_rf_mel.so" "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
		elif [ -f "/build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
			echo "Copying from /build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)..."; \
			cp "/build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
		elif command -v podman >/dev/null 2>&1 && podman image exists localhost/squall-oms-rf-adapter:latest 2>/dev/null; then \
			echo "Extracting libsquall_rf_mel.so from localhost/squall-oms-rf-adapter:latest..."; \
			podman run --rm --entrypoint /bin/sh localhost/squall-oms-rf-adapter:latest -c 'cat /usr/lib64/libsquall_rf_mel.so' > "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
			chmod +x "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
		elif [ -n "$${SQUALL_MEL_PACKAGE_URL}" ] && command -v curl >/dev/null 2>&1; then \
			echo "Downloading libsquall_rf_mel.so from $${SQUALL_MEL_PACKAGE_URL}..."; \
			curl -fsSL "$${SQUALL_MEL_PACKAGE_URL}" -o "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" || true; \
		fi; \
	fi
	@if [ -f "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ] && command -v python3 >/dev/null 2>&1; then \
		python3 scripts/validate_rf_mel.py --path "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" || true; \
	fi

.PHONY: build test test-fast check check-fast fmt fmt-check audit licenses doc gate-fast gate clean \
	build-builder-image build-runtime-image image \
	validate-rf-mel rf-mel-artifact-validate rf-mel-runtime-artifact-path-check rf-mel-runtime-artifact-validate \
	integration-smoke \
	compose-up compose-build-up compose-dev-up \
	host-gate host-gate-fast host-build host-test host-test-fast host-check host-check-fast host-fmt host-fmt-check host-audit host-licenses host-docs host-clean \
	dev-gate dev-gate-fast dev-build dev-test dev-test-fast dev-check dev-check-fast dev-fmt dev-fmt-check dev-audit dev-licenses dev-docs \
	image-gate image-build image-build-dev image-build-builder image-test image-check

# ── CANONICAL DEVELOPMENT TARGETS (Native or Container-Switched) ─────────────
build: ensure-interfaces
	$(EXEC) sh -c '$(CMD_BUILD)'

test: ensure-interfaces
	$(EXEC) sh -c '$(CMD_TEST)'

test-fast: ensure-interfaces
	$(EXEC) sh -c '$(CMD_TEST_FAST)'

check: ensure-interfaces
	$(EXEC) sh -c '$(CMD_CHECK)'

check-fast: ensure-interfaces
	$(EXEC) sh -c '$(CMD_CHECK_FAST)'

fmt:
	$(EXEC) sh -c '$(CMD_FMT)'

fmt-check:
	$(EXEC) sh -c '$(CMD_FMT_CHECK)'

audit:
	@test -f LICENSE || { echo "ERROR: LICENSE must exist at repository root"; exit 1; }
	@test -f INTENT.md || { echo "ERROR: INTENT.md must exist at repository root"; exit 1; }
	@test -f README.md || { echo "ERROR: README.md must exist at repository root"; exit 1; }
	@test -f CONTRIBUTING.md || { echo "ERROR: CONTRIBUTING.md must exist at repository root"; exit 1; }
	@echo "audit passed."

licenses:
	$(EXEC) sh -c '$(CMD_LICENSES)'

doc: ensure-interfaces
	@if [ "$(CONTAINER)" = "1" ]; then \
		$(EXEC) sh -c '$(CMD_DOCS)'; \
	elif command -v doxygen >/dev/null 2>&1; then \
		$(CMD_DOCS); \
	else \
		echo "doxygen not installed on host; skipping native doc generation (run with CONTAINER=1 or in CI)"; \
	fi

gate-fast: check-fast test-fast
	@echo "gate-fast passed."

gate: check test audit
	@echo "gate passed."

clean:
	rm -rf build dist docs/api THIRD_PARTY_LICENSES.html sbom-*.cdx.json vcpkg_installed

# ── CONTAINER IMAGE ASSEMBLY ──────────────────────────────────────────────────
build-builder-image: ensure-interfaces
	podman build --target builder -t $(BUILDER_IMG) -t $(DEV_IMG) -f Containerfile .

build-runtime-image: ensure-interfaces
	podman build --target runtime -t $(RUNTIME_IMG) -f Containerfile .

image: build-runtime-image

# ── SPECIALIZED VALIDATION TARGETS ────────────────────────────────────────────
validate-rf-mel: rf-mel-artifact-validate

rf-mel-artifact-validate:
	python3 scripts/validate_rf_mel.py --path $(RF_FM_SKILL_RF_MEL_LIBRARY)

rf-mel-runtime-artifact-path-check:
	@if [ "$(RF_FM_SKILL_RF_MEL_LIBRARY)" != "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
		echo "ERROR: runtime image builds require RF_FM_SKILL_RF_MEL_LIBRARY=$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" >&2; \
		echo "Copy the RF MEL artifact to the canonical build-context path before image packaging." >&2; \
		exit 1; \
	fi

rf-mel-runtime-artifact-validate: rf-mel-runtime-artifact-path-check
	python3 scripts/validate_rf_mel.py --path $(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)

integration-smoke: build-builder-image
	ARTIFACTS_DIR="$(CURDIR)/build/integration-smoke" \
	WORKSPACE_DIR="$(CURDIR)" \
	BUILD_VOL="$(BUILD_VOL)" \
	RF_FM_SKILL_DEV_IMAGE="$(DEV_IMG)" \
	SQUALL_RF_IMAGE="$(SQUALL_RF_IMAGE)" \
	SQUALL_COULOIR_IMAGE="$(SQUALL_COULOIR_IMAGE)" \
	LA_CAL_HARNESS_IMAGE="$(LA_CAL_HARNESS_IMAGE)" \
	RF_FM_SKILL_RF_MEL_LIBRARY="$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" \
	python3 tests/integration-smoke/run.py

# ── COMPOSE HELPERS ───────────────────────────────────────────────────────────
COMPOSE ?= podman-compose

compose-up:
	$(COMPOSE) up

compose-build-up:
	$(COMPOSE) -f compose.yaml -f compose.build.yaml up --build

compose-dev-up:
	$(COMPOSE) -f compose.yaml -f compose.dev.yaml up --build

# ── LEGACY COMPATIBILITY ALIASES ──────────────────────────────────────────────
host-gate: gate
host-gate-fast: gate-fast
host-build: build
host-test: test
host-test-fast: test-fast
host-check: check
host-check-fast: check-fast
host-fmt: fmt
host-fmt-check: fmt-check
host-audit: audit
host-licenses: licenses
host-docs: doc
host-clean: clean

dev-gate: gate
dev-gate-fast: gate-fast
dev-build: build
dev-test: test
dev-test-fast: test-fast
dev-check: check
dev-check-fast: check-fast
dev-fmt: fmt
dev-fmt-check: fmt-check
dev-audit: audit
dev-licenses: licenses
dev-docs: doc

image-gate: gate
image-build: build-runtime-image
image-build-dev: build-builder-image
image-build-builder: build-builder-image
image-test: test
image-check: check
