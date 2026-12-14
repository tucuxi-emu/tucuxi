# SPDX-License-Identifier: GPL-2.0-or-later
# Sourced by every build script: the build image and a container engine.
#
#   DEVKITPPC_IMAGE   use another image, e.g. a local build of this directory
#   CONTAINER_ENGINE  use another engine (container, podman or docker)
#
# Sets IMAGE and ENGINE. POSIX sh, so sh and bash scripts can both source it.

# The image every build uses, by digest. Change it here; the workflows repeat
# it (static YAML), and tools/tests checks that every copy matches.
TUCUXI_DEVKITPPC_IMAGE="ghcr.io/tucuxi-emu/devkitppc-cafeglsl@sha256:e0d661cdc76ac194c3c36bc709be4a7cebd6d2709b94bdfa7118092600a2b9f9"

IMAGE="${DEVKITPPC_IMAGE:-$TUCUXI_DEVKITPPC_IMAGE}"

# Prefer Apple's container CLI, then podman, then docker.
ENGINE="${CONTAINER_ENGINE:-}"
if [ -z "$ENGINE" ]; then
	for candidate in container podman docker; do
		if command -v "$candidate" >/dev/null 2>&1; then
			ENGINE="$candidate"
			break
		fi
	done
fi
: "${ENGINE:?no container engine found; install podman or docker, or set CONTAINER_ENGINE}"
