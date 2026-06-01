# RF FM Demod build/test entry points.
#
# Canonical local validation targets:
# - `make build`     -> `make dev-build` for source-mounted compilation.
# - `make check`     -> `make dev-check` for incremental source-mounted static checks.
# - `make gate-fast` -> `make dev-gate-fast` for fast source-mounted checks plus tests.
# - `make gate`      -> `make dev-gate` for full source-mounted validation with persistent caches.
# - `make integration-gate` adds MEL provider artifact and compose-backed smoke validation.
#
# Target families:
# - host-*  run directly on the host or inside the CI toolchain image.
# - image-* run against project builder/runtime images without source mounts.
# - dev-*   run inside the dev image with source and cache volumes mounted.

BUILD_DIR ?= build
BUILD_TYPE ?= Debug
VCPKG_ROOT ?= /opt/vcpkg
CMAKE_TOOLCHAIN_FILE ?= $(VCPKG_ROOT)/scripts/buildsystems/vcpkg.cmake
RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY := vendor/libs/librf_mel.so
RF_FM_SKILL_RF_MEL_LIBRARY ?= $(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)
SQUALL_MEL_VERSION ?= v2026.05.20
SQUALL_MEL_REGISTRY ?= registry.gitlab.com/open-arsenal/ams-gra/hello-world-sk/sensors/squall
SQUALL_RF_IMAGE ?= $(SQUALL_MEL_REGISTRY)/rf:$(SQUALL_MEL_VERSION)
SQUALL_COULOIR_IMAGE ?= $(SQUALL_MEL_REGISTRY)/couloir:$(SQUALL_MEL_VERSION)
CMD_VALIDATE_RF_MEL := python3 scripts/validate_rf_mel.py --path $(RF_FM_SKILL_RF_MEL_LIBRARY)
CMAKE_CONFIGURE := cmake -S . -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) -DCMAKE_TOOLCHAIN_FILE=$(CMAKE_TOOLCHAIN_FILE)
CMD_BUILD := $(CMAKE_CONFIGURE) && cmake --build $(BUILD_DIR)
CMD_TEST := $(CMD_BUILD) && ctest --test-dir $(BUILD_DIR) --output-on-failure
CMD_TEST_FAST := $(CMD_TEST)
CMD_FMT := find include src tests scripts \( -name '*.h' -o -name '*.cpp' \) | xargs clang-format -i
CMD_FMT_CHECK := find include src tests scripts \( -name '*.h' -o -name '*.cpp' \) | xargs clang-format --dry-run --Werror
CMD_CHECK_FAST := $(CMD_FMT_CHECK) && $(CMD_BUILD)
CMD_CHECK := $(CMD_CHECK_FAST)
CMD_AUDIT := test -f LICENSE && test -f README.md
CMD_LICENSES := python3 scripts/generate_licenses.py
CMD_DOCS := $(CMAKE_CONFIGURE) && cmake --build $(BUILD_DIR) --target docs

deps:
	@mkdir -p vendor/ams-interfaces
	@if [ ! -d "vendor/ams-interfaces/mel" ]; then 		git clone https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/common-mel.git vendor/ams-interfaces/mel; 	fi
	@if [ ! -d "vendor/ams-interfaces/rfmel" ]; then 		git clone https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/interfaces/rf-mel.git vendor/ams-interfaces/rfmel; 	fi
	@if [ ! -d "vendor/ams-interfaces/rfmel/ams-math" ]; then 		git clone https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-math.git vendor/ams-interfaces/rfmel/ams-math; 	fi
	@if [ ! -d "vendor/ams-interfaces/rfmel/ams-vita" ]; then 		git clone https://gitlab.com/open-arsenal/ams-gra/hello-world-sk/libraries/ams-vita.git vendor/ams-interfaces/rfmel/ams-vita; 	fi

.PHONY: gate gate-fast build build-no-cache clean build-dev build-builder \
	test test-fast check check-fast fmt fmt-check \
	validate-rf-mel rf-mel-artifact-validate rf-mel-runtime-artifact-path-check rf-mel-runtime-artifact-validate integration-smoke integration-gate \
	host-gate host-gate-fast host-build host-test host-test-fast \
	host-check host-check-fast host-fmt host-fmt-check host-audit host-licenses host-docs host-clean \
	image-gate image-build image-build-no-cache image-clean image-build-dev image-build-builder \
	image-test image-check image-fmt image-smoke \
	compose-up compose-build-up compose-dev-up \
	dev dev-gate dev-gate-fast dev-build dev-test dev-test-fast \
	dev-check dev-check-fast dev-fmt dev-fmt-check dev-audit dev-licenses dev-docs

gate:
	$(MAKE) dev-gate

gate-fast:
	$(MAKE) dev-gate-fast

