/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/shader_blob.h"

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/cache.h>
#include <gx2/enum.h>

#define BLOB_MAGIC 0x54585053u /* 'TXPS' */
#define MAX_NAME 255u
#define MAX_ENTRIES 4096u

/* Header: magic, version, regs, mode, program size, five counts. */
#define HEADER_SIZE (8u + sizeof(((GX2PixelShader *) 0)->regs) + 4u + 4u + 5u * 4u)

static size_t
align4(size_t n)
{
   return (n + 3u) & ~(size_t) 3u;
}

static size_t
name_size(const char *name)
{
   const size_t length = name ? strlen(name) : 0;
   return align4(2u + (length > MAX_NAME ? MAX_NAME : length));
}

size_t
vm_shader_blob_size(const GX2PixelShader *s)
{
   if (!s) {
      return 0;
   }
   size_t size = HEADER_SIZE + align4(s->size);
   for (uint32_t i = 0; i < s->uniformBlockCount; i++) {
      size += 8u + name_size(s->uniformBlocks[i].name);
   }
   for (uint32_t i = 0; i < s->uniformVarCount; i++) {
      size += 16u + name_size(s->uniformVars[i].name);
   }
   size += (size_t) s->initialValueCount * 20u;
   size += (size_t) s->loopVarCount * 8u;
   for (uint32_t i = 0; i < s->samplerVarCount; i++) {
      size += 8u + name_size(s->samplerVars[i].name);
   }
   return size;
}

typedef struct writer
{
   uint8_t *out;
   size_t used;
} writer;

static void
put32(writer *w, uint32_t value)
{
   memcpy(w->out + w->used, &value, 4); /* native big-endian */
   w->used += 4;
}

static void
put_bytes(writer *w, const void *bytes, size_t size)
{
   memcpy(w->out + w->used, bytes, size);
   memset(w->out + w->used + size, 0, align4(size) - size);
   w->used += align4(size);
}

static void
put_name(writer *w, const char *name)
{
   size_t length = name ? strlen(name) : 0;
   if (length > MAX_NAME) {
      length = MAX_NAME;
   }
   const uint16_t n = (uint16_t) length;
   memcpy(w->out + w->used, &n, 2);
   if (length) {
      memcpy(w->out + w->used + 2, name, length);
   }
   memset(w->out + w->used + 2 + length, 0, align4(2u + length) - 2u - length);
   w->used += align4(2u + length);
}

bool
vm_shader_blob_write(const GX2PixelShader *s, uint8_t *out, size_t capacity, size_t *written)
{
   if (!s || !out || !written || (s->size && !s->program)) {
      return false;
   }
   const size_t size = vm_shader_blob_size(s);
   if (capacity < size) {
      return false;
   }
   writer w = { out, 0 };
   put32(&w, BLOB_MAGIC);
   put32(&w, VM_SHADER_BLOB_VERSION);
   put_bytes(&w, &s->regs, sizeof(s->regs));
   put32(&w, (uint32_t) s->mode);
   put32(&w, s->size);
   put32(&w, s->uniformBlockCount);
   put32(&w, s->uniformVarCount);
   put32(&w, s->initialValueCount);
   put32(&w, s->loopVarCount);
   put32(&w, s->samplerVarCount);
   put_bytes(&w, s->program, s->size);
   for (uint32_t i = 0; i < s->uniformBlockCount; i++) {
      put32(&w, s->uniformBlocks[i].offset);
      put32(&w, s->uniformBlocks[i].size);
      put_name(&w, s->uniformBlocks[i].name);
   }
   for (uint32_t i = 0; i < s->uniformVarCount; i++) {
      const GX2UniformVar *v = &s->uniformVars[i];
      put32(&w, (uint32_t) v->type);
      put32(&w, v->count);
      put32(&w, v->offset);
      put32(&w, (uint32_t) v->block);
      put_name(&w, v->name);
   }
   for (uint32_t i = 0; i < s->initialValueCount; i++) {
      put_bytes(&w, s->initialValues[i].value, sizeof(s->initialValues[i].value));
      put32(&w, s->initialValues[i].offset);
   }
   for (uint32_t i = 0; i < s->loopVarCount; i++) {
      put32(&w, s->loopVars[i].offset);
      put32(&w, s->loopVars[i].value);
   }
   for (uint32_t i = 0; i < s->samplerVarCount; i++) {
      put32(&w, (uint32_t) s->samplerVars[i].type);
      put32(&w, s->samplerVars[i].location);
      put_name(&w, s->samplerVars[i].name);
   }
   *written = w.used;
   return w.used == size;
}

