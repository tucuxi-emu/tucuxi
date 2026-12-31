/* SPDX-License-Identifier: GPL-2.0-or-later */
/* mkdtemp, mkdir and rmdir are POSIX; the tool builds with -std=c99. */
#define _POSIX_C_SOURCE 200809L
/* macOS 27's SDK declares mkdtemp only at __DARWIN_C_FULL, which a strict
 * _POSIX_C_SOURCE hides; _DARWIN_C_SOURCE restores it. Ignored elsewhere. */
#define _DARWIN_C_SOURCE

#include <errno.h>
#include <stdbool.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "wii/boot.h"
#include "wii/bt.h"
#include "wii/bt_remote.h"
#include "wii/cpu.h"
#include "wii/di.h"
#include "wii/disc_boot.h"
#include "wii/dol.h"
#include "wii/ios.h"
#include "wii/memory.h"
#include "wii/net.h"
#include "wii/nand.h"
#include "wii/title.h"
#include "wii/wad.h"

#ifdef WII_HAVE_GXTOGX2
#include "wii/gpu.h"
#include "wii/recomp.h"
#include "wii/recomp_emit.h"
#ifdef WII_HAVE_GXTOGX2
#include "gx/efb_textures.h"
#include "gx/frame_textures.h"
#endif
#include "gx_thread.h"
#include "recomp_sim.h"
#endif

static uint8_t *
read_file(const char *path, size_t *out_size)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      perror(path);
      return NULL;
   }

   if (fseek(file, 0, SEEK_END) != 0) {
      fclose(file);
      return NULL;
   }
   const long length = ftell(file);
   if (length < 0) {
      fclose(file);
      return NULL;
   }
   rewind(file);

   uint8_t *data = malloc(length ? (size_t) length : 1u);
   if (!data) {
      fclose(file);
      return NULL;
   }
   if (fread(data, 1, (size_t) length, file) != (size_t) length) {
      free(data);
      fclose(file);
      return NULL;
   }

   fclose(file);
   *out_size = (size_t) length;
   return data;
}

static bool
parse_number(const char *text, uint64_t maximum, uint64_t *result)
{
   char *end = NULL;

   if (!text || text[0] == '\0' || text[0] == '-') {
      return false;
   }

   errno = 0;
   const unsigned long long value = strtoull(text, &end, 0);
   if (errno == ERANGE || !end || *end != '\0' || value > maximum) {
      return false;
   }

   *result = (uint64_t) value;
   return true;
}

/* WII_TICK_CHECK=1: at every call the gate would skip, run the tick anyway
 * and report any device state it changed. A clean run proves the skips. */
#ifdef WII_HAVE_GXTOGX2
/*
 * WII_GX_TEXTURES=1: find and decode the textures of every completed frame as
 * vm_display does on a Wii U, and count what that takes. WII_GX_TEXTURES=full
 * reads every texture after each invalidate, noted writes or not: a program that
 * then decodes more of them writes texels that nobody notes.
 */
typedef struct texture_stats
{
   bool enabled;
   uint32_t completed; /* The GPU's count at the last frame looked at. */
   uint32_t frames;
   uint32_t most;      /* Images in the frame that has the most. */
   uint64_t images;
   uint64_t decoded;
   uint64_t compared;  /* Read to see whether they changed. */
   uint64_t bytes;     /* Decoded, as RGBA8. */
   uint64_t failed;
   uint64_t dropped;
   uint64_t ns;
} texture_stats;

static texture_stats s_textures;

static void
count_textures(const wii_gpu *gpu)
{
   /* As VM_TEXTURE_POOL_SIZE in lib/include/vm/display.h. */
   static uint8_t pool[12u * 1024u * 1024u];
   static gx_frame_textures textures;
   static gx_texture_cache cache;
   const gx_frame *frame = wii_gpu_last_frame(gpu);

   if (!s_textures.enabled || !frame || s_textures.completed == gpu->frames_completed) {
      return;
   }
   s_textures.completed = gpu->frames_completed;
   struct timespec start;
   struct timespec end;
   clock_gettime(CLOCK_MONOTONIC, &start);
   gx_frame_textures_build_cached(&textures, frame, &gpu->builder, pool, sizeof(pool), &cache);
   s_textures.compared = cache.compared;
   clock_gettime(CLOCK_MONOTONIC, &end);
   s_textures.ns += (uint64_t) ((end.tv_sec - start.tv_sec) * 1000000000ll + end.tv_nsec -
                                start.tv_nsec);
   s_textures.frames++;
   s_textures.images += textures.count;
   s_textures.decoded += textures.count - textures.cached - textures.failed;
   s_textures.bytes += textures.pool_used;
   s_textures.failed += textures.failed;
   s_textures.dropped += textures.dropped;
   if (textures.count > s_textures.most) {
      s_textures.most = textures.count;
   }
}
#endif

typedef struct tick_check
{
   wii_ios ios;
   wii_vi vi;
   wii_dsp dsp;
   wii_irq irq;
   wii_bt bt;
   wii_bt_remote remote;
   uint64_t skips;
   uint64_t failures;
} tick_check;

static void
tick_check_run(tick_check *check, wii_ios *ios, bool irq_active)
{
   ios->tick_checks++;
   if (wii_ios_tick_due(ios, irq_active)) {
      wii_ios_tick_scheduled(ios, irq_active);
      return;
   }
   check->skips++;
   check->ios = *ios;
   check->vi = *ios->vi;
   check->dsp = *ios->dsp;
   check->irq = *ios->irq;
   check->bt = *ios->bt;
   check->remote = *ios->bt->remote;
   wii_ios_set_irq_active(ios, irq_active);
   wii_ios_tick(ios);
   const char *changed =
      memcmp(&check->ios, ios, sizeof(*ios)) ? "ios" :
      memcmp(&check->vi, ios->vi, sizeof(check->vi)) ? "vi" :
      memcmp(&check->dsp, ios->dsp, sizeof(check->dsp)) ? "dsp" :
      memcmp(&check->irq, ios->irq, sizeof(check->irq)) ? "irq" :
      memcmp(&check->bt, ios->bt, sizeof(check->bt)) ? "bt" :
      memcmp(&check->remote, ios->bt->remote, sizeof(check->remote)) ? "remote" : NULL;
   if (changed && check->failures++ < 5u) {
      printf("tick check: a skipped tick changed %s at tb %llu\n", changed,
             (unsigned long long) *ios->tb);
   }
}

typedef struct ios_tick_ctx
{
   wii_ios *ios;
   wii_cpu *cpu;
#ifdef WII_HAVE_GXTOGX2
   wii_gpu *gpu;
   bool gx_lockstep; /**< WII_GX_THREAD=lockstep: sync at every tick. */
#endif
   /* The recompiler's dispatcher ticks through the gate, as on the Wii U. */
   bool gated;
   /* WII_TICK_CHECK=1: prove the gate's skips on this run. */
   tick_check *check;
} ios_tick_ctx;

#ifdef WII_HAVE_GXTOGX2
/* The idle hook with a GX worker: a guest waiting for the GPU must not have
 * its clock moved past the work, so let the worker finish first. */
static uint64_t
gx_idle(void *ctx)
{
   ios_tick_ctx *state = ctx;
   return wii_gpu_sync(state->gpu) ? 0 : wii_ios_next_event(state->ios);
}
#endif


static void
ios_tick(void *ctx)
{
   ios_tick_ctx *state = ctx;

   /* WII_WATCH=<addr>[,<expected>] reports the first tick at which the word at
    * an address differs from the expected value (default 0). */
   static uint32_t watch_address;
   static uint32_t watch_expected;
   static bool watch_armed;
   if (!watch_armed) {
      const char *watch_env = getenv("WII_WATCH");
      watch_expected = 0;
      watch_armed = true;
      if (watch_env) {
         unsigned long address = 0;
         unsigned long expected = 0;
         if (sscanf(watch_env, "%lx,%lx", &address, &expected) >= 1) {
            watch_address = (uint32_t)address;
            watch_expected = (uint32_t)expected;
            watch_armed = false;
         }
      }
   }
   /* Report the first unimplemented guest instruction of the run. */
   static uint32_t seen_unsupported;
   if (state->cpu->unsupported_count > seen_unsupported && seen_unsupported == 0) {
      printf("first unsupported: pc 0x%08X instruction 0x%08X lr 0x%08X r1 0x%08X\n",
             state->cpu->last_unsupported_pc, state->cpu->last_unsupported_instruction,
             state->cpu->lr, state->cpu->gpr[1]);
   }
   seen_unsupported = state->cpu->unsupported_count;

   if (!watch_armed && state->ios && state->ios->memory) {
      uint32_t word = 0;
      if (wii_mem_read(state->ios->memory, watch_address, 4, &word) &&
          word != watch_expected) {
         printf("watch: mem[0x%08X] = 0x%08X at pc 0x%08X after %llu instructions\n",
                watch_address, word, state->cpu->pc,
                (unsigned long long)state->cpu->instructions);
         watch_armed = true;
      }
   }

#ifdef WII_HAVE_GXTOGX2
   /* Keep up with the guest's GX stream; this also delivers the pixel engine
    * interrupts GX_DrawDone and GX_SetDrawSync wait for. */
   if (state->gpu != NULL) {
      if (state->gx_lockstep) {
         wii_gpu_sync(state->gpu);
      } else if (!state->gated || wii_gpu_service_due(state->gpu)) {
         wii_gpu_service(state->gpu);
      }
   }
#endif
   /* libogc uses rfi to enter its dispatcher as well as to leave it. RI remains
    * clear throughout the dispatcher; the external-entry latch does not. */
   const bool irq_active = (state->cpu->msr & WII_MSR_RI) == 0;
   if (!state->gated) {
      wii_ios_set_irq_active(state->ios, irq_active);
      wii_ios_tick(state->ios);
   } else if (state->check == NULL) {
      wii_ios_tick_if_due(state->ios, irq_active);
   } else {
      tick_check_run(state->check, state->ios, irq_active);
   }
#ifdef WII_HAVE_GXTOGX2
   if (state->gpu != NULL && state->ios->vi != NULL) {
      wii_gpu_retrace(state->gpu, state->ios->vi->interrupts);
      count_textures(state->gpu);
   }
#endif
}

