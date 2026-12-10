# All build args — defined once at the top.
# CI can override BUILDER_PREFIX/BUILDER_TAG to pull a cached builder from a registry.
ARG BUILD_IMAGE=quay.io/almalinuxorg/almalinux:10.2-20261114
ARG RUNTIME_IMAGE=quay.io/almalinuxorg/10-micro:10.2-20261114
ARG DEV_BASE_IMAGE=dev
ARG BASE_BUILDER_IMAGE=
ARG BUILDER_PREFIX=
ARG BUILDER_TAG=
ARG VCPKG_REPO=https://github.com/microsoft/vcpkg.git
ARG VCPKG_REF=9e593bb18ea69cc5095e012465dcd675a822ed0d
ARG CI_SERVER_FQDN=gitlab.com
ARG CI_REGISTRY=registry.gitlab.com
ARG HELLO_WORLD_SK_NAMESPACE=open-arsenal/ams-gra/hello-world-sk
ARG SQUALL_MEL_VERSION=v2026.11.01
ARG SQUALL_MEL_IMAGE=${CI_REGISTRY}/${HELLO_WORLD_SK_NAMESPACE}/sensors/squall/oms-rf-adapter:${SQUALL_MEL_VERSION}

# ---- Dev ----
FROM ${BUILD_IMAGE} AS dev

ARG VCPKG_REPO
ARG VCPKG_REF

RUN dnf install -y \
        binutils \
        bison \
        ca-certificates \
        clang-tools-extra \
        cmake \
        curl \
        doxygen \
        gcc \
        gcc-c++ \
        git \
        graphviz \
        make \
        ninja-build \
        perl \
        pkgconf-pkg-config \
        python3 \
        tar \
        unzip \
        zip \
    && dnf clean all

RUN git clone "${VCPKG_REPO}" /opt/vcpkg \
    && git -C /opt/vcpkg switch --detach "${VCPKG_REF}" \
    && /opt/vcpkg/bootstrap-vcpkg.sh -disableMetrics \
    && /opt/vcpkg/vcpkg fetch cmake > /dev/null \
    && find /opt/vcpkg/downloads -maxdepth 1 -type f -delete \
    && chmod -R a+rwX /opt/vcpkg

ENV VCPKG_ROOT=/opt/vcpkg \
    VCPKG_DISABLE_METRICS=1 \
    PATH="/opt/vcpkg:${PATH}"

# ---- Dependencies (Compiled vcpkg packages + AMS interfaces) ----
FROM ${DEV_BASE_IMAGE} AS deps
WORKDIR /build

COPY vcpkg.json ./
# Optional vcpkg binary cache sources; CI builds deps with --omit-history.
ARG VCPKG_BINARY_SOURCES="clear"
RUN /opt/vcpkg/vcpkg install --clean-after-build --x-install-root=/build/vcpkg_installed \
    && rm -rf /opt/vcpkg/buildtrees /opt/vcpkg/packages \
    && find /opt/vcpkg/downloads -maxdepth 1 -type f -delete \
    && chmod -R a+rwX /build

ARG CI_SERVER_FQDN
ARG HELLO_WORLD_SK_NAMESPACE
ARG RF_MEL_REPO=https://${CI_SERVER_FQDN}/${HELLO_WORLD_SK_NAMESPACE}/interfaces/rf-mel.git
ARG RF_MEL_REF=v2026.11.01
ARG COMMON_MEL_REPO=https://${CI_SERVER_FQDN}/${HELLO_WORLD_SK_NAMESPACE}/interfaces/common-mel.git
ARG COMMON_MEL_REF=v2026.11.01
ARG AMS_MATH_REPO=https://${CI_SERVER_FQDN}/${HELLO_WORLD_SK_NAMESPACE}/libraries/ams-math.git
ARG AMS_MATH_REF=v2026.11.01
ARG AMS_VITA_REPO=https://${CI_SERVER_FQDN}/${HELLO_WORLD_SK_NAMESPACE}/libraries/ams-vita.git
ARG AMS_VITA_REF=v2026.11.01