build:
	$(MAKE) dev-build

build-no-cache:
	$(MAKE) image-build-no-cache

clean:
	$(MAKE) image-clean
	$(MAKE) host-clean

build-dev:
	$(MAKE) image-build-dev

build-builder:
	$(MAKE) image-build-builder

test:
	$(MAKE) dev-test

test-fast:
	$(MAKE) dev-test-fast

check:
	$(MAKE) dev-check

check-fast:
	$(MAKE) dev-check-fast

fmt:
	$(MAKE) dev-fmt

fmt-check:
	$(MAKE) dev-fmt-check

validate-rf-mel: rf-mel-artifact-validate

rf-mel-artifact-validate:
	$(CMD_VALIDATE_RF_MEL)

rf-mel-runtime-artifact-path-check:
	@if [ "$(RF_FM_SKILL_RF_MEL_LIBRARY)" != "$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" ]; then \
		echo "ERROR: runtime image builds require RF_FM_SKILL_RF_MEL_LIBRARY=$(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)" >&2; \
		echo "Copy the RF MEL artifact to the canonical build-context path before image packaging." >&2; \
		exit 1; \
	fi

rf-mel-runtime-artifact-validate: rf-mel-runtime-artifact-path-check
	python3 scripts/validate_rf_mel.py --path $(RF_FM_SKILL_RF_MEL_RUNTIME_LIBRARY)

integration-gate:
	$(MAKE) gate
	$(MAKE) rf-mel-artifact-validate
	$(MAKE) integration-smoke

integration-smoke: dev-build
	ARTIFACTS_DIR="$(CURDIR)/build/integration-smoke" \
	WORKSPACE_DIR="$(CURDIR)" \
	BUILD_VOL="$(BUILD_VOL)" \
	RF_FM_SKILL_DEV_IMAGE="$(DEV_IMG)" \
	SQUALL_RF_IMAGE="$(SQUALL_RF_IMAGE)" \
	SQUALL_COULOIR_IMAGE="$(SQUALL_COULOIR_IMAGE)" \
	RF_FM_SKILL_RF_MEL_LIBRARY="$(RF_FM_SKILL_RF_MEL_LIBRARY)" \
	python3 tests/integration-smoke/run.py

# ---- Host (no container, used by CI/toolchain shells) ----
host-gate: host-test host-check
host-gate-fast: host-test-fast host-check-fast

host-build:
	$(CMD_BUILD)

host-test:
	$(CMD_TEST)

host-test-fast:
	$(CMD_TEST_FAST)

host-check:
	$(CMD_CHECK)

host-check-fast:
	$(CMD_CHECK_FAST)

host-fmt:
	$(CMD_FMT)

host-fmt-check:
	$(CMD_FMT_CHECK)

host-audit:
	$(CMD_AUDIT)

host-licenses:
	$(CMD_LICENSES)

host-docs:
	$(CMD_DOCS)

host-clean:
	rm -rf $(BUILD_DIR) .cache tmp

# ---- Container Runtime ----
CONTAINER_RT := $(shell command -v podman 2>/dev/null || command -v docker 2>/dev/null)
CONTAINER_FORMAT_ARG := $(if $(findstring podman,$(CONTAINER_RT)),--format docker,)
COMPOSE ?= podman-compose

# ---- Image Tagging ----
IMAGE_NAME ?= registry.gitlab.com/open-arsenal/ams-gra/hello-world-sk/skills/rf-fm-demod
BUILDER_NAME := $(IMAGE_NAME)/builder

ifeq ($(CI),true)
COMMIT_TAG := $(if $(CI_COMMIT_SHORT_SHA),$(CI_COMMIT_SHORT_SHA),$(shell git rev-parse --short HEAD 2>/dev/null || echo dev))
BRANCH_TAG := $(if $(CI_COMMIT_REF_SLUG),$(CI_COMMIT_REF_SLUG),$(shell git rev-parse --abbrev-ref HEAD 2>/dev/null | sed 's/[^a-zA-Z0-9._-]/-/g' || echo dev))
RUNTIME_TAGS := -t $(IMAGE_NAME):$(COMMIT_TAG) -t $(IMAGE_NAME):$(BRANCH_TAG)
BUILDER_TAGS := -t $(BUILDER_NAME):$(COMMIT_TAG) -t $(BUILDER_NAME):$(BRANCH_TAG)
RUN_TAG := $(COMMIT_TAG)
ifeq ($(CI_COMMIT_BRANCH),main)
RUNTIME_TAGS += -t $(IMAGE_NAME):latest
BUILDER_TAGS += -t $(BUILDER_NAME):latest
endif
else
RUNTIME_TAGS := -t $(IMAGE_NAME):latest
BUILDER_TAGS := -t $(BUILDER_NAME):latest
RUN_TAG := latest
endif