/* The title the guest runs as, for ES: WII_TITLE_ID (16 hex digits, a dash
 * between the halves allowed), else the title whose NAND directory holds the
 * program (".../title/<hi>/<lo>/content/<id>.app"). False keeps the default,
 * the System Menu. */
static bool
guest_title_id(const char *program, uint64_t *title_id)
{
   const char *env = getenv("WII_TITLE_ID");
   char digits[17];
   size_t count = 0;

   if (env && env[0] != '\0') {
      for (const char *p = env; *p && count < 16; p++) {
         if (*p != '-') {
            digits[count++] = *p;
         }
      }
   } else {
      return wii_title_from_path(program, title_id);
   }
   digits[count] = '\0';
   char *end = NULL;
   const unsigned long long value = strtoull(digits, &end, 16);
   if (count != 16 || !end || *end != '\0') {
      fprintf(stderr, "WII_TITLE_ID: expected 16 hex digits\n");
      return false;
   }
   *title_id = value;
   return true;
}

/* The guest NAND. WII_NAND_ROOT selects it:
 *   unset    a fresh temporary directory, deleted when the run ends;
 *   "off"    no NAND: /dev/fs opens but its ioctls fail, as before FS existed;
 *   a path   a persistent directory, created if missing, or if it ends in
 *            .bin a NAND file (ADR 0020), as on the Wii U.
 * Missing SYSCONF and setting.txt are generated into the root either way. */
typedef struct nand_setup
{
   wii_nand nand;
   bool enabled;
   bool temporary;
} nand_setup;

static bool
is_nand_file(const char *path)
{
   const size_t length = strlen(path);
   return length > 4u && strcmp(path + length - 4u, ".bin") == 0;
}

/* The program: a host file, or nand:/title/... in the NAND. */
static uint8_t *
read_program(const char *path, size_t *size)
{
   static wii_nand nand;
   const size_t prefix = strlen(WII_TITLE_NAND_PREFIX);
   if (strncmp(path, WII_TITLE_NAND_PREFIX, prefix) != 0) {
      return read_file(path, size);
   }
   const char *root = getenv("WII_NAND_ROOT");
   if (!root || !(is_nand_file(root) ? wii_nand_open_image(&nand, root, false, NULL)
                                     : wii_nand_init(&nand, root))) {
      fprintf(stderr, "%s: WII_NAND_ROOT is no NAND\n", path);
      return NULL;
   }
   uint8_t *data = wii_nand_load(&nand, path + prefix, size);
   wii_nand_close_all(&nand);
   if (!data) {
      fprintf(stderr, "%s: not in the NAND\n", path);
   }
   return data;
}

static bool
nand_setup_open(nand_setup *setup)
{
   const char *root = getenv("WII_NAND_ROOT");
   char temporary[WII_NAND_ROOT_MAX];

   memset(setup, 0, sizeof(*setup));
   if (root && strcmp(root, "off") == 0) {
      printf("nand: off\n");
      return true;
   }
   if (!root || root[0] == '\0') {
      const char *base = getenv("TMPDIR");
      snprintf(temporary, sizeof(temporary), "%s/wii-nand-XXXXXX",
               base && base[0] ? base : "/tmp");
      if (!mkdtemp(temporary)) {
         perror("mkdtemp");
         return false;
      }
      root = temporary;
      setup->temporary = true;
   } else if (!is_nand_file(root) && mkdir(root, 0777) != 0 && errno != EEXIST) {
      perror(root);
      return false;
   }

   const bool file = is_nand_file(root);
   if (file ? !wii_nand_open_image(&setup->nand, root, access(root, F_OK) != 0, NULL)
            : !wii_nand_init(&setup->nand, root)) {
      fprintf(stderr, "nand: %s is not a usable %s\n", root,
              file ? "NAND file, or is in use" : "directory");
      return false;
   }
   setup->enabled = true;
   const int32_t installed = wii_nand_install_defaults(&setup->nand, NULL);
   if (installed != WII_FS_OK) {
      fprintf(stderr, "nand: could not install SYSCONF (%d)\n", (int) installed);
   }
   printf("nand: %s (%s)\n", root, setup->temporary ? "temporary" : "persistent");
   return true;
}

static void
nand_setup_close(nand_setup *setup)
{
   if (!setup->enabled) {
      return;
   }
   wii_nand_close_all(&setup->nand);
   if (setup->nand.sync_error != WII_FS_OK) {
      fprintf(stderr, "nand: changes were lost (%d)\n", (int) setup->nand.sync_error);
   }
   if (setup->temporary) {
      if (wii_nand_wipe(&setup->nand) != WII_FS_OK || rmdir(setup->nand.root) != 0) {
         fprintf(stderr, "nand: could not remove %s\n", setup->nand.root);
      }
   }
}

/* Decode a texture map with the GPU's palettes and print its first row (at
 * most 8 texels) as RRGGBBAA. */
static void
print_gx_texels(const gx_frame_builder *builder, uint32_t state, unsigned map_index,
                const gx_texture_map *map)
{
   static uint8_t rgba[GX_TEXTURE_MAX_SIDE * GX_TEXTURE_MAX_SIDE * 6u]; /* and mipmaps */
   printf("gx state %u map %u texels=", state, map_index);
   if (!gx_frame_builder_decode_texture(builder, map, rgba, sizeof(rgba))) {
      printf("undecodable\n");
      return;
   }
   for (unsigned x = 0; x < map->width && x < 8u; x++) {
      const uint8_t *t = &rgba[x * 4u];
      printf("%s%02X%02X%02X%02X", x ? "," : "", t[0], t[1], t[2], t[3]);
   }
   printf("\n");
}

/* How many times the frame's draws cover the screen, by the TEV stages each
 * pixel takes. Triangles are cut to the screen by their bounding box, so
 * those across an edge count roughly; the scissor does not count. */
static void
print_gx_fill(const gx_frame *frame)
{
   double layers = 0.0;
   double stages = 0.0;
   double textures = 0.0;
   for (uint32_t d = frame->shown_first; d < frame->draw_count; d++) {
      const gx_frame_draw *draw = &frame->draws[d];
      const gx_draw_state *state = &frame->states[draw->state];
      const bool quads = draw->primitive == GX_PRIMITIVE_QUADS;
      const bool strip = draw->primitive == GX_PRIMITIVE_TRIANGLE_STRIP;
      const bool fan = draw->primitive == GX_PRIMITIVE_TRIANGLE_FAN;
      if (!quads && !strip && !fan && draw->primitive != GX_PRIMITIVE_TRIANGLES) {
         continue;
      }
      double area = 0.0;
      const uint32_t step = quads ? 4u : strip || fan ? 1u : 3u;
      for (uint32_t i = 0; i + (quads ? 4u : 3u) <= draw->count; i += step) {
         for (unsigned half = 0; half < (quads ? 2u : 1u); half++) {
            const uint32_t corner[3] = { fan ? 0u : i, i + 1u + half, i + 2u + half };
            double x[3], y[3];
            bool front = true;
            for (unsigned c = 0; c < 3; c++) {
               const float *v = frame->vertices[draw->first + corner[c]].position;
               front = front && v[3] > 0.0f;
               x[c] = v[0] / v[3];
               y[c] = v[1] / v[3];
            }
            if (!front) {
               continue;
            }
            const double left = fmin(x[0], fmin(x[1], x[2])), right = fmax(x[0], fmax(x[1], x[2]));
            const double low = fmin(y[0], fmin(y[1], y[2])), high = fmax(y[0], fmax(y[1], y[2]));
            const double box = (right - left) * (high - low);
            const double seen = fmax(fmin(right, 1.0) - fmax(left, -1.0), 0.0) *
                                fmax(fmin(high, 1.0) - fmax(low, -1.0), 0.0);
            if (box > 0.0) {
               area += fabs((x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0])) /
                       2.0 * seen / box / 4.0;
            }
         }
      }
      unsigned samples = 0;
      for (unsigned n = 0; n < state->gen.tev_stages && n < GX_TEV_STAGES; n++) {
         samples += state->stages[n].texture_enabled;
      }
      layers += area;
      stages += area * state->gen.tev_stages;
      textures += area * samples;
   }
   printf("gx fill layers=%.1f stages=%.1f textures=%.1f\n", layers, stages, textures);
}

