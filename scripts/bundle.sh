#!/usr/bin/env bash
# scripts/bundle.sh — Produce a release artifact tar for rf-fm-demod.
#
# Usage: scripts/bundle.sh <variant> <tag> <arch>
#   variant: "runtime" or "devkit"
#   tag:     release tag, e.g. "v2026.03.27"
#   arch:    architecture string, e.g. "amd64" or "arm64"
#
# Outputs: ./<project>-<tag>-<arch>.tar.gz or ./<project>-<tag>-devkit-<arch>.tar.gz
# Exit 0 on success, non-zero on failure.

set -euo pipefail

PROJECT="rf-fm-demod"
VARIANT="${1:?Usage: bundle.sh <runtime|devkit> <tag> <arch>}"
TAG="${2:?Usage: bundle.sh <runtime|devkit> <tag> <arch>}"
ARCH="${3:?Usage: bundle.sh <runtime|devkit> <tag> <arch>}"
COMMIT="${CI_COMMIT_SHA:-$(git rev-parse HEAD)}"
SHORT_SHA="${CI_COMMIT_SHORT_SHA:-$(git rev-parse --short HEAD)}"
PIPELINE_URL="${CI_PIPELINE_URL:-local}"
CI_REGISTRY="${CI_REGISTRY:-registry.gitlab.com}"
HELLO_WORLD_SK_NAMESPACE="${HELLO_WORLD_SK_NAMESPACE:-open-arsenal/ams-gra/hello-world-sk}"
REGISTRY="${CI_REGISTRY_IMAGE:-${CI_REGISTRY}/${HELLO_WORLD_SK_NAMESPACE}/skills/rf-fm-demod}"
CREATED_AT="$(date -u +%Y-%m-%dT%H:%M:%SZ)"

if [[ "$VARIANT" != "runtime" && "$VARIANT" != "devkit" ]]; then
  echo "ERROR: variant must be 'runtime' or 'devkit', got '$VARIANT'" >&2
  exit 1
fi

if [[ "$VARIANT" == "devkit" ]]; then
  BUNDLE_DIR="${PROJECT}-${TAG}-devkit-${ARCH}"
  OUTPUT="${BUNDLE_DIR}.tar.gz"
else
  BUNDLE_DIR="${PROJECT}-${TAG}-${ARCH}"
  OUTPUT="${BUNDLE_DIR}.tar.gz"
fi

echo "=== Bundling ${PROJECT} ${TAG} (${VARIANT} / ${ARCH}) ==="

require_file() {
  local path="$1"
  if [[ ! -f "$path" ]]; then
    echo "ERROR: required file missing: $path" >&2
    exit 1
  fi
}

set_compose_image() {
  local path="$1"
  local image_ref="$2"
  sed -i -E 's#^([[:space:]]*image:[[:space:]]*).*$#\1'"${image_ref}"'#' "$path"
}

# Clean
rm -rf "$BUNDLE_DIR" "$OUTPUT"
mkdir -p "${BUNDLE_DIR}/images"

# ── Save container images ─────────────────────────────────────────────────────
echo "Saving runtime image..."
buildah push "${REGISTRY}:${TAG}" "docker-archive:${BUNDLE_DIR}/images/${PROJECT}-${TAG}-${ARCH}.tar:${REGISTRY}:${TAG}"

if [[ "$VARIANT" == "devkit" ]]; then
  echo "Saving builder image..."
  buildah push "${REGISTRY}/builder:${TAG}" "docker-archive:${BUNDLE_DIR}/images/${PROJECT}-builder-${TAG}-${ARCH}.tar:${REGISTRY}/builder:${TAG}"
fi

# ── Copy compose, config ──────────────────────────────────────────────────────
cp compose.yaml "${BUNDLE_DIR}/compose.yaml"
set_compose_image "${BUNDLE_DIR}/compose.yaml" "${REGISTRY}:${TAG}"
cp env.example "${BUNDLE_DIR}/env.example"
cp -r config "${BUNDLE_DIR}/config"

# ── Extract native binaries into bundle ───────────────────────────────────────
echo "Extracting native binaries into ${BUNDLE_DIR}/bin..."
mkdir -p "${BUNDLE_DIR}/bin"
CTR=$(buildah from --arch="${ARCH}" "${REGISTRY}/builder:${TAG}")
buildah run "$CTR" cat /build/build/${PROJECT} > "${BUNDLE_DIR}/bin/${PROJECT}"
buildah rm "$CTR"
chmod +x "${BUNDLE_DIR}/bin/${PROJECT}"

# ── Assemble LICENSE/LICENSES/ and sboms/ directories ─────────────────────────
mkdir -p "${BUNDLE_DIR}/LICENSES" "${BUNDLE_DIR}/sboms"