RUNTIME_IMG := $(IMAGE_NAME):$(RUN_TAG)
DEV_IMG := $(IMAGE_NAME)/dev:$(RUN_TAG)
BUILDER_IMG := $(BUILDER_NAME):$(RUN_TAG)

CACHE_KEY ?= rf-fm-demod
BUILD_VOL := $(CACHE_KEY)-build
VCPKG_DOWNLOADS_VOL := $(CACHE_KEY)-vcpkg-downloads
IMAGE_RUN_ARGS := --rm -w /build
DEV_RUN_ARGS := --rm \
	-v $(CURDIR):/workspace:Z \
	-v $(BUILD_VOL):/workspace/build \
	-v $(VCPKG_DOWNLOADS_VOL):/opt/vcpkg/downloads \
	-w /workspace

# ---- Image-backed targets (no source mounts) ----
image-gate: image-test image-check image-smoke

image-build: rf-mel-runtime-artifact-validate
	$(CONTAINER_RT) build $(CONTAINER_FORMAT_ARG) --target runtime $(RUNTIME_TAGS) -f Containerfile .

image-build-no-cache: rf-mel-runtime-artifact-validate
	$(CONTAINER_RT) build $(CONTAINER_FORMAT_ARG) --no-cache --target runtime $(RUNTIME_TAGS) -f Containerfile .

image-clean:
	$(CONTAINER_RT) images --filter "reference=$(IMAGE_NAME)" -q | sort -u | xargs -r $(CONTAINER_RT) rmi -f
	$(CONTAINER_RT) images --filter "reference=$(IMAGE_NAME)/dev" -q | sort -u | xargs -r $(CONTAINER_RT) rmi -f
	$(CONTAINER_RT) images --filter "reference=$(IMAGE_NAME)/builder" -q | sort -u | xargs -r $(CONTAINER_RT) rmi -f
	$(CONTAINER_RT) volume rm -f $(BUILD_VOL) $(VCPKG_DOWNLOADS_VOL)

image-build-dev: deps
	$(CONTAINER_RT) build $(CONTAINER_FORMAT_ARG) --target dev -t $(DEV_IMG) -f Containerfile .

image-build-builder: deps rf-mel-runtime-artifact-validate
	$(CONTAINER_RT) build $(CONTAINER_FORMAT_ARG) --target builder $(BUILDER_TAGS) -f Containerfile .

image-test: image-build-builder
	$(CONTAINER_RT) run $(IMAGE_RUN_ARGS) $(BUILDER_IMG) sh -c "ctest --test-dir $(BUILD_DIR) --output-on-failure"

image-check: image-build-builder
	$(CONTAINER_RT) run $(IMAGE_RUN_ARGS) $(BUILDER_IMG) sh -c "cmake --build $(BUILD_DIR)"

image-fmt: image-build-builder
	$(CONTAINER_RT) run $(IMAGE_RUN_ARGS) $(BUILDER_IMG) sh -c "$(CMD_FMT)"

image-smoke: image-build
	$(CONTAINER_RT) image inspect --format '{{json .Config.Cmd}}' $(RUNTIME_IMG) | grep -q '"/etc/rf-fm-demod/config.json"'
	$(CONTAINER_RT) run --rm --entrypoint /bin/sh $(RUNTIME_IMG) -c 'test -r /etc/rf-fm-demod/config.json && output=$$(/usr/local/bin/rf-fm-demod 2>&1 || true); case "$$output" in *"usage: rf-fm-demod --config <path>"*) exit 0 ;; *) exit 1 ;; esac'

compose-up:
	$(COMPOSE) up

compose-build-up:
	$(COMPOSE) -f compose.yaml -f compose.build.yaml up --build

compose-dev-up:
	$(COMPOSE) -f compose.yaml -f compose.dev.yaml up --build

# ---- Development targets (source-mounted local iteration) ----
dev-gate: dev-test dev-check
dev-gate-fast: dev-test-fast dev-check-fast

dev: image-build-dev
	$(CONTAINER_RT) run --rm -it $(DEV_RUN_ARGS) $(DEV_IMG) $(ARGS)

dev-build: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_BUILD)"

dev-test: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_TEST)"

dev-test-fast: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_TEST_FAST)"

dev-check: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_CHECK)"

dev-check-fast: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_CHECK_FAST)"

dev-fmt: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_FMT)"

dev-fmt-check: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_FMT_CHECK)"

dev-audit: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_AUDIT)"

dev-licenses: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_LICENSES)"

dev-docs: image-build-dev
	$(CONTAINER_RT) run $(DEV_RUN_ARGS) $(DEV_IMG) sh -c "$(CMD_DOCS)"
