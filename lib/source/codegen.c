/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/codegen.h"

#include <string.h>

#include <coreinit/cache.h>
#include <coreinit/codegen.h>

bool
vm_codegen_init(vm_codegen *codegen, uint32_t limit)
{
   void *base = NULL;
   uint32_t size = 0;

   if (!codegen) {
      return false;
   }
   memset(codegen, 0, sizeof(*codegen));

   OSGetCodegenVirtAddrRange(&base, &size);
   if (!base || size < limit || limit == 0) {
      return false;
   }
   if (!OSSwitchSecCodeGenMode(CODEGEN_RW_)) {
      return false;
   }

   codegen->base = base;
   codegen->size = limit;
   codegen->used = 0;
   codegen->writable = true;
   return true;
}

void *
vm_codegen_alloc(vm_codegen *codegen, size_t bytes, size_t alignment)
{
   size_t offset;
   size_t aligned;

   if (!codegen || !codegen->writable || !codegen->base ||
       bytes == 0 || alignment == 0) {
      return NULL;
   }

   offset = codegen->used;
   aligned = (offset + alignment - 1u) & ~(alignment - 1u);
   if (aligned > codegen->size || bytes > codegen->size - aligned) {
      return NULL;
   }

   codegen->used = (uint32_t) (aligned + bytes);
   vm_codegen_dirty(codegen, codegen->base + aligned, bytes);
   return codegen->base + aligned;
}

void
vm_codegen_dirty(vm_codegen *codegen, const void *code, size_t bytes)
{
   if (!codegen || !codegen->base || bytes == 0) {
      return;
   }
   const uint32_t start = (uint32_t) ((const uint8_t *) code - codegen->base);
   const uint32_t end = start + (uint32_t) bytes;
   if (codegen->dirty_count < VM_CODEGEN_RANGES) {
      codegen->dirty[codegen->dirty_count].start = start;
      codegen->dirty[codegen->dirty_count].end = end;
      codegen->dirty_count++;
      return;
   }
   /* No room: widen the last range to cover this one too. */
   uint32_t *last_start = &codegen->dirty[VM_CODEGEN_RANGES - 1u].start;
   uint32_t *last_end = &codegen->dirty[VM_CODEGEN_RANGES - 1u].end;
   *last_start = start < *last_start ? start : *last_start;
   *last_end = end > *last_end ? end : *last_end;
}

bool
vm_codegen_open(vm_codegen *codegen)
{
   if (!codegen || !codegen->base) {
      return false;
   }
   if (codegen->writable) {
      return true;
   }
   if (!OSSwitchSecCodeGenMode(CODEGEN_RW_)) {
      return false;
   }
   codegen->writable = true;
   return true;
}

void
vm_codegen_reset(vm_codegen *codegen)
{
   if (codegen) {
      codegen->used = 0;
   }
}

bool
vm_codegen_close(vm_codegen *codegen)
{
   if (!codegen || !codegen->writable || !codegen->base || codegen->used == 0) {
      return false;
   }
   for (uint32_t i = 0; i < codegen->dirty_count; i++) {
      DCFlushRange(codegen->base + codegen->dirty[i].start,
                   codegen->dirty[i].end - codegen->dirty[i].start);
   }
   if (!OSSwitchSecCodeGenMode(CODEGEN_R_X)) {
      return false;
   }
   for (uint32_t i = 0; i < codegen->dirty_count; i++) {
      ICInvalidateRange(codegen->base + codegen->dirty[i].start,
                        codegen->dirty[i].end - codegen->dirty[i].start);
   }
   codegen->dirty_count = 0;
   codegen->writable = false;
   return true;
}

bool
vm_codegen_seal(vm_codegen *codegen)
{
   return vm_codegen_close(codegen);
}

bool
vm_codegen_release(vm_codegen *codegen)
{
   if (!codegen || !codegen->base) {
      return true;
   }
   const bool writable = codegen->writable || OSSwitchSecCodeGenMode(CODEGEN_RW_);
   memset(codegen, 0, sizeof(*codegen));
   return writable;
}
