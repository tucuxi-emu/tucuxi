/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file shader_bench.h
 * @brief Shader compile benchmark for vm_test (issue #3, ADR 0004).
 *
 * vm_test measures the compile thread on real TEV shaders from the
 * generator (gx/tev_glsl.h), queued as presets through the shader table at
 * boot: two dialect probes (a trivial GLSL 3.30 shader and a GLSL 4.50 one
 * with explicit bindings), every libogc GX_SetTevOp preset alone and in four
 * two-stage pairs, then chains of 1 to 16 textured stages (three variants
 * each; 1, 2, 4 and 8 are reported, the rest load the main core for about a
 * second). Plain C, no Wii U headers.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "gx/shader_cache.h"

/** Stage counts measured, and variants of each. */
#define SHADER_BENCH_SIZES 4u
#define SHADER_BENCH_VARIANTS 3u
/** Probe shaders queued first. */
#define SHADER_BENCH_PROBES 2u
/** GX_SetTevOp presets and pairs queued after the probes. */
#define SHADER_BENCH_PRESETS 9u

/** Stage count of size class `n` (1, 2, 4, 8). */
unsigned
shader_bench_stages(unsigned n);

/**
 * Queue the probes, the GX_SetTevOp presets, the chains of the reported
 * sizes, then the rest, as GX_SHADER_SOURCE_PRESET requests.
 *
 * @return Distinct shaders queued (equal setups share one).
 */
unsigned
shader_bench_queue(gx_shader_cache *cache);

/**
 * Write the pixel shader for a shader ID queued by shader_bench_queue():
 * the probes' fixed sources, or gx_tev_pixel_glsl(). Matches
 * vm_shader_source_fn; thread-safe.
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