/* The frame's draws and the state each one names: active TEV stages, the
 * texture maps they sample (with their first texels), blending, depth and
 * cull. At most 8 of each. */
static void
print_gx_draws(const gx_frame *frame, const gx_frame_builder *builder)
{
   for (uint32_t d = 0; d < frame->draw_count && d < 8u; d++) {
      const gx_frame_draw *draw = &frame->draws[d];
      printf("gx draw %u primitive=%u first=%u count=%u state=%u\n", d, draw->primitive,
             draw->first, draw->count, draw->state);
   }
   for (uint32_t i = 0; i < frame->state_count && i < 8u; i++) {
      const gx_draw_state *state = &frame->states[i];
      printf("gx state %u stages=%u texgens=%u texcoords=%u channels=%u texmaps=0x%02X "
             "cull=%u blend=%u src=%u dst=%u ztest=%u zfunc=%u zupdate=%u "
             "scissor=%u,%u,%u,%u line=%u point=%u logic_op=%u logic=%u dst_alpha=%u,%u "
             "fog=%u ztexture=%u,%u,%u,0x%06X\n",
             i, state->gen.tev_stages, state->gen.texgens, state->texcoords,
             state->gen.color_channels, state->texmaps, state->gen.cull_mode,
             state->blend.blend, state->blend.source, state->blend.destination,
             state->depth.test, state->depth.func, state->depth.update,
             state->scissor.x, state->scissor.y, state->scissor.width, state->scissor.height,
             state->sizes.line, state->sizes.point, state->blend.logic_op, state->blend.logic,
             state->dst_alpha.enable, state->dst_alpha.value, gx_fog_type(&state->fog),
             state->z_texture.op, state->z_texture.type, state->z_texture.depth,
             state->z_texture.bias);
      for (unsigned n = 0; n < state->gen.tev_stages && n < GX_TEV_STAGES; n++) {
         const gx_tev_stage *stage = &state->stages[n];
         printf("gx state %u stage %u texture=%u texmap=%u texcoord=%u channel=%u "
                "color=%u,%u,%u,%u alpha=%u,%u,%u,%u\n",
                i, n, stage->texture_enabled, stage->texmap, stage->texcoord,
                stage->channel, stage->color.a, stage->color.b, stage->color.c,
                stage->color.d, stage->alpha.a, stage->alpha.b, stage->alpha.c,
                stage->alpha.d);
      }
      for (unsigned m = 0; m < GX_TEXMAPS; m++) {
         if (state->texmaps & (1u << m)) {
            const gx_texture_map *map = &state->maps[m];
            printf("gx state %u map %u address=0x%08X size=%ux%u format=%u wrap=%u,%u "
                   "tlut=0x%X/%u levels=%u lod=%u-%u/16 bias=%d/32 filter=%u,%u,%u "
                   "aniso=%u\n",
                   i, m, map->address, map->width, map->height, map->format, map->wrap_s,
                   map->wrap_t, map->tlut_offset, map->tlut_format,
                   gx_texture_image_levels(map), map->min_lod, map->max_lod, map->lod_bias,
                   map->mag_filter, map->min_filter, map->mip_filter, map->anisotropy);
            print_gx_texels(builder, i, m, map);
         }
      }
   }
}

/*
 * WII_RECOMP_STATS=1: estimate, from an interpreter run, where the
 * recompiler would run each executed instruction: as native code, through
 * the interpreter helper inside a block, or as a dispatcher interpreter step
 * (unknown encodings). Block boundaries, interrupts and a full cache are not
 * modelled, so this is an upper bound on what runs inside blocks.
 */
typedef struct recomp_estimate
{
   uint64_t native;
   uint64_t helper;
   uint64_t interpreted;
   struct { uint32_t key; uint32_t word; uint64_t count; } ops[512];
   struct { uint32_t word; uint8_t valid; uint8_t native; } memo[4096];
} recomp_estimate;

static void
recomp_estimate_count(recomp_estimate *est, uint32_t word)
{
   const unsigned m = (word * 2654435761u) >> 20;
   bool native;

   if (wii_recomp_classify(word) == WII_RECOMP_KIND_UNKNOWN) {
      est->interpreted++;
      return;
   }
   if (est->memo[m].valid && est->memo[m].word == word) {
      native = est->memo[m].native != 0;
   } else {
      native = wii_recomp_is_native(word);
      est->memo[m].word = word;
      est->memo[m].valid = 1;
      est->memo[m].native = native ? 1 : 0;
   }
   if (native) {
      est->native++;
      return;
   }
   est->helper++;

   const uint32_t key = wii_recomp_op_key(word);
   const unsigned slots = (unsigned) (sizeof(est->ops) / sizeof(est->ops[0]));
   for (unsigned probe = 0, i = (key * 2654435761u) >> 23; probe < slots;
        probe++, i = (i + 1) % slots) {
      if (est->ops[i].count == 0) {
         est->ops[i].key = key;
         est->ops[i].word = word;
         est->ops[i].count = 1;
         return;
      }
      if (est->ops[i].key == key) {
         est->ops[i].count++;
         return;
      }
   }
}

static void
recomp_estimate_print(recomp_estimate *est)
{
   const uint64_t total = est->native + est->helper + est->interpreted;
   const unsigned slots = (unsigned) (sizeof(est->ops) / sizeof(est->ops[0]));

   printf("recomp estimate: native=%llu (%.2f%%) helper=%llu (%.2f%%) "
          "interpreted=%llu\n",
          (unsigned long long) est->native,
          total ? 100.0 * (double) est->native / (double) total : 0.0,
          (unsigned long long) est->helper,
          total ? 100.0 * (double) est->helper / (double) total : 0.0,
          (unsigned long long) est->interpreted);
   printf("recomp helper ops:");
   for (unsigned n = 0; n < 20; n++) {
      unsigned best = slots;
      for (unsigned i = 0; i < slots; i++) {
         if (est->ops[i].count != 0 &&
             (best == slots || est->ops[i].count > est->ops[best].count)) {
            best = i;
         }
      }
      if (best == slots) {
         break;
      }
      printf(" %s=%llu", wii_recomp_name(est->ops[best].word),
             (unsigned long long) est->ops[best].count);
      est->ops[best].count = 0;
   }
   printf("\n");
}

/* A WAV file of the audio DMA's blocks. */
typedef struct audio_dump
{
   FILE *file;
   wii_memory *memory;
   uint32_t bytes;
   uint32_t rate;
} audio_dump;

static void
put_le(uint8_t *out, uint32_t value, unsigned size)
{
   for (unsigned i = 0; i < size; i++) {
      out[i] = (uint8_t) (value >> (i * 8u));
   }
}

static void
audio_dump_header(const audio_dump *dump)
{
   uint8_t header[44] = "RIFF....WAVEfmt ";
   put_le(&header[4], 36u + dump->bytes, 4);
   put_le(&header[16], 16u, 4);
   put_le(&header[20], 1u, 2); /* PCM */
   put_le(&header[22], 2u, 2); /* stereo */
   put_le(&header[24], dump->rate, 4);
   put_le(&header[28], dump->rate * 4u, 4);
   put_le(&header[32], 4u, 2);
   put_le(&header[34], 16u, 2);
   memcpy(&header[36], "data", 4);
   put_le(&header[40], dump->bytes, 4);
   fseek(dump->file, 0, SEEK_SET);
   fwrite(header, 1, sizeof(header), dump->file);
}

static bool
audio_dump_open(audio_dump *dump, const char *path, wii_memory *memory)
{
   dump->file = fopen(path, "wb");
   dump->memory = memory;
   dump->rate = 48000u;
   if (!dump->file) {
      fprintf(stderr, "cannot write %s\n", path);
      return false;
   }
   audio_dump_header(dump);
   return true;
}

/* wii_dsp_audio_fn: big-endian, right first, to little-endian, left first. */
static void
audio_dump_block(void *ctx, uint32_t address, uint32_t bytes, uint32_t rate)
{
   audio_dump *dump = ctx;
   dump->rate = rate;
   for (uint32_t at = 0; at + 4u <= bytes; at += 4u) {
      uint8_t in[4] = { 0 };
      wii_mem_read_bytes(dump->memory, address + at, in, sizeof(in));
      const uint8_t out[4] = { in[3], in[2], in[1], in[0] };
      dump->bytes += (uint32_t) fwrite(out, 1, sizeof(out), dump->file);
   }
}