extract_licenses() {
  if [[ -f "THIRD_PARTY_LICENSES.html" ]]; then
    return 0
  fi

  local builder_image="${REGISTRY}/builder:${TAG}"
  echo "Extracting THIRD_PARTY_LICENSES.html from ${builder_image}..."
  local container_id=""

  if ! container_id=$(buildah from --arch="${ARCH}" "${builder_image}"); then
    echo "ERROR: failed to create extraction container from ${builder_image}" >&2
    exit 1
  fi

  if buildah run "$container_id" test -f /build/THIRD_PARTY_LICENSES.html 2>/dev/null; then
    if ! buildah run "$container_id" cat /build/THIRD_PARTY_LICENSES.html > THIRD_PARTY_LICENSES.html; then
      buildah rm "$container_id" >/dev/null 2>&1 || true
      echo "ERROR: failed to extract /build/THIRD_PARTY_LICENSES.html from ${builder_image}" >&2
      exit 1
    fi
  else
    if [[ -f "scripts/generate_licenses.py" ]]; then
      buildah copy "$container_id" scripts/generate_licenses.py /build/scripts/generate_licenses.py >/dev/null 2>&1 || true
    fi
    if ! buildah run "$container_id" sh -c 'cd /build && python3 scripts/generate_licenses.py && cat THIRD_PARTY_LICENSES.html' > THIRD_PARTY_LICENSES.html; then
      buildah rm "$container_id" >/dev/null 2>&1 || true
      echo "ERROR: failed to generate THIRD_PARTY_LICENSES.html from ${builder_image}" >&2
      exit 1
    fi
  fi

  buildah rm "$container_id" >/dev/null 2>&1 || true
}

extract_licenses

# Required contract files
require_file LICENSE
require_file THIRD_PARTY_LICENSES.html

# Project license and licensing intent at top-level
cp LICENSE "${BUNDLE_DIR}/LICENSE"
if [[ -f "INTENT.md" ]]; then
  cp INTENT.md "${BUNDLE_DIR}/INTENT.md"
fi

# Non-package-manager dependency licenses (if any exist)
if [ -d LICENSES ] && [ "$(ls -A LICENSES 2>/dev/null)" ]; then
  for dep_dir in LICENSES/*/; do
    [ -d "$dep_dir" ] && cp -r "$dep_dir" "${BUNDLE_DIR}/LICENSES/"
  done
fi

# Auto-generated third-party license report under LICENSES/
cp THIRD_PARTY_LICENSES.html "${BUNDLE_DIR}/LICENSES/THIRD_PARTY_LICENSES.html"

# CycloneDX SBOMs (generated by CI sbom stage)
require_file sbom-runtime.cdx.json
cp sbom-runtime.cdx.json "${BUNDLE_DIR}/sboms/${PROJECT}-${TAG}-runtime.cdx.json"

if [[ "$VARIANT" == "devkit" ]]; then
  require_file sbom-builder.cdx.json
  cp sbom-builder.cdx.json "${BUNDLE_DIR}/sboms/${PROJECT}-${TAG}-builder.cdx.json"
fi

# ── Devkit extras ─────────────────────────────────────────────────────────────
if [[ "$VARIANT" == "devkit" ]]; then
  echo "Archiving source..."
  mkdir -p "${BUNDLE_DIR}/source"
  git archive --format=tar --prefix="${PROJECT}-${TAG}-src/" HEAD \
    | gzip -n > "${BUNDLE_DIR}/source/${PROJECT}-${TAG}-src.tar.gz"

  cp compose.build.yaml "${BUNDLE_DIR}/compose.build.yaml"
  set_compose_image "${BUNDLE_DIR}/compose.build.yaml" "${REGISTRY}:${TAG}"

  cp compose.hitl.yaml "${BUNDLE_DIR}/compose.hitl.yaml"
  set_compose_image "${BUNDLE_DIR}/compose.hitl.yaml" "${REGISTRY}:${TAG}"

  cp compose.dev.yaml "${BUNDLE_DIR}/compose.dev.yaml"
  set_compose_image "${BUNDLE_DIR}/compose.dev.yaml" "${REGISTRY}/builder:${TAG}"
fi

# ── Generate manifest.json ────────────────────────────────────────────────────
jq -n \
  --arg project "$PROJECT" \
  --arg tag "$TAG" \
  --arg commit "$COMMIT" \
  --arg pipeline_url "$PIPELINE_URL" \
  --arg created_at "$CREATED_AT" \
  --arg variant "$VARIANT" \
  --arg arch "$ARCH" \
  --arg registry "$REGISTRY" \
  --slurpfile ports ports.json \
  '{
    project: $project,
    tag: $tag,
    commit: $commit,
    pipeline_url: $pipeline_url,
    created_at: $created_at,
    variant: $variant,
    arch: $arch,
    license: "Apache-2.0",
    images: (
      if $variant == "devkit" then
        [
          {
            name: $project,
            tag: $tag,
            registry: $registry,
            file: "images/\($project)-\($tag)-\($arch).tar"
          },
          {
            name: "\($project)-builder",
            tag: $tag,
            registry: "\($registry)/builder",
            file: "images/\($project)-builder-\($tag)-\($arch).tar"
          }
        ]
      else
        [
          {
            name: $project,
            tag: $tag,
            registry: $registry,
            file: "images/\($project)-\($tag)-\($arch).tar"
          }
        ]
      end
    ),
    dependencies: [],
    ports: (if ($ports | length > 0) then $ports[0] else [] end)
  }' > "${BUNDLE_DIR}/manifest.json"

# ── Generate SHA256SUMS ──────────────────────────────────────────────────────
echo "Generating SHA256SUMS..."
(cd "$BUNDLE_DIR" && find . -type f ! -name SHA256SUMS ! -name manifest.json -print0 \
  | sort -z \
  | xargs -0 sha256sum > SHA256SUMS)

# ── Create final tar ─────────────────────────────────────────────────────────
echo "Creating ${OUTPUT}..."
tar czf "$OUTPUT" "$BUNDLE_DIR"
rm -rf "$BUNDLE_DIR"

echo "=== Done: ${OUTPUT} ==="