typedef struct reader
{
   const uint8_t *in;
   size_t size;
   size_t used;
   bool bad;
} reader;

static uint32_t
get32(reader *r)
{
   uint32_t value = 0;
   if (r->bad || r->size - r->used < 4) {
      r->bad = true;
      return 0;
   }
   memcpy(&value, r->in + r->used, 4);
   r->used += 4;
   return value;
}

static const uint8_t *
get_bytes(reader *r, size_t size)
{
   if (r->bad || r->size - r->used < align4(size)) {
      r->bad = true;
      return NULL;
   }
   const uint8_t *p = r->in + r->used;
   r->used += align4(size);
   return p;
}

/* A name: returns its bytes and length; the caller copies it. */
static const char *
get_name(reader *r, uint16_t *length)
{
   if (r->bad || r->size - r->used < 2) {
      r->bad = true;
      return NULL;
   }
   memcpy(length, r->in + r->used, 2);
   if (*length > MAX_NAME || r->size - r->used < align4(2u + *length)) {
      r->bad = true;
      return NULL;
   }
   const char *name = (const char *) r->in + r->used + 2;
   r->used += align4(2u + *length);
   return name;
}

/* Bump allocation inside the shader's single block. */
typedef struct arena
{
   uint8_t *base;
   size_t used;
} arena;

static void *
take(arena *a, size_t size)
{
   void *p = a->base + a->used;
   a->used += align4(size);
   return p;
}

static char *
copy_name(arena *a, const char *name, uint16_t length)
{
   char *copy = take(a, length + 1u);
   memcpy(copy, name, length);
   copy[length] = '\0';
   return copy;
}

