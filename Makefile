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
ifndef BUILD_DIR
BUILD_DIR := $(shell if [ "$(CONTAINER)" != "1" ] && [ "$(CURDIR)" != "/workspace" ] && [ -f /build/build/build.ninja ]; then echo /build/build; else echo build; fi)
endif
ifndef SOURCE_DIR
SOURCE_DIR := $(shell if [ "$(BUILD_DIR)" = "/build/build" ]; then echo /build; else echo .; fi)
endif
ifeq ($(BUILD_DIR),/build/build)
CMAKE_BUILD_TYPE ?= Release
else
CMAKE_BUILD_TYPE ?= Debug
endif
ifeq ($(CONTAINER),1)
VCPKG_MANIFEST_INSTALL ?= OFF
VCPKG_INSTALLED_DIR    ?= /build/vcpkg_installed
else
ifndef VCPKG_MANIFEST_INSTALL
VCPKG_MANIFEST_INSTALL := $(shell if [ -d /build/vcpkg_installed ]; then echo OFF; else echo ON; fi)
endif
ifndef VCPKG_INSTALLED_DIR
VCPKG_INSTALLED_DIR    := $(shell if [ -d /build/vcpkg_installed ]; then echo /build/vcpkg_installed; else echo build/vcpkg_installed; fi)
endif
endif
CMAKE_VCPKG_ARG      := $(if $(VCPKG_INSTALLED_DIR),-DVCPKG_INSTALLED_DIR=$(VCPKG_INSTALLED_DIR),) -DVCPKG_MANIFEST_INSTALL=$(VCPKG_MANIFEST_INSTALL)
CMAKE_CONFIGURE      := cmake -S $(SOURCE_DIR) -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) -DCMAKE_TOOLCHAIN_FILE=$(CMAKE_TOOLCHAIN_FILE) $(CMAKE_VCPKG_ARG)

# Commands
CMD_BUILD      := $(if $(filter /build/build,$(BUILD_DIR)),true,$(CMAKE_CONFIGURE) && cmake --build $(BUILD_DIR))
CMD_TEST       := $(CMD_BUILD) && ctest --test-dir $(BUILD_DIR) --output-on-failure
CMD_TEST_FAST  := $(CMD_TEST)
CMD_FMT        := bash scripts/format.sh
CMD_FMT_CHECK  := bash scripts/check_format.sh
CMD_CHECK_FAST := $(CMD_FMT_CHECK) && $(CMD_BUILD)
CMD_CHECK      := $(CMD_CHECK_FAST)
CMD_AUDIT      := test -f LICENSE && test -f INTENT.md && test -f README.md && test -f CONTRIBUTING.md
CMD_LICENSES   := $(if $(filter /build/build,$(BUILD_DIR)),cp /build/THIRD_PARTY_LICENSES.html ./ 2>/dev/null || python3 scripts/generate_licenses.py,python3 scripts/generate_licenses.py)
CMD_DOCS       := $(if $(filter /build/build,$(BUILD_DIR)),if [ "$(CURDIR)" != "/build" ]; then rm -rf docs/api && mkdir -p docs && cp -r /build/docs/api docs/; fi,$(CMAKE_CONFIGURE) && cmake --build $(BUILD_DIR) --target docs)

RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY := vendor/libs/librf_mel.so
RF_FM_SKILL_RF_MEL_LIBRARY ?= $(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)
CI_SERVER_FQDN           ?= gitlab.com
CI_REGISTRY              ?= registry.gitlab.com
CI_API_V4_URL            ?= https://$(CI_SERVER_FQDN)/api/v4
HELLO_WORLD_SK_NAMESPACE ?= open-arsenal/ams-gra/hello-world-sk
ARCH                     ?= $(shell uname -m | sed -e 's/x86_64/amd64/' -e 's/aarch64/arm64/')
SQUALL_MEL_VERSION ?= v2026.11.01
RF_MEL_INTERFACE_VERSION ?= v2026.11.01
COMMON_MEL_INTERFACE_VERSION ?= v2026.11.01
AMS_MATH_VERSION ?= v2026.11.01
AMS_VITA_VERSION ?= v2026.11.01
SQUALL_MEL_REGISTRY ?= $(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/sensors/squall
SQUALL_RF_IMAGE ?= $(SQUALL_MEL_REGISTRY)/rf:$(SQUALL_MEL_VERSION)
SQUALL_COULOIR_IMAGE ?= $(SQUALL_MEL_REGISTRY)/couloir:$(SQUALL_MEL_VERSION)
LA_CAL_HARNESS_VERSION ?= v2026.11.01
LA_CAL_HARNESS_IMAGE ?= $(CI_REGISTRY)/$(HELLO_WORLD_SK_NAMESPACE)/test/la-cal-harness:$(LA_CAL_HARNESS_VERSION)
SQUALL_MEL_PACKAGE_PROJECT ?= $(subst /,%2F,$(HELLO_WORLD_SK_NAMESPACE)/sensors/squall)
SQUALL_MEL_PACKAGE_NAME ?= squall
SQUALL_MEL_PACKAGE_URL ?=

# ---- Dependency Automation (ensure-interfaces) ----
.PHONY: ensure-interfaces
ensure-interfaces:
ifneq ($(BUILD_DIR),/build/build)
	@if [ ! -d "vendor/ams-interfaces/rfmel" ] || [ ! -d "vendor/ams-interfaces/mel" ] || [ ! -d "vendor/ams-interfaces/rfmel/ams-math" ] || [ ! -d "vendor/ams-interfaces/rfmel/ams-vita" ]; then \
		echo "ams-interfaces missing or incomplete in vendor/ams-interfaces/..."; \
		if [ -d "/build/vendor/ams-interfaces/rfmel" ]; then \
			echo "Copying from /build/vendor/ams-interfaces..."; \
			mkdir -p vendor/ams-interfaces; \
			cp -r /build/vendor/ams-interfaces/* vendor/ams-interfaces/; \
		else \
			echo "Fetching ams-interfaces from git..."; \
			rm -rf vendor/ams-interfaces && mkdir -p vendor/ams-interfaces; \
			RESOLVED_RF_MEL="$$(if command -v hwsk-resolve-ref >/dev/null 2>&1; then hwsk-resolve-ref --dep-version "$(RF_MEL_INTERFACE_VERSION)" --mode git; else printf '%s' "$(RF_MEL_INTERFACE_VERSION)"; fi)"; \
			RESOLVED_COMMON_MEL="$$(if command -v hwsk-resolve-ref >/dev/null 2>&1; then hwsk-resolve-ref --dep-version "$(COMMON_MEL_INTERFACE_VERSION)" --mode git; else printf '%s' "$(COMMON_MEL_INTERFACE_VERSION)"; fi)"; \
			RESOLVED_AMS_MATH="$$(if command -v hwsk-resolve-ref >/dev/null 2>&1; then hwsk-resolve-ref --dep-version "$(AMS_MATH_VERSION)" --mode git; else printf '%s' "$(AMS_MATH_VERSION)"; fi)"; \
			RESOLVED_AMS_VITA="$$(if command -v hwsk-resolve-ref >/dev/null 2>&1; then hwsk-resolve-ref --dep-version "$(AMS_VITA_VERSION)" --mode git; else printf '%s' "$(AMS_VITA_VERSION)"; fi)"; \
			git clone --depth 1 --branch "$$RESOLVED_RF_MEL" "https://$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/interfaces/rf-mel.git" vendor/ams-interfaces/rfmel && \
			git clone --depth 1 --branch "$$RESOLVED_COMMON_MEL" "https://$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/interfaces/common-mel.git" vendor/ams-interfaces/mel && \
			git clone --depth 1 --branch "$$RESOLVED_AMS_MATH" "https://$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/libraries/ams-math.git" vendor/ams-interfaces/rfmel/ams-math && \
			git clone --depth 1 --branch "$$RESOLVED_AMS_VITA" "https://$(CI_SERVER_FQDN)/$(HELLO_WORLD_SK_NAMESPACE)/libraries/ams-vita.git" vendor/ams-interfaces/rfmel/ams-vita; \
		fi; \
	fi
	@if [ ! -f "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
		mkdir -p "$$(dirname "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)")"; \
		if [ -f "/build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
			echo "Copying from /build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)..."; \
			cp "/build/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
		else \
			if [ -n "$(strip $(SQUALL_MEL_PACKAGE_URL))" ]; then \
				RESOLVED_URL="$(strip $(SQUALL_MEL_PACKAGE_URL))"; \
			else \
				RESOLVED_SQUALL_MEL="$$(if command -v hwsk-resolve-ref >/dev/null 2>&1; then hwsk-resolve-ref --dep-version "$(SQUALL_MEL_VERSION)" --mode slug; else printf '%s' "$(SQUALL_MEL_VERSION)"; fi)"; \
				RESOLVED_URL="$(CI_API_V4_URL)/projects/$(SQUALL_MEL_PACKAGE_PROJECT)/packages/generic/$(SQUALL_MEL_PACKAGE_NAME)/$$RESOLVED_SQUALL_MEL/libsquall_rf_mel-$$RESOLVED_SQUALL_MEL-el10-$(ARCH).so"; \
			fi; \
			echo "Downloading libsquall_rf_mel.so from $$RESOLVED_URL..."; \
			if [ -n "$${CI_JOB_TOKEN:-}" ]; then \
				curl --fail-with-body --location --header "JOB-TOKEN: $${CI_JOB_TOKEN}" -o "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" "$$RESOLVED_URL"; \
			else \
				curl -fsSL "$$RESOLVED_URL" -o "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
			fi; \
		fi; \
	fi
	@if command -v python3 >/dev/null 2>&1; then \
		python3 scripts/validate_rf_mel.py --path "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"; \
	fi
endif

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
build-builder-image:
	podman build --format docker --target builder -t $(BUILDER_IMG) -t $(DEV_IMG) -f Containerfile .

build-runtime-image:
	podman build --format docker --target runtime -t $(RUNTIME_IMG) -f Containerfile .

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
	python3 scripts/validate_rf_mel.py --path "$(SOURCE_DIR)/$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)"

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