static void
audio_dump_close(audio_dump *dump)
{
   if (dump->file) {
      audio_dump_header(dump);
      fclose(dump->file);
      dump->file = NULL;
      printf("audio: %u ms written\n", dump->bytes / 4u / (dump->rate / 1000u));
   }
}

/* The callers of what runs now: each frame has the one before it at +0 and
 * its caller's return address at +4 of that. */
static void
print_callers(const wii_cpu *cpu)
{
   uint32_t frame = cpu->gpr[1];
   printf("callers: %08X", (unsigned) cpu->lr);
   for (unsigned i = 0; i < 16u; i++) {
      uint32_t next = 0;
      uint32_t lr = 0;
      if (!wii_mem_read(cpu->memory, frame, 4, &next) || next <= frame ||
          !wii_mem_read(cpu->memory, next + 4u, 4, &lr)) {
         break;
      }
      printf(" %08X", (unsigned) lr);
      frame = next;
   }
   printf("\n");
}

/* WII_IPC_TRACE=1: a line for each request to IOS, with its first words;
 * 2: and the guest's calls that led to it. */
static const wii_cpu *s_trace_cpu;

static void
print_request(void *ctx, const uint32_t words[8], int32_t result)
{
   static const char *const commands[] = { "?",    "open",  "close",  "read",
                                           "write", "seek", "ioctl", "ioctlv" };
   static char names[64][24]; /* by descriptor */
   wii_memory *memory = ctx;
   const uint32_t fd = words[2];
   if (s_trace_cpu) {
      print_callers(s_trace_cpu);
   }
   if (words[0] == 1u) {
      char path[64] = "";
      for (unsigned i = 0; i < sizeof(path) - 1u; i++) {
         uint32_t letter = 0;
         if (!wii_mem_read(memory, (words[3] | 0x80000000u) + i, 1, &letter) || letter == 0) {
            break;
         }
         path[i] = (char) letter;
      }
      if (result >= 0 && result < 64) {
         snprintf(names[result], sizeof(names[0]), "%.23s", path);
      }
      printf("ipc: open %s = %d\n", path, (int) result);
      return;
   }
   const uint32_t at = words[0] == 7u ? words[6] : words[4];
   uint32_t in[4] = { 0 };
   uint32_t first = 0;
   (void) wii_mem_read(memory, at | 0x80000000u, 4, &first);
   for (unsigned i = 0; words[0] >= 6u && i < 4u; i++) {
      const uint32_t from = words[0] == 7u ? first : at;
      (void) (from != 0 && wii_mem_read(memory, (from | 0x80000000u) + i * 4u, 4, &in[i]));
   }
   printf("ipc: %s %s(%u) %x %x %x %x [%x %x %x %x] = %d\n",
          commands[words[0] < 8u ? words[0] : 0u], fd < 64u ? names[fd] : "", (unsigned) fd,
          (unsigned) words[3], (unsigned) words[4], (unsigned) words[5], (unsigned) words[6],
          (unsigned) in[0], (unsigned) in[1], (unsigned) in[2], (unsigned) in[3], (int) result);
}

/* Put the keys of the OTP dump that WII_OTP names in the drive. */
static void
load_disc_keys(wii_di *di)
{
   const char *path = getenv("WII_OTP");
   uint8_t otp[WII_OTP_SIZE];
   FILE *file = path ? fopen(path, "rb") : NULL;
   if (file && fread(otp, 1, sizeof(otp), file) == sizeof(otp)) {
      wii_disc_keys keys;
      wii_disc_keys_from_otp(&keys, otp);
      wii_di_set_keys(di, &keys);
      wii_wipe(&keys, sizeof(keys));
   } else if (path) {
      fprintf(stderr, "disc: %s is no OTP dump\n", path);
   }
   if (file) {
      fclose(file);
   }
   wii_wipe(otp, sizeof(otp));
}

/* Load the game on the disc in the drive. */
static bool
start_disc(wii_ios *ios, wii_di *di, wii_memory *memory, uint32_t *entry)
{
   wii_disc_result result = wii_di_open_partition(di, di->info.game);
   if (result == WII_DISC_OK) {
      result = wii_disc_boot(memory, &di->disc, &di->info, &di->partition, entry);
   }
   if (result != WII_DISC_OK) {
      fprintf(stderr, "disc: %s\n", wii_disc_result_text(result));
      return false;
   }
   if (!wii_ios_set_disc_title(ios)) {
      fprintf(stderr, "disc: the NAND has no room for the title's folders\n");
   }
   uint32_t number = 0;
   uint16_t revision = 0;
   if (wii_ios_disc_ios(ios, &number, &revision)) {
      (void) wii_boot_set_ios(memory, number, revision);
   }
   printf("disc: %s \"%s\", title %08X-%08X, ios %u revision %u, entry 0x%08X\n", di->info.id,
          di->info.name, (unsigned) (di->partition.title >> 32), (unsigned) di->partition.title,
          (unsigned) number, (unsigned) revision, (unsigned) *entry);
   return true;
}

static void
print_sd_change(void *ctx, wii_sd_change change, const char *path)
{
   (void) ctx;
   printf("sd: %s %s\n", wii_sd_change_name(change), path);
}