GX2PixelShader *
vm_shader_blob_read(const uint8_t *blob, size_t size)
{
   if (!blob) {
      return NULL;
   }
   reader r = { blob, size, 0, false };
   if (get32(&r) != BLOB_MAGIC || get32(&r) != VM_SHADER_BLOB_VERSION) {
      return NULL;
   }
   GX2PixelShader header;
   memset(&header, 0, sizeof(header));
   const uint8_t *regs = get_bytes(&r, sizeof(header.regs));
   if (regs) {
      memcpy(&header.regs, regs, sizeof(header.regs));
   }
   header.mode = (GX2ShaderMode) get32(&r);
   header.size = get32(&r);
   header.uniformBlockCount = get32(&r);
   header.uniformVarCount = get32(&r);
   header.initialValueCount = get32(&r);
   header.loopVarCount = get32(&r);
   header.samplerVarCount = get32(&r);
   const uint8_t *program = get_bytes(&r, header.size);
   if (r.bad || header.size == 0 || header.uniformBlockCount > MAX_ENTRIES ||
       header.uniformVarCount > MAX_ENTRIES || header.initialValueCount > MAX_ENTRIES ||
       header.loopVarCount > MAX_ENTRIES || header.samplerVarCount > MAX_ENTRIES) {
      return NULL;
   }

   /* First pass: validate the tables and size the block (names are copied
    * with a NUL, so allow one extra byte each). */
   const size_t tables_at = r.used;
   size_t block = align4(sizeof(GX2PixelShader));
   block += align4(header.uniformBlockCount * sizeof(GX2UniformBlock));
   block += align4(header.uniformVarCount * sizeof(GX2UniformVar));
   block += align4(header.initialValueCount * sizeof(GX2UniformInitialValue));
   block += align4(header.loopVarCount * sizeof(GX2LoopVar));
   block += align4(header.samplerVarCount * sizeof(GX2SamplerVar));
   uint16_t length = 0;
   for (uint32_t i = 0; i < header.uniformBlockCount; i++) {
      get32(&r);
      get32(&r);
      get_name(&r, &length);
      block += align4(length + 1u);
   }
   for (uint32_t i = 0; i < header.uniformVarCount; i++) {
      get32(&r);
      get32(&r);
      get32(&r);
      get32(&r);
      get_name(&r, &length);
      block += align4(length + 1u);
   }
   get_bytes(&r, (size_t) header.initialValueCount * 20u);
   get_bytes(&r, (size_t) header.loopVarCount * 8u);
   for (uint32_t i = 0; i < header.samplerVarCount; i++) {
      get32(&r);
      get32(&r);
      get_name(&r, &length);
      block += align4(length + 1u);
   }
   if (r.bad || r.used != size) {
      return NULL;
   }

   /* Second pass: build. */
   uint8_t *memory = malloc(block);
   void *code = memalign(GX2_SHADER_PROGRAM_ALIGNMENT, header.size);
   if (!memory || !code) {
      free(memory);
      free(code);
      return NULL;
   }
   arena a = { memory, 0 };
   GX2PixelShader *s = take(&a, sizeof(GX2PixelShader));
   *s = header;
   memcpy(code, program, header.size);
   s->program = code;
   s->uniformBlocks = take(&a, header.uniformBlockCount * sizeof(GX2UniformBlock));
   s->uniformVars = take(&a, header.uniformVarCount * sizeof(GX2UniformVar));
   s->initialValues = take(&a, header.initialValueCount * sizeof(GX2UniformInitialValue));
   s->loopVars = take(&a, header.loopVarCount * sizeof(GX2LoopVar));
   s->samplerVars = take(&a, header.samplerVarCount * sizeof(GX2SamplerVar));

   r.used = tables_at;
   for (uint32_t i = 0; i < header.uniformBlockCount; i++) {
      s->uniformBlocks[i].offset = get32(&r);
      s->uniformBlocks[i].size = get32(&r);
      const char *name = get_name(&r, &length);
      s->uniformBlocks[i].name = copy_name(&a, name, length);
   }
   for (uint32_t i = 0; i < header.uniformVarCount; i++) {
      GX2UniformVar *v = &s->uniformVars[i];
      v->type = (GX2ShaderVarType) get32(&r);
      v->count = get32(&r);
      v->offset = get32(&r);
      v->block = (int32_t) get32(&r);
      const char *name = get_name(&r, &length);
      v->name = copy_name(&a, name, length);
   }
   for (uint32_t i = 0; i < header.initialValueCount; i++) {
      memcpy(s->initialValues[i].value, get_bytes(&r, 16u), 16u);
      s->initialValues[i].offset = get32(&r);
   }
   for (uint32_t i = 0; i < header.loopVarCount; i++) {
      s->loopVars[i].offset = get32(&r);
      s->loopVars[i].value = get32(&r);
   }
   for (uint32_t i = 0; i < header.samplerVarCount; i++) {
      s->samplerVars[i].type = (GX2SamplerVarType) get32(&r);
      s->samplerVars[i].location = get32(&r);
      const char *name = get_name(&r, &length);
      s->samplerVars[i].name = copy_name(&a, name, length);
   }
   memset(&s->gx2rBuffer, 0, sizeof(s->gx2rBuffer));
   /* Write the program out of this CPU's data cache. No GX2 call: this runs
    * on the compile thread, and GX2Invalidate also writes into the GPU
    * command stream the main thread is filling. The thread that draws
    * invalidates the GPU's shader cache before first use. */
   DCFlushRange(s->program, s->size);
   return s;
}

void
vm_shader_blob_free(GX2PixelShader *shader)
{
   if (shader) {
      free(shader->program);
      free(shader);
   }
}
