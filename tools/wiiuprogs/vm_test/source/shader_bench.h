/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file shader_bench.h
 * @brief Shader compile benchmark for vm_test (issue #3, ADR 0004).
 *
 * Until the TEV shader generator exists (issue #4), vm_test measures the
 * compile thread with representative stand-ins: preset draw states with 1 to
 * 16 TEV stages (three variants each; 1, 2, 4 and 8 are reported, the rest
 * load the main core for about a second), queued through the real shader
 * table at boot, and a small GLSL writer that turns their shader IDs into
 * TEV-like pixel shaders. Two trivial probes go first, one in GLSL 3.30
 * and one in 4.50 with explicit bindings, to tell a broken compiler from a
 * dialect it does not accept.
 *
 * The writer is not the TEV generator: it approximates the combiners in
 * float and ignores integer wrap, compare modes, swap tables and indirect
 * texturing. It exists so compile times are measured on shaders of the right
 * size and shape. Plain C, no Wii U headers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "gx/shader_cache.h"

/** Stage counts measured, and variants of each. */
#define SHADER_BENCH_SIZES 4u
#define SHADER_BENCH_VARIANTS 3u
/** Probe shaders queued before the stage sets. */
#define SHADER_BENCH_PROBES 2u

/** Stage count of size class `n` (1, 2, 4, 8). */
unsigned
shader_bench_stages(unsigned n);

/**
 * Queue the probes, the presets of the reported sizes, then the rest, as
 * GX_SHADER_SOURCE_PRESET requests.
 *
 * @return Shaders queued.
 */
unsigned
shader_bench_queue(gx_shader_cache *cache);

/**
 * Write the pixel shader for a shader ID queued by shader_bench_queue().
 * Matches vm_shader_source_fn. Call it from one thread at a time (the
 * compile thread): it reads only `id`, but formats konst inputs in a static
 * buffer.
 */
bool
shader_bench_source(void *ctx, const gx_shader_id *id, char *source, size_t size);

/**
 * Which benchmark shader an ID is: a probe (`*probe` set to 0 for GLSL 3.30,
 * 1 for 4.50) or a preset (`*stages` set).
 *
 * @return false for an ID shader_bench_queue() did not make.
 */
bool
shader_bench_kind(const gx_shader_id *id, int *probe, unsigned *stages);