int
main(int argc, char **argv)
{
   uint64_t max_steps = 1000000;
   uint64_t dump_address = 0;

   if (argc < 2 || argc > 4) {
      fprintf(stderr,
              "usage: %s <guest.dol|guest.elf|disc.iso|disc.wbfs> [max_steps] [dump_address]\n",
              argv[0]);
      return 2;
   }
   if ((argc >= 3 && !parse_number(argv[2], UINT64_MAX, &max_steps)) ||
       (argc == 4 && !parse_number(argv[3], UINT32_MAX, &dump_address))) {
      fprintf(stderr, "invalid numeric argument\n");
      return 2;
   }

   size_t file_size = 0;
   /* A disc image starts the game on it; WII_OTP names the keys. */
   const bool from_disc = wii_disc_is_image_name(argv[1]);
   uint8_t *file_data = from_disc ? NULL : read_program(argv[1], &file_size);
   if (!file_data && !from_disc) {
      return 2;
   }

   /* One buffer: the recompiler simulator maps it as one piece. */
   uint8_t *mem1 = calloc(1, WII_MEM1_SIZE + WII_MEM2_SIZE);
   uint8_t *mem2 = mem1 ? mem1 + WII_MEM1_SIZE : NULL;
   if (!mem1) {
      fprintf(stderr, "out of memory\n");
      free(file_data);
      free(mem1);
      return 2;
   }

   wii_memory memory;
   if (!wii_memory_init(&memory, mem1, WII_MEM1_SIZE, mem2, WII_MEM2_SIZE)) {
      fprintf(stderr, "failed to initialise guest memory\n");
      free(file_data);
      free(mem1);
      return 2;
   }

   memory.permissive_mmio = true;
   /* The low-memory boot information the Wii U build writes too (arena and
    * IPC buffer bounds, IOS version, ...). Retail code reads it: the SDK
    * takes its MEM2 arena from the IPC buffer bounds at 0x80003130.
    * WII_GAME_ID sets the four-character game ID (default "TEST"). */
   if (!wii_init_boot_info(&memory, getenv("WII_GAME_ID"))) {
      fprintf(stderr, "failed to write the boot information\n");
      free(file_data);
      free(mem1);
      return 2;
   }
   wii_ios ios;
   wii_irq irq;
   wii_dsp dsp;
   wii_irq_init(&irq);
   wii_dsp_init(&dsp);
   wii_dsp_attach_memory(&dsp, &memory);
   wii_ios_init(&ios, &memory);
   if (getenv("WII_IPC_TRACE")) {
      wii_ios_set_request_fn(&ios, print_request, &memory);
   }
   wii_ios_attach_irq(&ios, &irq);
   wii_ios_attach_dsp(&ios, &dsp);
   wii_si si;
   wii_si_init(&si, &irq);
   wii_ios_attach_si(&ios, &si);

   wii_wpad wpad;
   wii_wpad_init(&wpad);
   wii_ios_attach_wpad(&ios, &wpad);
   wii_bt bt;
   wii_bt_init(&bt);
   wii_ios_attach_bt(&ios, &bt);
   /* The host-backed network, when this host has a socket stack. */
   static wii_net net;
   if (wii_net_init(&net)) {
      wii_ios_attach_net(&ios, &net);
      printf("net: %u.%u.%u.%u\n", net.ip[0], net.ip[1], net.ip[2], net.ip[3]);
   } else {
      printf("net: unavailable\n");
   }
   /* The front SD card. WII_SD_ROOT names a host folder whose files the
    * card holds; the guest's changes are written back when the run ends.
    * Unset gives an empty card that is thrown away. */
   const char *sd_root = getenv("WII_SD_ROOT");
   if (sd_root && sd_root[0] == '\0') {
      sd_root = NULL;
   }
   /* WII_SD_RULES names a permissions.yaml, applied to the program that
    * WII_ARGV says is running. */
   static wii_sd_rules sd_rules;
   const char *rules_path = getenv("WII_SD_RULES");
   const char *rules_argv = getenv("WII_ARGV");
   char rules_app[WII_SD_RULE_PATH];
   bool have_rules = false;
   if (rules_path && rules_path[0]) {
      static char rules_text[64 * 1024];
      static wii_config_warnings warnings;
      FILE *rules_file = fopen(rules_path, "rb");
      if (rules_file && wii_sd_rules_app(rules_argv, rules_app, sizeof(rules_app))) {
         const size_t n = fread(rules_text, 1, sizeof(rules_text), rules_file);
         wii_sd_rules_parse(&sd_rules, rules_app, rules_text, n, &warnings);
         have_rules = true;
         printf("sd: rules for %s, warnings=%u\n", rules_app, warnings.count);
         for (unsigned i = 0; i < warnings.count && i < WII_CONFIG_WARNINGS_KEPT; i++) {
            printf("sd: rules line %u: %s\n", warnings.entry[i].line, warnings.entry[i].text);
         }
      } else {
         fprintf(stderr, "sd: WII_SD_RULES needs a readable file and WII_ARGV=sd:/apps/...\n");
      }
      if (rules_file) {
         fclose(rules_file);
      }
   }
   wii_sd *sd = wii_sd_open_rules(sd_root, have_rules ? &sd_rules : NULL);
   if (sd) {
      wii_ios_attach_sd(&ios, sd);
      printf("sd: %s\n", sd_root ? sd_root : "empty (not saved)");
   } else {
      fprintf(stderr, "sd: cannot build a card from %s\n", sd_root ? sd_root : "nothing");
   }
   /* The disc in the drive. WII_DISC_IMAGE names an ISO or WBFS; unset
    * leaves /dev/di openable with no image attached. */
   wii_di di;
   memset(&di, 0, sizeof(di));
   const char *disc_path = from_disc ? argv[1] : getenv("WII_DISC_IMAGE");
   if (disc_path && disc_path[0] != '\0') {
      if (!wii_di_init(&di, disc_path)) {
         fprintf(stderr, "disc: cannot open %s\n", disc_path);
         free(file_data);
         free(mem1);
         return 2;
      }
      load_disc_keys(&di);
      wii_ios_attach_di(&ios, &di);
      printf("disc: %s (%llu bytes)\n", disc_path,
             (unsigned long long) di.disc.size);
   } else {
      printf("disc: none\n");
   }

   /* One virtual Wii Remote in slot 0, reachable for pairing. */
   wii_bt_remote bt_remote;
   wii_bt_remote_init(&bt_remote, 0);
   wii_bt_attach_remote(&bt, &bt_remote);
   wii_bt_remote_set_enabled(&bt_remote, true);
   /* Static: wii_nand holds open-file and attribute tables. */
   static nand_setup nand;
   if (!nand_setup_open(&nand)) {
      wii_di_close(&di);
      free(file_data);
      free(mem1);
      return 2;
   }
   if (nand.enabled) {
      wii_ios_attach_nand(&ios, &nand.nand);
      /* The virtual remote is paired with this console, as after a sync. */
      const int32_t registered = wii_nand_register_remote(&nand.nand, bt_remote.slot,
                                                          bt_remote.bdaddr);
      if (registered != WII_FS_OK) {
         fprintf(stderr, "nand: could not register the remote (%d)\n", (int) registered);
      }
   }
   uint64_t title_id = 0;
   if (guest_title_id(argv[1], &title_id)) {
      wii_ios_set_title(&ios, title_id);
      printf("title: %08X-%08X\n", (unsigned) (title_id >> 32), (unsigned) title_id);
   }
   uint32_t ios_number = 0;
   uint16_t ios_revision = 0;
   if (wii_ios_title_ios(&ios, &ios_number, &ios_revision) &&
       wii_boot_set_ios(&memory, ios_number, ios_revision)) {
      printf("ios: %u revision %u\n", (unsigned) ios_number, (unsigned) ios_revision);
   }
   const char *wpad_buttons = getenv("WII_WPAD_BUTTONS");
   if (wpad_buttons) {
      const unsigned long buttons = strtoul(wpad_buttons, NULL, 16);
      const unsigned long slot = getenv("WII_WPAD_SLOT")
         ? strtoul(getenv("WII_WPAD_SLOT"), NULL, 10) : 0;
      if (slot < WII_WPAD_MAX_SLOTS &&
          wii_wpad_set_connected(&wpad, (unsigned) slot, true)) {
         wii_wpad_set_buttons(&wpad, (unsigned) slot, (uint32_t) buttons);
      }
   }
   /* WII_WPAD_PRESS=<mask>@<instructions>[,...] changes slot 0's (or
    * WII_WPAD_SLOT's) buttons part-way through the run, as a press and a
    * release. The slot is connected from the start. */
   static wii_wpad_schedule press_schedule;
   unsigned press_slot = getenv("WII_WPAD_SLOT")
      ? (unsigned) strtoul(getenv("WII_WPAD_SLOT"), NULL, 10) : 0;
   const char *press_env = getenv("WII_WPAD_PRESS");
   if (press_env) {
      if (!wii_wpad_schedule_parse(&press_schedule, press_env) ||
          !wii_wpad_set_connected(&wpad, press_slot, true)) {
         fprintf(stderr, "bad WII_WPAD_PRESS or WII_WPAD_SLOT\n");
         return 2;
      }
   }
   const char *wpad_accel = getenv("WII_WPAD_ACCEL");
   if (wpad_accel) {
      int x = 0;
      int y = 0;
      int z = 0;
      const unsigned slot = getenv("WII_WPAD_SLOT")
         ? (unsigned) strtoul(getenv("WII_WPAD_SLOT"), NULL, 10) : 0;
      if (slot < WII_WPAD_MAX_SLOTS &&
          sscanf(wpad_accel, "%d,%d,%d", &x, &y, &z) == 3) {
         wii_wpad_set_accel(&wpad, slot, (int16_t) x, (int16_t) y, (int16_t) z);
      }
   }
   /* WII_WPAD_POINTER=<x>,<y>: where the remote points, 0 to 1 across and
    * down the screen. */
   const char *wpad_pointer = getenv("WII_WPAD_POINTER");
   if (wpad_pointer) {
      float x = 0.0f;
      float y = 0.0f;
      if (sscanf(wpad_pointer, "%f,%f", &x, &y) != 2 ||
          !wii_wpad_set_pointer(&wpad, press_slot, true, x, y)) {
         fprintf(stderr, "bad WII_WPAD_POINTER, or slot %u is not connected\n", press_slot);
         return 2;
      }
   }
   /* WII_WPAD_NUNCHUK=<x>,<y>[,<buttons>[,<instructions>]]: plug in a
    * Nunchuk with its stick there (-1 to 1, right and up) and C and Z held
    * (1 Z, 2 C); at rest until that many instructions have run. */
   const char *wpad_nunchuk = getenv("WII_WPAD_NUNCHUK");
   wii_wpad_nunchuk nunchuk = {0, {0, 0}, {0, 0, WII_WPAD_NUNCHUK_ACCEL_1G}};
   unsigned long long nunchuk_at = 0;
   bool nunchuk_due = false;
   if (wpad_nunchuk) {
      float x = 0.0f;
      float y = 0.0f;
      unsigned buttons = 0;
      if (sscanf(wpad_nunchuk, "%f,%f,%u,%llu", &x, &y, &buttons, &nunchuk_at) < 2 ||
          !(x >= -1.0f && x <= 1.0f && y >= -1.0f && y <= 1.0f) ||
          !wii_wpad_set_nunchuk(&wpad, press_slot, &nunchuk)) {
         fprintf(stderr, "bad WII_WPAD_NUNCHUK, or slot %u is not connected\n", press_slot);
         return 2;
      }
      nunchuk.buttons = buttons;
      nunchuk.stick[0] = (int8_t) (x * WII_WPAD_STICK_MAX);
      nunchuk.stick[1] = (int8_t) (y * WII_WPAD_STICK_MAX);
      nunchuk_due = true;
   }

#ifdef WII_HAVE_GXTOGX2
   /* The GX device: pipe capture, decode, PE interrupts and frames. */
   static uint8_t gx_capture_bytes[256 * 1024];
   static gx_frame gx_frames[2];
   static wii_gpu gpu;
   wii_gpu_init(&gpu, &memory, &irq, gx_capture_bytes, sizeof(gx_capture_bytes), gx_frames);
   wii_ios_attach_broadway(&ios, wii_gpu_mmio, &gpu);
   wii_gpu_attach_pipe(&gpu);
   const char *texture_mode = getenv("WII_GX_TEXTURES");
   s_textures.enabled = texture_mode != NULL;
   if (texture_mode && strcmp(texture_mode, "full") == 0) {
      gx_frame_builder_set_writes(&gpu.builder, NULL, NULL);
   }
#endif

   wii_image_info info;
   memset(&info, 0, sizeof(info));
   char error[128] = { 0 };
   const bool is_elf = file_data && file_size >= 4 && memcmp(file_data, "\x7f" "ELF", 4) == 0;
   const bool loaded = from_disc
      ? start_disc(&ios, &di, &memory, &info.entry)
      : is_elf
      ? wii_load_elf(&memory, file_data, file_size, &info, error, sizeof(error))
      : wii_load_dol(&memory, file_data, file_size, &info, error, sizeof(error));

   if (!loaded) {
      if (!from_disc) {
         fprintf(stderr, "load failed: %s\n", error);
      }
      free(file_data);
      free(mem1);
      return 1;
   }

   if (!from_disc) {
      printf("loaded %s: entry 0x%08X text 0x%08X..0x%08X\n",
             is_elf ? "ELF" : "DOL", info.entry, info.text_min, info.text_max);
   }

   /* WII_ARGV passes a command line, arguments separated by spaces, the way
    * the Homebrew Channel does: argv[0] is usually sd:/apps/<name>/boot.dol. */
   const char *argv_text = getenv("WII_ARGV");
   if (argv_text && argv_text[0] != '\0') {
      static char argv_copy[1024];
      const char *guest_args[32];
      unsigned guest_argc = 0;
      snprintf(argv_copy, sizeof(argv_copy), "%s", argv_text);
      for (char *token = strtok(argv_copy, " "); token && guest_argc < 32;
           token = strtok(NULL, " ")) {
         guest_args[guest_argc++] = token;
      }
      if (guest_argc > 0 && wii_image_set_argv(&memory, &info, guest_args, guest_argc)) {
         printf("argv: %u arguments\n", guest_argc);
      } else {
         printf("argv: not passed (the program has no _arg record)\n");
      }
   }

   wii_cpu cpu;
   wii_cpu_init(&cpu, &memory, info.entry);
   const char *ipc_trace = getenv("WII_IPC_TRACE");
   s_trace_cpu = ipc_trace && ipc_trace[0] == '2' ? &cpu : NULL;
   wii_bt_set_timebase(&bt, &cpu.tb);
   wii_cpu_set_guest_mode(&cpu, true);
   /* By default only an exit sc ends the run (r0 = WII_SC_EXIT_MARKER, or no
    * guest handler at 0xC00), as the test programs end; every other sc goes
    * to the guest, which libogc and the SDK use to sync the hardware.
    * WII_SC_HALT=0 delivers every sc, WII_SC_HALT=1 halts at any sc. */
   const char *sc_halt = getenv("WII_SC_HALT");
   if (sc_halt && strcmp(sc_halt, "0") == 0) {
      wii_cpu_set_sc_halt(&cpu, false);
   } else if (sc_halt && strcmp(sc_halt, "1") == 0) {
      wii_cpu_set_sc_halt(&cpu, true);
   } else {
      wii_cpu_set_sc_exit(&cpu);
   }
   wii_cpu_attach_irq(&cpu, &irq);
   /* The GX fields exist only when gxToGx2 is built in (WII_HAVE_GXTOGX2). */
   ios_tick_ctx tick_ctx = { 0 };
   tick_ctx.ios = &ios;
   tick_ctx.cpu = &cpu;
   tick_ctx.gated = getenv("WII_RECOMP_SIM") != NULL;
   static tick_check check;
   if (tick_ctx.gated && getenv("WII_TICK_CHECK") != NULL) {
      tick_ctx.check = &check;
   }
#ifdef WII_HAVE_GXTOGX2
   tick_ctx.gpu = &gpu;
#endif
   wii_cpu_set_tick(&cpu, ios_tick, &tick_ctx);
   static wii_vi vi;
   wii_vi_init(&vi, &irq, &cpu.tb);
   wii_ios_attach_vi(&ios, &vi);
   wii_ios_attach_timebase(&ios, &cpu.tb);
   wii_dsp_attach(&dsp, &irq, &cpu.tb);
   wii_ai ai;
   wii_ai_init(&ai, &cpu.tb);
   wii_ios_attach_ai(&ios, &ai);
   wii_dsp_attach_ai(&dsp, &ai.control);
   /* WII_AUDIO_DUMP=<file.wav> records what the audio DMA plays. */
   static audio_dump dump;
   const char *audio_path = getenv("WII_AUDIO_DUMP");
   if (audio_path && audio_dump_open(&dump, audio_path, &memory)) {
      wii_dsp_set_audio_sink(&dsp, audio_dump_block, &dump);
   }
   /* WII_IDLE_SKIP=1 skips the time the guest spends in `b .` waiting for
    * the next retrace or IOS reply (wii_cpu_set_idle). Off by default, so
    * instruction counts in the fixtures' notes stay comparable. */
   const bool idle_skip = getenv("WII_IDLE_SKIP") != NULL;
   if (idle_skip) {
      wii_cpu_set_idle(&cpu, wii_ios_next_event, &ios);
   }
#ifdef WII_HAVE_GXTOGX2
   /* WII_GX_THREAD=1 decodes GX on a second thread (ADR 0016); =lockstep
    * also waits for it at every tick, which must match a run without it. */
   static gx_thread gx_worker;
   const char *gx_thread_env = getenv("WII_GX_THREAD");
   bool use_gx_thread = false;
   if (gx_thread_env && strcmp(gx_thread_env, "0") != 0) {
      use_gx_thread = gx_thread_start(&gx_worker, &gpu, sizeof(gx_worker.ring));
      if (!use_gx_thread) {
         fprintf(stderr, "WII_GX_THREAD: cannot start the thread\n");
         return 2;
      }
      tick_ctx.gx_lockstep = strcmp(gx_thread_env, "lockstep") == 0;
      if (idle_skip) {
         wii_cpu_set_idle(&cpu, gx_idle, &tick_ctx);
      }
   }
#endif

   /* WII_TRACE=<n> keeps the last n program counters before the halt. */
   uint32_t trace_size = 0;
   uint32_t trace_count = 0;
   static uint32_t trace_pcs[4096];
   const char *trace_env = getenv("WII_TRACE");
   if (trace_env) {
      trace_size = (uint32_t)strtoul(trace_env, NULL, 10);
      if (trace_size == 0 || trace_size > 4096) {
         trace_size = 64;
      }
   }

   static recomp_estimate recomp_est;
   const bool recomp_stats = getenv("WII_RECOMP_STATS") != NULL;
   /* WII_RECOMP_SIM=1 runs the guest through emitted blocks, executed by a
    * second interpreter acting as the Wii U host (cpu/tools/recomp_sim.h). */
   static recomp_sim sim;
   const bool use_sim = getenv("WII_RECOMP_SIM") != NULL;
   if (use_sim && !recomp_sim_init(&sim, &cpu)) {
      fprintf(stderr, "recomp sim: out of memory\n");
      return 2;
   }

   wii_halt_reason reason = WII_HALT_NONE;
   for (uint64_t step = 0; reason == WII_HALT_NONE; step++) {
      /* The simulator runs a whole chain per step, so it counts
       * instructions instead of steps. */
      if ((use_sim ? cpu.instructions : step) >= max_steps) {
         reason = WII_HALT_STEP_LIMIT;
         break;
      }
      if (nunchuk_due && (use_sim ? cpu.instructions : step) >= nunchuk_at) {
         wii_wpad_set_nunchuk(&wpad, press_slot, &nunchuk);
         wii_ios_tick_touch(&ios);
         nunchuk_due = false;
      }
      if (press_schedule.next < press_schedule.count) {
         const uint64_t now = use_sim ? cpu.instructions : step;
         if (wii_wpad_schedule_apply(&press_schedule, &wpad, press_slot, now)) {
            wii_ios_tick_touch(&ios);
            printf("wpad: slot %u buttons now %04X at %llu\n", press_slot,
                   (unsigned) wpad.slots[press_slot].buttons, (unsigned long long) now);
         }
      }
      /* WII_TRACE_IGNORE=<lo>,<hi> leaves an address range out of the trace,
       * such as a dispatcher the guest re-enters constantly. */
      static uint32_t ignore_lo;
      static uint32_t ignore_hi;
      static bool ignore_ready;
      if (!ignore_ready) {
         const char *ignore_env = getenv("WII_TRACE_IGNORE");
         ignore_ready = true;
         if (ignore_env && sscanf(ignore_env, "%x,%x", &ignore_lo, &ignore_hi) == 2) {
            ignore_hi = ignore_hi < ignore_lo ? ignore_lo : ignore_hi;
         } else {
            ignore_lo = ignore_hi + 1;
         }
      }
      /* WII_TRACE_CALLS=<addr> prints the caller's link register on entry. */
      static uint32_t call_site;
      static bool call_ready;
      if (!call_ready) {
         const char *call_env = getenv("WII_TRACE_CALLS");
         call_ready = true;
         call_site = call_env ? (uint32_t)strtoul(call_env, NULL, 16) : 0;
      }
      if (call_site != 0 && cpu.pc == call_site) {
         printf("call %08X from lr=%08X r1=%08X\n", cpu.pc, cpu.lr, cpu.gpr[1]);
      }
      /* WII_BREAK=<addr>[,<hit>] stops before the hit-th (default first)
       * execution of addr and reports the exception state and every GPR, e.g.
       * on entry to a guest panic handler. */
      static uint32_t break_pc;
      static unsigned long break_hits = 1;
      static bool break_ready;
      if (!break_ready) {
         const char *break_env = getenv("WII_BREAK");
         break_ready = true;
         if (break_env) {
            unsigned long pc = 0;
            if (sscanf(break_env, "%lx,%lu", &pc, &break_hits) >= 1) {
               break_pc = (uint32_t)pc;
               break_hits = break_hits ? break_hits : 1;
            }
         }
      }
      if (break_pc != 0 && cpu.pc == break_pc && --break_hits == 0) {
         printf("break %08X: srr0=%08X srr1=%08X dar=%08X dsisr=%08X lr=%08X\n",
                cpu.pc, cpu.srr0, cpu.srr1, cpu.dar, cpu.dsisr, cpu.lr);
         for (unsigned i = 0; i < 32; i++) {
            printf("r%-2u=%08X%s", i, cpu.gpr[i], (i % 8 == 7) ? "\n" : " ");
         }
         for (unsigned i = 0; i < 32; i++) {
            printf("f%-2u=%-13g%s", i, cpu.fpr[i], (i % 8 == 7) ? "\n" : " ");
         }
         printf("cr=%08X fpscr=%08X\n", cpu.cr, cpu.fpscr);
         print_callers(&cpu);
         break;
      }
      if (trace_size != 0 && !(cpu.pc >= ignore_lo && cpu.pc <= ignore_hi)) {
         trace_pcs[trace_count++ % trace_size] = cpu.pc;
      }
      /* WII_WATCH_GPR=<n> reports every step that changes GPR n, such as a
       * clobbered small-data anchor (r2/r13). */
      static int watch_gpr = -1;
      static bool watch_gpr_ready;
      if (!watch_gpr_ready) {
         const char *gpr_env = getenv("WII_WATCH_GPR");
         watch_gpr_ready = true;
         if (gpr_env) {
            const unsigned long n = strtoul(gpr_env, NULL, 10);
            watch_gpr = n < 32 ? (int)n : -1;
         }
      }
      const uint32_t watch_pc = cpu.pc;
      const uint32_t watch_before = watch_gpr >= 0 ? cpu.gpr[watch_gpr] : 0;
      const uint64_t executed_before = cpu.instructions;
      if (use_sim) {
         if (!recomp_sim_step(&sim)) {
            break;
         }
      } else {
         wii_cpu_step(&cpu);
      }
      if (recomp_stats && cpu.instructions != executed_before) {
         recomp_estimate_count(&recomp_est, cpu.last_instruction);
      }
      if (watch_gpr >= 0 && cpu.gpr[watch_gpr] != watch_before) {
         printf("gpr r%d: 0x%08X -> 0x%08X at pc 0x%08X (next 0x%08X)\n",
                watch_gpr, watch_before, cpu.gpr[watch_gpr], watch_pc, cpu.pc);
      }
      reason = cpu.halt;
   }

#ifdef WII_HAVE_GXTOGX2
   if (use_gx_thread) {
      gx_thread_stop(&gx_worker);
      printf("gx thread bytes=%llu room_waits=%u sync_waits=%u\n",
             (unsigned long long) gpu.worker.bytes, gpu.worker.room_waits,
             gpu.worker.sync_waits);
   }
#endif
   if (recomp_stats) {
      recomp_estimate_print(&recomp_est);
   }
   if (use_sim) {
      recomp_sim_print(&sim);
      printf("recomp tick: checks=%llu runs=%llu\n", (unsigned long long) ios.tick_checks,
             (unsigned long long) ios.tick_runs);
      if (tick_ctx.check) {
         printf("tick check: skips=%llu failures=%llu\n",
                (unsigned long long) check.skips, (unsigned long long) check.failures);
      }
      recomp_sim_free(&sim);
   }
   {
      /* The VI state, and WII_XFB_DUMP=<file.ppm> writes the picture it is
       * scanning out (converted to RGB) at the halt. */
      wii_vi_picture picture;
      const bool have_picture = wii_vi_picture_get(&vi, &picture);
      if (idle_skip) {
         printf("idle: skips=%llu ticks=%llu\n", (unsigned long long) cpu.idle_skips,
                (unsigned long long) cpu.idle_ticks);
      }
      printf("vi: interrupts=%u frames=%u picture=%s",
             vi.interrupts, vi.frames, have_picture ? "yes" : "none");
      if (have_picture) {
         printf(" %ux%u%s top=0x%08X bottom=0x%08X stride=%u",
                picture.width, picture.height,
                picture.interlaced ? "i" : "p", picture.top, picture.bottom,
                picture.stride);
#ifdef WII_HAVE_GXTOGX2
         /* What a Wii U shows while no new frame comes. */
         printf(" shows=%s", wii_gpu_owns_xfb(&gpu, picture.top) ? "gx" : "xfb");
#endif
      }
      printf("\n");
      printf("dsp: crc=%08X lists=%u voices=%u outputs=%u unknown=%u peak=%u\n",
             dsp.ucode_crc, dsp.ax.lists, dsp.ax.voices, dsp.ax.outputs,
             dsp.ax.unknown_commands, dsp.ax.peak);
      printf("dsp: running=%u mixed=%u input_peak=%u nonzero=%u addr=%08X fmt=%04X\n",
             dsp.ax.running_voices, dsp.ax.mixed_voices, dsp.ax.input_peak,
             dsp.ax.nonzero_inputs, dsp.ax.sample_address,
             dsp.ax.sample_format_seen);
      if (dsp.mixer.kind != WII_DSP_MIXER_NONE) {
         printf("dsp: mixer=%s voices=%u outputs=%u unknown=%u peak=%u\n",
                dsp.mixer.kind == WII_DSP_MIXER_ASND ? "asnd" : "aesnd", dsp.mixer.voices,
                dsp.mixer.outputs, dsp.mixer.unknown, dsp.mixer.peak);
      }
      audio_dump_close(&dump);
      const char *xfb_path = getenv("WII_XFB_DUMP");
      if (xfb_path && have_picture) {
         uint8_t *rgba = malloc((size_t) picture.width * picture.height * 4u);
         FILE *out = rgba ? fopen(xfb_path, "wb") : NULL;
         if (out) {
            wii_vi_convert(&memory, &picture, rgba, (size_t) picture.width * 4u);
            fprintf(out, "P6\n%u %u\n255\n", picture.width, picture.height);
            for (size_t i = 0; i < (size_t) picture.width * picture.height; i++) {
               fwrite(rgba + i * 4u, 1, 3, out);
            }
            fclose(out);
            printf("vi: wrote %s\n", xfb_path);
         } else {
            fprintf(stderr, "vi: cannot write %s\n", xfb_path);
         }
         free(rgba);
      }
   }
   printf("halt: %s after %llu instructions, pc 0x%08X\n",
          wii_halt_reason_name(reason), (unsigned long long) cpu.instructions,
          cpu.pc);

   for (unsigned i = 3; i <= 10; i++) {
      printf("r%u = 0x%08X%s", i, cpu.gpr[i], (i % 4 == 2) ? "\n" : "  ");
   }
   printf("lr = 0x%08X ctr = 0x%08X cr = 0x%08X\n",
          cpu.lr, cpu.ctr, cpu.cr);
   printf("unsupported instructions=%u last pc 0x%08X instruction 0x%08X\n",
          cpu.unsupported_count, cpu.last_unsupported_pc,
          cpu.last_unsupported_instruction);
   printf("exceptions = %u first pc 0x%08X vector 0x%08X\n",
          cpu.exception_count, cpu.first_exception_pc,
          cpu.first_exception_vector);
   for (uint32_t i = 0; i < trace_count && i < trace_size; i++) {
      if (i % 8 == 0) {
         printf("trace:");
      }
      printf(" %08X", trace_pcs[(trace_count + i) % trace_size]);
      if (i % 8 == 7) {
         printf("\n");
      }
   }
   printf("dar=0x%08X dsisr=0x%08X\n", cpu.dar, cpu.dsisr);
   printf("ipc msg=%08X ctrl=%08X arm=%08X irq=%08X/%08X msr=%08X\n",
          ios.ppcmsg, ios.ppcctrl, ios.armmsg, irq.flags, irq.mask, cpu.msr);
   printf("ios requests=%u last=%s\n", ios.request_count, ios.last_path);
   printf("irq raise=%u clear=%u\n", irq.raise_count, irq.clear_count);
#ifdef WII_HAVE_GXTOGX2
   printf("gx pipe writes=%u pending=%u bytes lost=%u bytes\n",
          gpu.capture.write_count, gpu.capture.length, wii_gpu_lost_bytes(&gpu));
   printf("gx fifo recorded=%u read_back=%u bytes\n", gpu.fifo.recorded, gpu.fifo.read_back);
   if (getenv("WII_GX_DUMP")) {
      /* Bytes still undecoded at the halt; the rest went through the tick. */
      for (unsigned i = 0; i < gpu.capture.length; i++) {
         printf("%02X%s", gx_capture_bytes[i], i % 16 == 15 ? "\n" : " ");
      }
      printf("\n");
   }
   const gx_fifo_status gx_status = wii_gpu_service(&gpu);
   const gx_trace *gx_counts = &gpu.counts;
   printf("gx decode status=%d cp=%u xf=%u indexed=%u bp=%u primitives=%u lists=%u "
          "misc=%u unknown=%u vertices=%u draw_done=%u\n",
          (int) gx_status, gx_counts->cp, gx_counts->xf, gx_counts->indexed,
          gx_counts->bp, gx_counts->primitives, gx_counts->lists, gx_counts->misc,
          gx_counts->unknown, gx_counts->vertices, gx_counts->draw_done);

   /* The last completed frame, or the draws since the last boundary if the
    * program never completed one. */
   const gx_frame *frame = wii_gpu_last_frame(&gpu);
   const bool frame_completed = frame != NULL;
   if (!frame) {
      frame = wii_gpu_pending_frame(&gpu);
   }
   printf("gx frame completed=%u %s draws=%u vertices=%u dropped=%u flags=0x%X "
          "lists_missing=%u\n",
          gpu.frames_completed, frame_completed ? "last" : "pending",
          frame->draw_count, frame->vertex_count, frame->dropped_draws, frame->flags,
          gpu.lists_missing);
   printf("gx draws limit=%u peak=%u general_vertices=%llu\n", gpu.builder.draw_limit,
          gpu.builder.peak_draws, (unsigned long long) gpu.builder.general_vertices);
   for (uint32_t i = 0; i < frame->vertex_count && i < 3; i++) {
      const gx_frame_vertex *v = &frame->vertices[i];
      printf("gx frame v%u clip=(%.3f,%.3f,%.3f,%.3f) rgba=%u,%u,%u,%u", i,
             v->position[0], v->position[1], v->position[2], v->position[3],
             v->color[0], v->color[1], v->color[2], v->color[3]);
      uint32_t sets = 0;
      const float *coords = gx_frame_vertex_texcoords(frame, i, &sets);
      for (uint32_t t = 0; t < sets; t++) {
         printf(" tex%u=(%.3f,%.3f,%.3f)", t, coords[t * 3u], coords[t * 3u + 1u],
                coords[t * 3u + 2u]);
      }
      printf(" rgba1=%u,%u,%u,%u\n", v->color1[0], v->color1[1], v->color1[2],
             v->color1[3]);
   }
   print_gx_fill(frame);
   print_gx_draws(frame, &gpu.builder);
   printf("gx copies=%u dropped=%u\n", frame->copy_count, frame->dropped_copies);
   for (uint32_t i = 0; i < frame->copy_count; i++) {
      const gx_efb_copy *copy = &frame->copies[i];
      printf("gx copy %u draw=%u src=%u,%u %ux%u dest=0x%08X stride=%u fmt=%u xfb=%u "
             "clear=%u half=%u intensity=%u depth=%u made=%u\n",
             i, copy->draw_index, copy->src_x, copy->src_y, copy->width, copy->height,
             copy->dest_address, copy->dest_stride, copy->pixel_format, copy->to_xfb,
             copy->clear, copy->half_scale, copy->intensity_fmt && copy->auto_conv,
             gx_efb_copy_is_depth(copy), !copy->to_xfb && gx_efb_copy_supported(copy));
   }
   if (s_textures.enabled) {
      printf("gx textures frames=%u images=%llu most=%u decoded=%llu compared=%llu kb=%llu "
             "failed=%llu dropped=%llu ms=%llu\n",
             s_textures.frames, (unsigned long long) s_textures.images, s_textures.most,
             (unsigned long long) s_textures.decoded,
             (unsigned long long) s_textures.compared,
             (unsigned long long) (s_textures.bytes / 1024u),
             (unsigned long long) s_textures.failed, (unsigned long long) s_textures.dropped,
             (unsigned long long) (s_textures.ns / 1000000u));
   }
   printf("gx tlut loads=%u copied=%u failed=%u\n", gpu.builder.bp.tlut_loads,
          gpu.builder.tlut_copies, gpu.builder.tlut_failures);
   const char *packet_path = getenv("WII_GX_PACKET");
   if (packet_path) {
      static uint8_t packet_bytes[GX_PACKET_HEADER_SIZE +
                                  GX_FRAME_MAX_DRAWS * GX_PACKET_DRAW_SIZE +
                                  GX_FRAME_MAX_STATES * GX_PACKET_STATE_SIZE +
                                  GX_FRAME_MAX_VERTICES *
                                     (GX_PACKET_VERTEX_SIZE +
                                      GX_FRAME_TEXCOORDS * GX_PACKET_TEXCOORD_SIZE)];
      size_t packet_size = 0;
      FILE *packet_file = NULL;
      if (!gx_frame_serialize(frame, packet_bytes, sizeof(packet_bytes), &packet_size)) {
         fprintf(stderr, "failed to serialize GX frame\n");
      } else if (!(packet_file = fopen(packet_path, "wb")) ||
                 fwrite(packet_bytes, 1, packet_size, packet_file) != packet_size) {
         fprintf(stderr, "failed to write GX frame\n");
      } else {
         printf("gx frame written to %s (%zu bytes)\n", packet_path, packet_size);
      }
      if (packet_file) {
         fclose(packet_file);
      }
   }

   const char *gx_trace_path = getenv("WII_GX_TRACE");
   if (gx_trace_path) {
      /* The file holds the bytes the decoder could not account for, if any. */
      FILE *trace = fopen(gx_trace_path, "wb");
      if (trace) {
         fwrite(gx_capture_bytes, 1, gpu.capture.length, trace);
         fclose(trace);
      }
   }
#endif
   printf("cpu in_irq=%d ios replies=%u overflow=%u ack=%u irq_active=%d\n",
          cpu.in_irq, ios.reply_count, ios.reply_overflow, ios.ack_pending,
          ios.irq_active);
   printf("bt fd=%d commands=%u last=0x%04X unknown=%u last_unknown=0x%04X "
          "events_queued=%u dropped=%u acl_out=%u scan=0x%02X name=\"%s\" "
          "pending_reads=%u/%u\n",
          ios.bt_fd, bt.command_count, bt.last_opcode, bt.unknown_commands,
          bt.last_unknown_opcode, bt.events.count, bt.events.dropped,
          bt.acl_out_count, bt.scan_enable, bt.local_name,
          ios.bt_event_reads.count, ios.bt_acl_reads.count);
   if (bt.remote) {
      printf("bt remote: connected=%d handle=%u report_mode=0x%02X reports=%u channels=%d/%d\n",
             bt.remote->connected, bt.remote->handle, bt.remote->report_mode,
             bt.remote->reports_sent, (int) bt.remote->channels[0].state,
             (int) bt.remote->channels[1].state);
   }

   if (argc == 4) {
      for (unsigned i = 0; i < 16; i++) {
         uint32_t word = 0;
         const uint32_t address = (uint32_t) dump_address + i * 4u;
         if (wii_mem_read(&memory, address, 4, &word)) {
            printf("mem[0x%08X] = 0x%08X\n", address, word);
         } else {
            printf("mem[0x%08X] = <fault>\n", address);
         }
      }
   }

   if (sd && sd_root) {
      wii_sd_sync_stats stats;
      if (have_rules) {
         wii_sd_set_change_fn(sd, print_sd_change, NULL);
      }
      const bool synced = wii_sd_sync(sd, &stats);
      printf("sd: %s written=%u dirs=%u removed=%u failures=%u rejected=%u kept=%u\n",
             synced ? "synced" : "sync failed", stats.files_written, stats.dirs_created,
             stats.removed, stats.failures, stats.rejected, stats.kept);
   }
   wii_sd_close(sd);
   wii_di_close(&di);
   wii_net_shutdown(&net);
   nand_setup_close(&nand);
   const int result = reason == WII_HALT_SC ? 0 : 1;
   free(file_data);
   free(mem1);
   return result;
}
