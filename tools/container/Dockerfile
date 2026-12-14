# SPDX-License-Identifier: GPL-2.0-or-later
# The build image: the pinned devkitPro devkitPPC image plus CafeGLSL, the
# GLSL-to-GX2 shader compiler (ADR 0004), installed as a Wii U portlib.
# Published to the GitHub Container Registry by
# .github/workflows/devkitppc-image.yml; see tools/container/README.md.

# The upstream image, by digest. Changing it changes every build.
ARG DEVKITPPC_IMAGE=docker.io/devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868
FROM ${DEVKITPPC_IMAGE}

# CafeGLSL's Wii U static library release and its published SHA-256.
ARG CAFEGLSL_VERSION=1.0.0-rc1
ARG CAFEGLSL_SHA256=4c18928e9f0c56d041352d6b676c8bdd5b9f89a9c0f61b25fa56207a45aec0fc

RUN set -eux; \
    archive=/tmp/cafeglsl.tar.xz; \
    curl -fsSL -o "$archive" \
      "https://github.com/Exzap/CafeGLSL/releases/download/v${CAFEGLSL_VERSION}/cafeglsl-${CAFEGLSL_VERSION}-wiiu-ppc.tar.xz"; \
    echo "${CAFEGLSL_SHA256}  ${archive}" | sha256sum -c -; \
    prefix="$DEVKITPRO/portlibs/wiiu"; \
    tar -xJf "$archive" -C "$prefix" --strip-components=1; \
    mkdir -p "$prefix/licenses/cafeglsl" "$prefix/share/doc/cafeglsl"; \
    mv "$prefix/LICENSE" "$prefix/licenses/cafeglsl/LICENSE"; \
    mv "$prefix/README.md" "$prefix/share/doc/cafeglsl/README.md"; \
    test -f "$prefix/lib/libcafeglsl.a"; \
    test -f "$prefix/include/cafeglsl/CafeGLSLCompiler.h"; \
    rm -f "$archive"

LABEL org.opencontainers.image.source="https://github.com/tucuxi-emu/tucuxi"
LABEL org.opencontainers.image.description="devkitPro devkitPPC with CafeGLSL for building Tucuxi"
LABEL org.opencontainers.image.licenses="GPL-2.0-or-later AND MIT"