RUN rm -rf /build/vendor/ams-interfaces \
    && mkdir -p /build/vendor/ams-interfaces/rfmel /build/vendor/ams-interfaces/mel \
    && git -C /build/vendor/ams-interfaces/rfmel init --initial-branch=main \
    && git -C /build/vendor/ams-interfaces/rfmel remote add origin "${RF_MEL_REPO}" \
    && git -C /build/vendor/ams-interfaces/rfmel fetch --depth 1 origin "${RF_MEL_REF}" \
    && git -C /build/vendor/ams-interfaces/rfmel checkout --detach FETCH_HEAD \
    && rm -rf /build/vendor/ams-interfaces/rfmel/.git \
    && git -C /build/vendor/ams-interfaces/mel init --initial-branch=main \
    && git -C /build/vendor/ams-interfaces/mel remote add origin "${COMMON_MEL_REPO}" \
    && git -C /build/vendor/ams-interfaces/mel fetch --depth 1 origin "${COMMON_MEL_REF}" \
    && git -C /build/vendor/ams-interfaces/mel checkout --detach FETCH_HEAD \
    && rm -rf /build/vendor/ams-interfaces/mel/.git \
    && mkdir -p /build/vendor/ams-interfaces/rfmel/ams-math /build/vendor/ams-interfaces/rfmel/ams-vita \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-math init --initial-branch=main \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-math remote add origin "${AMS_MATH_REPO}" \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-math fetch --depth 1 origin "${AMS_MATH_REF}" \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-math checkout --detach FETCH_HEAD \
    && rm -rf /build/vendor/ams-interfaces/rfmel/ams-math/.git \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-vita init --initial-branch=main \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-vita remote add origin "${AMS_VITA_REPO}" \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-vita fetch --depth 1 origin "${AMS_VITA_REF}" \
    && git -C /build/vendor/ams-interfaces/rfmel/ams-vita checkout --detach FETCH_HEAD \
    && rm -rf /build/vendor/ams-interfaces/rfmel/ams-vita/.git \
    && chmod -R a+rwX /build/vendor

# ---- Builder Base (Resolves to pre-compiled base or compiled deps) ----
FROM ${BASE_BUILDER_IMAGE:-deps} AS builder-base

# ---- Squall RF MEL Provider ----
FROM ${SQUALL_MEL_IMAGE} AS squall-mel

# ---- Builder ----
FROM builder-base AS builder
WORKDIR /build

COPY Makefile CMakeLists.txt Doxyfile.in LICENSE INTENT.md README.md CONTRIBUTING.md ./
COPY config/ config/
COPY docs/ docs/
COPY include/ include/
COPY src/ src/
COPY tests/ tests/
COPY scripts/ scripts/
COPY --from=squall-mel /usr/lib64/libsquall_rf_mel.so /build/vendor/libs/librf_mel.so

RUN python3 scripts/validate_rf_mel.py --path vendor/libs/librf_mel.so \
    && cmake -S . -B build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE=/opt/vcpkg/scripts/buildsystems/vcpkg.cmake \
        -DVCPKG_INSTALLED_DIR=/build/vcpkg_installed \
        -DVCPKG_MANIFEST_INSTALL=OFF \
    && cmake --build build \
    && cmake --build build --target docs \
    && python3 scripts/generate_licenses.py \
    && chmod -R a+rwX /build/build /build/docs /build/THIRD_PARTY_LICENSES.html /build/vendor

# ---- Builder Cache ----
# Local builds resolve to the builder stage. CI may override this with a published builder image.
FROM ${BUILDER_PREFIX}builder${BUILDER_TAG} AS builder-cache

# ---- Runtime ----
FROM ${RUNTIME_IMAGE} AS runtime
RUN echo 'app:x:1000:1000::/home/app:/bin/sh' >> /etc/passwd \
    && echo 'app:x:1000:' >> /etc/group \
    && mkdir -p /home/app /etc/rf-fm-demod \
    && chown 1000:1000 /home/app

COPY --from=builder-cache /lib64/libstdc++.so.6* /lib64/
COPY --from=builder-cache /lib64/libatomic.so.1* /lib64/
COPY --from=builder-cache /build/vendor/libs/librf_mel.so /usr/lib64/
COPY --from=builder-cache /build/build/rf-fm-demod /usr/local/bin/rf-fm-demod
COPY config/default.json /etc/rf-fm-demod/config.json
COPY config/hitl-95_3.json /etc/rf-fm-demod/hitl-95_3.json
COPY config/rf_mel_registry.json /etc/rf-fm-demod/rf_mel_registry.json
COPY config/provider.json /etc/rf-fm-demod/provider.json

USER 1000
WORKDIR /home/app
ENV RF_FM_SKILL_HEALTH_ADDRESS=0.0.0.0 \
    RF_FM_SKILL_AUDIO_TCP_ADDRESS=0.0.0.0
EXPOSE 21327

HEALTHCHECK --interval=5s --timeout=2s --start-period=15s --retries=3 \
  CMD ["/usr/local/bin/rf-fm-demod", "--health-check"]

ENTRYPOINT ["/usr/local/bin/rf-fm-demod"]
CMD ["--config", "/etc/rf-fm-demod/config.json"]
