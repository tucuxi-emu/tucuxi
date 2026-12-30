/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The NAND in one checked, copy-on-write file. See wii/nand_image.h. */

#include "wii/nand_image.h"

#include <stdlib.h>
#include <string.h>

#define BLOCK WII_NAND_IMAGE_BLOCK
#define MAX_BLOCKS WII_NAND_IMAGE_MAX_BLOCKS
#define FIRST_FREE 2u /* after the two headers */

#define MAGIC_HEADER 0x544E4844u /* "TNHD" */
#define MAGIC_TABLE  0x544E5442u /* "TNTB" */
#define MAGIC_NODES  0x544E4E44u /* "TNND" */
#define MAGIC_LIST   0x544E4C53u /* "TNLS" */

#define HEADER_SIZE 64u
#define NODE_SIZE 64u
#define NODES_PER_BLOCK ((BLOCK - HEADER_SIZE) / NODE_SIZE)
#define REFS_PER_BLOCK ((BLOCK - HEADER_SIZE) / 8u)
#define NODE_BLOCKS ((WII_NAND_IMAGE_MAX_NODES + NODES_PER_BLOCK - 1u) / NODES_PER_BLOCK)

#define KIND_FREE 0u
#define KIND_FILE 1u
#define KIND_DIRECTORY 2u

/* A block and the checksum of what it must hold. Block 0 is none. */
typedef struct block_ref
{
   uint32_t block;
   uint32_t crc;
} block_ref;

typedef struct image_node
{
   uint8_t kind;
   bool dirty; /* the block list has to be written */
   char name[WII_NAND_NAME_MAX + 1u];
   uint32_t parent;
   wii_nand_attr attr;
   uint32_t size;
   block_ref *data; /* one for each block of the file */
   uint32_t data_capacity;
   block_ref *lists; /* the blocks that hold `data`, when it has over one */
   uint32_t list_count;
   block_ref root; /* the only data block, the only list, or a list of lists */
} image_node;

/* One bit for each block. */
typedef struct block_set
{
   uint32_t bits[(MAX_BLOCKS + 31u) / 32u];
} block_set;

typedef struct image_state
{
   uint64_t generation;
   uint32_t total; /* blocks in the file */
   image_node *nodes;
   uint32_t node_blocks;
   block_ref node_refs[NODE_BLOCKS];
   bool node_dirty[NODE_BLOCKS];
   block_ref table;
   block_set used;
} image_state;

struct wii_nand_image
{
   wii_nand_image_io io;
   uint8_t id[16];
   unsigned slot; /* the header block of the committed state */
   image_state state;
   block_set committed;
   block_set previous;
   uint32_t cursor;
   bool changed;
   bool broken;
   /* The block whose contents are in `data`, or 0, and whether they still
    * have to be written. */
   uint32_t held;
   bool held_dirty;
   uint8_t data[BLOCK]; /* contents of files */
   uint8_t meta[BLOCK]; /* all other blocks */
};

/* ---- Bytes ---- */

static void
put16(uint8_t *p, uint32_t value)
{
   p[0] = (uint8_t) (value >> 8);
   p[1] = (uint8_t) value;
}

static void
put32(uint8_t *p, uint32_t value)
{
   put16(p, value >> 16);
   put16(p + 2, value);
}

static void
put64(uint8_t *p, uint64_t value)
{
   put32(p, (uint32_t) (value >> 32));
   put32(p + 4, (uint32_t) value);
}

static uint32_t
get16(const uint8_t *p)
{
   return (uint32_t) p[0] << 8 | p[1];
}

static uint32_t
get32(const uint8_t *p)
{
   return get16(p) << 16 | get16(p + 2);
}

static uint64_t
get64(const uint8_t *p)
{
   return (uint64_t) get32(p) << 32 | get32(p + 4);
}

uint32_t
wii_nand_image_crc(uint32_t crc, const void *data, size_t size)
{
   /* Four bytes at a time ("slicing"), with tables made on first use. */
   static uint32_t table[4][256];
   if (table[0][1] == 0) {
      for (uint32_t i = 256; i-- > 0;) { /* [0][1] last: it says "ready" */
         uint32_t value = i;
         for (unsigned bit = 0; bit < 8u; bit++) {
            value = (value >> 1) ^ ((value & 1u) != 0 ? 0x82F63B78u : 0u);
         }
         table[0][i] = value;
      }
      for (unsigned t = 1; t < 4u; t++) {
         for (uint32_t i = 0; i < 256u; i++) {
            const uint32_t value = table[t - 1u][i];
            table[t][i] = (value >> 8) ^ table[0][value & 0xFFu];
         }
      }
   }
   const uint8_t *p = data;
   crc = ~crc;
   for (; size >= 4u; size -= 4u, p += 4) {
      crc ^= (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 |
             (uint32_t) p[3] << 24;
      crc = table[3][crc & 0xFFu] ^ table[2][(crc >> 8) & 0xFFu] ^
            table[1][(crc >> 16) & 0xFFu] ^ table[0][crc >> 24];
   }
   for (; size > 0; size--) {
      crc = (crc >> 8) ^ table[0][(crc ^ *p++) & 0xFFu];
   }
   return ~crc;
}

/* ---- Sets of blocks ---- */

static bool
set_has(const block_set *set, uint32_t block)
{
   return (set->bits[block / 32u] >> (block % 32u) & 1u) != 0;
}

static void
set_add(block_set *set, uint32_t block)
{
   set->bits[block / 32u] |= 1u << (block % 32u);
}

static void
set_remove(block_set *set, uint32_t block)
{
   set->bits[block / 32u] &= ~(1u << (block % 32u));
}

/* A block written since the last commit: nothing on the card needs it. */
static bool
is_fresh(const wii_nand_image *image, uint32_t block)
{
   return block != 0 && !set_has(&image->committed, block);
}

/* Free for new data: in none of the states that must stay whole. */
static uint32_t
allocate(wii_nand_image *image)
{
   image_state *state = &image->state;
   for (uint32_t i = 0; i < state->total; i++) {
      const uint32_t block = image->cursor;
      image->cursor = block + 1u < state->total ? block + 1u : FIRST_FREE;
      if (block < state->total && !set_has(&state->used, block) &&
          !set_has(&image->committed, block) && !set_has(&image->previous, block)) {
         set_add(&state->used, block);
         return block;
      }
   }
   if (state->total >= MAX_BLOCKS) {
      return 0;
   }
   const uint32_t block = state->total++;
   image->cursor = block + 1u < state->total ? block + 1u : FIRST_FREE;
   set_add(&state->used, block);
   return block;
}

static void
release(wii_nand_image *image, block_ref *ref)
{
   if (ref->block != 0) {
      set_remove(&image->state.used, ref->block);
      if (ref->block == image->held) {
         image->held = 0;
         image->held_dirty = false;
      }
   }
   *ref = (block_ref) { 0, 0 };
}

/* ---- Blocks other than data ---- */

/* Finish the block in image->meta and write it to a new place. */
static bool
write_meta(wii_nand_image *image, uint32_t block, uint32_t magic, uint32_t owner, uint32_t count,
           uint32_t *crc)
{
   uint8_t *p = image->meta;
   put32(p + 4, magic);
   memcpy(p + 8, image->id, 16);
   put64(p + 24, image->state.generation);
   put32(p + 32, block);
   put32(p + 36, owner);
   put32(p + 40, count);
   memset(p + 44, 0, HEADER_SIZE - 44u);
   put32(p, wii_nand_image_crc(0, p + 4, BLOCK - 4u));
   *crc = wii_nand_image_crc(0, p, BLOCK);
   return image->io.write(image->io.context, block, p);
}

/* Read one into image->meta and check that it is the block it should be. */
static bool
read_meta(wii_nand_image *image, block_ref ref, uint32_t magic, uint32_t owner)
{
   const uint8_t *p = image->meta;
   return image->io.read(image->io.context, ref.block, 1, image->meta) &&
          wii_nand_image_crc(0, p, BLOCK) == ref.crc && get32(p + 4) == magic &&
          memcmp(p + 8, image->id, 16) == 0 && get32(p + 32) == ref.block &&
          get32(p + 36) == owner;
}

static void
put_ref(uint8_t *block, uint32_t index, block_ref ref)
{
   put32(block + HEADER_SIZE + 8u * index, ref.block);
   put32(block + HEADER_SIZE + 8u * index + 4u, ref.crc);
}

static block_ref
get_ref(const uint8_t *block, uint32_t index)
{
   return (block_ref) { get32(block + HEADER_SIZE + 8u * index),
                        get32(block + HEADER_SIZE + 8u * index + 4u) };
}

/* ---- Nodes ---- */

static uint32_t
blocks_of(uint32_t size)
{
   return size / BLOCK + (size % BLOCK != 0 ? 1u : 0u);
}

static uint32_t
lists_of(uint32_t blocks)
{
   return blocks < 2u ? 0 : (blocks + REFS_PER_BLOCK - 1u) / REFS_PER_BLOCK;
}

static uint32_t
node_count(const image_state *state)
{
   return state->node_blocks * NODES_PER_BLOCK;
}

static bool
node_exists(const wii_nand_image *image, uint32_t node)
{
   return node < node_count(&image->state) && image->state.nodes[node].kind != KIND_FREE;
}

static void
touch(wii_nand_image *image, uint32_t node)
{
   image->state.node_dirty[node / NODES_PER_BLOCK] = true;
   image->changed = true;
}

static void
clear_node(image_node *node)
{
   free(node->data);
   free(node->lists);
   memset(node, 0, sizeof(*node));
}

static void
free_state(image_state *state)
{
   for (uint32_t i = 0; state->nodes && i < node_count(state); i++) {
      clear_node(&state->nodes[i]);
   }
   free(state->nodes);
   memset(state, 0, sizeof(*state));
}

static bool
add_node_block(image_state *state)
{
   if (state->node_blocks == NODE_BLOCKS) {
      return false;
   }
   const uint32_t count = node_count(state);
   image_node *nodes =
      realloc(state->nodes, (count + NODES_PER_BLOCK) * sizeof(*state->nodes));
   if (!nodes) {
      return false;
   }
   memset(nodes + count, 0, NODES_PER_BLOCK * sizeof(*nodes));
   state->nodes = nodes;
   state->node_dirty[state->node_blocks] = true;
   state->node_blocks++;
   return true;
}

static void
encode_node(uint8_t *p, const image_node *node)
{
   memset(p, 0, NODE_SIZE);
   if (node->kind == KIND_FREE) {
      return;
   }
   put32(p, node->parent);
   memcpy(p + 4, node->name, strlen(node->name));
   p[16] = node->kind;
   put16(p + 18, node->attr.group_id);
   put32(p + 20, node->attr.owner_id);
   p[24] = node->attr.owner_perm;
   p[25] = node->attr.group_perm;
   p[26] = node->attr.other_perm;
   p[27] = node->attr.attributes;
   put32(p + 28, node->size);
   put32(p + 32, node->root.block);
   put32(p + 36, node->root.crc);
}

static void
decode_node(const uint8_t *p, image_node *node)
{
   node->parent = get32(p);
   memcpy(node->name, p + 4, WII_NAND_NAME_MAX);
   node->kind = p[16];
   node->attr.group_id = (uint16_t) get16(p + 18);
   node->attr.owner_id = get32(p + 20);
   node->attr.owner_perm = p[24];
   node->attr.group_perm = p[25];
   node->attr.other_perm = p[26];
   node->attr.attributes = p[27];
   node->size = get32(p + 28);
   node->root = (block_ref) { get32(p + 32), get32(p + 36) };
}

/* ---- Opening ---- */

/* Count a block as used; false if it cannot be one, or is used twice. */
static bool
claim(image_state *state, uint32_t block)
{
   if (block < FIRST_FREE || block >= state->total || set_has(&state->used, block)) {
      return false;
   }
   set_add(&state->used, block);
   return true;
}

static bool
load_lists(wii_nand_image *image, image_state *state, uint32_t index)
{
   image_node *node = &state->nodes[index];
   const uint32_t blocks = blocks_of(node->size);
   if (blocks == 0) {
      return node->root.block == 0;
   }
   if (blocks > MAX_BLOCKS || !claim(state, node->root.block)) {
      return false;
   }
   node->data = calloc(blocks, sizeof(*node->data));
   if (!node->data) {
      return false;
   }
   node->data_capacity = blocks;
   if (blocks == 1u) {
      node->data[0] = node->root;
      return true;
   }
   const uint32_t lists = lists_of(blocks);
   node->lists = calloc(lists, sizeof(*node->lists));
   if (!node->lists) {
      return false;
   }
   node->list_count = lists;
   if (lists == 1u) {
      node->lists[0] = node->root;
   } else {
      if (!read_meta(image, node->root, MAGIC_LIST, index) || get32(image->meta + 40) != lists) {
         return false;
      }
      for (uint32_t i = 0; i < lists; i++) {
         node->lists[i] = get_ref(image->meta, i);
         if (!claim(state, node->lists[i].block)) {
            return false;
         }
      }
   }
   for (uint32_t i = 0; i < lists; i++) {
      const uint32_t first = i * REFS_PER_BLOCK;
      const uint32_t count = blocks - first < REFS_PER_BLOCK ? blocks - first : REFS_PER_BLOCK;
      if (!read_meta(image, node->lists[i], MAGIC_LIST, index) ||
          get32(image->meta + 40) != count) {
         return false;
      }
      for (uint32_t j = 0; j < count; j++) {
         node->data[first + j] = get_ref(image->meta, j);
         if (!claim(state, node->data[first + j].block)) {
            return false;
         }
      }
   }
   return true;
}

/* Every node leads to the root, by directories, in as many steps as IOS has. */
static bool
is_rooted(const image_state *state, uint32_t index)
{
   for (unsigned step = 0; step <= WII_NAND_MAX_DEPTH; step++) {
      if (index == 0) {
         return true;
      }
      index = state->nodes[index].parent;
      if (index >= node_count(state) || state->nodes[index].kind != KIND_DIRECTORY) {
         return false;
      }
   }
   return false;
}

static bool
name_is_valid(const char *name)
{
   char path[WII_NAND_NAME_MAX + 2u] = "/";
   strcpy(path + 1, name);
   return strchr(name, '/') == NULL && wii_nand_check_path(path, false) == WII_FS_OK;
}

/* Load the state a header block leads to; false if any of it is wrong. */
static bool
load_state(wii_nand_image *image, unsigned slot, image_state *state)
{
   memset(state, 0, sizeof(*state));
   const uint8_t *p = image->meta;
   if (!image->io.read(image->io.context, slot, 1, image->meta) ||
       get32(p) != wii_nand_image_crc(0, p + 4, BLOCK - 4u) || get32(p + 4) != MAGIC_HEADER ||
       get32(p + 32) != slot || get32(p + HEADER_SIZE) != WII_NAND_IMAGE_VERSION ||
       get32(p + HEADER_SIZE + 4u) != BLOCK) {
      return false;
   }
   memcpy(image->id, p + 8, 16);
   state->generation = get64(p + 24);
   state->total = get32(p + HEADER_SIZE + 8u);
   const uint32_t node_blocks = get32(p + HEADER_SIZE + 12u);
   state->table = (block_ref) { get32(p + HEADER_SIZE + 16u), get32(p + HEADER_SIZE + 20u) };
   if (state->total > MAX_BLOCKS || node_blocks == 0 || node_blocks > NODE_BLOCKS ||
       !claim(state, state->table.block) || !read_meta(image, state->table, MAGIC_TABLE, 0) ||
       get32(p + 40) != node_blocks) {
      return false;
   }
   for (uint32_t i = 0; i < node_blocks; i++) {
      state->node_refs[i] = get_ref(p, i);
   }
   for (uint32_t i = 0; i < node_blocks; i++) {
      if (!add_node_block(state) || !claim(state, state->node_refs[i].block) ||
          !read_meta(image, state->node_refs[i], MAGIC_NODES, i)) {
         return false;
      }
      state->node_dirty[i] = false;
      for (uint32_t j = 0; j < NODES_PER_BLOCK; j++) {
         decode_node(p + HEADER_SIZE + j * NODE_SIZE,
                     &state->nodes[i * NODES_PER_BLOCK + j]);
      }
   }
   if (state->nodes[0].kind != KIND_DIRECTORY) {
      return false;
   }
   for (uint32_t i = 0; i < node_count(state); i++) {
      const image_node *node = &state->nodes[i];
      if (node->kind == KIND_FREE) {
         continue;
      }
      if (node->kind > KIND_DIRECTORY || !is_rooted(state, i) ||
          (i != 0 && !name_is_valid(node->name)) ||
          (node->kind == KIND_DIRECTORY && node->size != 0) || !load_lists(image, state, i)) {
         return false;
      }
   }
   return true;
}

/* The generation in a header block, or 0 if it is not a whole one. One that was
 * never written is all zeros, which is no damage. */
static uint64_t
generation_in(wii_nand_image *image, unsigned slot, bool *damaged)
{
   const uint8_t *p = image->meta;
   if (!image->io.read(image->io.context, slot, 1, image->meta)) {
      *damaged = true;
      return 0;
   }
   if (get32(p) == wii_nand_image_crc(0, p + 4, BLOCK - 4u) && get32(p + 4) == MAGIC_HEADER &&
       get32(p + 32) == slot) {
      return get64(p + 24);
   }
   for (uint32_t i = 0; i < BLOCK; i++) {
      *damaged = *damaged || p[i] != 0;
   }
   return 0;
}

static bool
load(wii_nand_image *image, wii_nand_image_report *report)
{
   free_state(&image->state);
   bool damaged = false;
   uint64_t generations[2];
   generations[0] = generation_in(image, 0, &damaged);
   generations[1] = generation_in(image, 1, &damaged);
   const unsigned newest = generations[1] > generations[0] ? 1u : 0u;
   bool rolled_back = false;
   image->slot = newest;
   if (!load_state(image, newest, &image->state)) {
      free_state(&image->state);
      image->slot = newest ^ 1u;
      rolled_back = true;
      if (!load_state(image, image->slot, &image->state)) {
         free_state(&image->state);
         return false;
      }
   }
   /* Keep the blocks of the state before, to be able to go back to it. */
   memset(&image->previous, 0, sizeof(image->previous));
   if (!rolled_back) {
      uint8_t id[16];
      memcpy(id, image->id, sizeof(id));
      image_state before;
      if (load_state(image, image->slot ^ 1u, &before) &&
          memcmp(id, image->id, sizeof(id)) == 0) {
         image->previous = before.used;
      }
      free_state(&before);
      memcpy(image->id, id, sizeof(id));
   }
   image->committed = image->state.used;
   image->cursor = FIRST_FREE;
   image->changed = false;
   image->broken = false;
   image->held = 0;
   image->held_dirty = false;
   if (report) {
      report->generation = image->state.generation;
      report->rolled_back = rolled_back;
      report->header_damaged = damaged;
   }
   /* A state that is given up can have a higher number than this one. */
   if (generations[newest] > image->state.generation) {
      image->state.generation = generations[newest];
   }
   return true;
}

wii_nand_image *
wii_nand_image_open(const wii_nand_image_io *io, wii_nand_image_report *report)
{
   wii_nand_image *image = calloc(1, sizeof(*image));
   if (!image) {
      return NULL;
   }
   image->io = *io;
   if (!load(image, report)) {
      wii_nand_image_close(image);
      return NULL;
   }
   return image;
}

void
wii_nand_image_close(wii_nand_image *image)
{
   if (image) {
      free_state(&image->state);
      free(image);
   }
}

int32_t
wii_nand_image_rollback(wii_nand_image *image)
{
   if (!load(image, NULL)) {
      image->broken = true;
      return WII_FS_ECORRUPT;
   }
   return WII_FS_OK;
}

/* ---- Committing ---- */

/* A new block for `ref`, which gives up the one it had. */
static bool
move_ref(wii_nand_image *image, block_ref *ref)
{
   if (is_fresh(image, ref->block)) {
      return true;
   }
   release(image, ref);
   ref->block = allocate(image);
   return ref->block != 0;
}

static bool
write_refs(wii_nand_image *image, block_ref *ref, uint32_t magic, uint32_t owner,
           const block_ref *refs, uint32_t count)
{
   if (!move_ref(image, ref)) {
      return false;
   }
   memset(image->meta, 0, BLOCK);
   for (uint32_t i = 0; i < count; i++) {
      put_ref(image->meta, i, refs[i]);
   }
   return write_meta(image, ref->block, magic, owner, count, &ref->crc);
}

/* The lists of a changed file, and the reference its node keeps. */
static bool
write_lists(wii_nand_image *image, uint32_t index)
{
   image_node *node = &image->state.nodes[index];
   const uint32_t blocks = blocks_of(node->size);
   const uint32_t lists = lists_of(blocks);
   /* The root is a block of its own only above several lists. */
   if (node->list_count > 1u) {
      release(image, &node->root);
   }
   node->root = (block_ref) { 0, 0 };
   for (uint32_t i = lists; i < node->list_count; i++) {
      release(image, &node->lists[i]);
   }
   if (lists > node->list_count) {
      block_ref *grown = realloc(node->lists, lists * sizeof(*grown));
      if (!grown) {
         return false;
      }
      memset(grown + node->list_count, 0, (lists - node->list_count) * sizeof(*grown));
      node->lists = grown;
   }
   node->list_count = lists;
   for (uint32_t i = 0; i < lists; i++) {
      const uint32_t first = i * REFS_PER_BLOCK;
      const uint32_t count = blocks - first < REFS_PER_BLOCK ? blocks - first : REFS_PER_BLOCK;
      if (!write_refs(image, &node->lists[i], MAGIC_LIST, index, node->data + first, count)) {
         return false;
      }
   }
   if (lists > 1u) {
      return write_refs(image, &node->root, MAGIC_LIST, index, node->lists, lists);
   }
   node->root = lists == 1u ? node->lists[0] : blocks == 1u ? node->data[0]
                                                            : (block_ref) { 0, 0 };
   return true;
}

static bool
write_nodes(wii_nand_image *image, uint32_t index)
{
   image_state *state = &image->state;
   if (!move_ref(image, &state->node_refs[index])) {
      return false;
   }
   memset(image->meta, 0, BLOCK);
   uint32_t used = 0;
   for (uint32_t i = 0; i < NODES_PER_BLOCK; i++) {
      const image_node *node = &state->nodes[index * NODES_PER_BLOCK + i];
      encode_node(image->meta + HEADER_SIZE + i * NODE_SIZE, node);
      used += node->kind != KIND_FREE;
   }
   return write_meta(image, state->node_refs[index].block, MAGIC_NODES, index, used,
                     &state->node_refs[index].crc);
}

/* Write what is held in memory. */
static bool
write_held(wii_nand_image *image)
{
   if (image->held_dirty) {
      if (!image->io.write(image->io.context, image->held, image->data)) {
         image->broken = true;
         return false;
      }
      image->held_dirty = false;
   }
   return true;
}

/* Whether a block written since the last commit reads back as it should. */
static bool
reads_back(wii_nand_image *image, block_ref ref)
{
   return !is_fresh(image, ref.block) ||
          (image->io.read(image->io.context, ref.block, 1, image->data) &&
           wii_nand_image_crc(0, image->data, BLOCK) == ref.crc);
}

static bool
all_reads_back(wii_nand_image *image)
{
   const image_state *state = &image->state;
   for (uint32_t i = 0; i < node_count(state); i++) {
      const image_node *node = &state->nodes[i];
      if (!node->dirty) {
         continue;
      }
      for (uint32_t j = 0; j < blocks_of(node->size); j++) {
         if (!reads_back(image, node->data[j])) {
            return false;
         }
      }
      for (uint32_t j = 0; j < node->list_count; j++) {
         if (!reads_back(image, node->lists[j])) {
            return false;
         }
      }
      if (node->list_count > 1u && !reads_back(image, node->root)) {
         return false;
      }
   }
   for (uint32_t i = 0; i < state->node_blocks; i++) {
      if (!reads_back(image, state->node_refs[i])) {
         return false;
      }
   }
   return reads_back(image, state->table);
}

/* Everything but the header: written, on the card, and read back. */
static int32_t
prepare_commit(wii_nand_image *image)
{
   image_state *state = &image->state;
   if (!write_held(image)) {
      return WII_FS_EUNKNOWN;
   }
   image->held = 0; /* reading back uses `data` */
   for (uint32_t i = 0; i < node_count(state); i++) {
      if (state->nodes[i].dirty && !write_lists(image, i)) {
         return state->total >= MAX_BLOCKS ? WII_FS_ENOSPC : WII_FS_EUNKNOWN;
      }
   }
   for (uint32_t i = 0; i < state->node_blocks; i++) {
      if (state->node_dirty[i] && !write_nodes(image, i)) {
         return state->total >= MAX_BLOCKS ? WII_FS_ENOSPC : WII_FS_EUNKNOWN;
      }
   }
   if (!write_refs(image, &state->table, MAGIC_TABLE, 0, state->node_refs, state->node_blocks)) {
      return state->total >= MAX_BLOCKS ? WII_FS_ENOSPC : WII_FS_EUNKNOWN;
   }
   if (!image->io.flush(image->io.context)) {
      return WII_FS_EUNKNOWN;
   }
   return all_reads_back(image) ? WII_FS_OK : WII_FS_ECORRUPT;
}

static bool
write_header(wii_nand_image *image, unsigned slot)
{
   const image_state *state = &image->state;
   memset(image->meta, 0, BLOCK);
   uint8_t *p = image->meta + HEADER_SIZE;
   put32(p, WII_NAND_IMAGE_VERSION);
   put32(p + 4, BLOCK);
   put32(p + 8, state->total);
   put32(p + 12, state->node_blocks);
   put32(p + 16, state->table.block);
   put32(p + 20, state->table.crc);
   uint32_t crc;
   return write_meta(image, slot, MAGIC_HEADER, 0, 0, &crc) &&
          image->io.flush(image->io.context) &&
          image->io.read(image->io.context, slot, 1, image->data) &&
          wii_nand_image_crc(0, image->data, BLOCK) == crc;
}

int32_t
wii_nand_image_commit(wii_nand_image *image)
{
   if (image->broken) {
      return WII_FS_EUNKNOWN;
   }
   if (!image->changed) {
      return WII_FS_OK;
   }
   image_state *state = &image->state;
   image->broken = true; /* until all of it has worked */
   state->generation++;
   const int32_t result = prepare_commit(image);
   if (result != WII_FS_OK) {
      return result;
   }
   if (!write_header(image, image->slot ^ 1u)) {
      return WII_FS_EUNKNOWN;
   }
   image->slot ^= 1u;
   image->previous = image->committed;
   image->committed = state->used;
   for (uint32_t i = 0; i < node_count(state); i++) {
      state->nodes[i].dirty = false;
   }
   memset(state->node_dirty, 0, sizeof(state->node_dirty));
   image->changed = false;
   image->broken = false;
   return WII_FS_OK;
}

int32_t
wii_nand_image_format(const wii_nand_image_io *io, const uint8_t id[16])
{
   wii_nand_image *image = calloc(1, sizeof(*image));
   if (!image) {
      return WII_FS_EUNKNOWN;
   }
   image->io = *io;
   memcpy(image->id, id, sizeof(image->id));
   image->slot = 1; /* so that the first header is block 0 */
   image->cursor = FIRST_FREE;
   image->state.total = FIRST_FREE;
   image->changed = true;
   int32_t result = WII_FS_EUNKNOWN;
   /* No header may be left of what was there before. */
   if (io->write(io->context, 0, image->meta) && io->write(io->context, 1, image->meta) &&
       io->flush(io->context) && add_node_block(&image->state)) {
      image->state.nodes[0].kind = KIND_DIRECTORY;
      image->state.nodes[0].attr = (wii_nand_attr) { 0, 0, 3, 3, 3, 0 };
      result = wii_nand_image_commit(image);
   }
   wii_nand_image_close(image);
   return result;
}

/* ---- Files and directories ---- */

static uint32_t
child_of(const wii_nand_image *image, uint32_t parent, const char *name, size_t length)
{
   const image_state *state = &image->state;
   for (uint32_t i = 1; i < node_count(state); i++) {
      const image_node *node = &state->nodes[i];
      if (node->kind != KIND_FREE && node->parent == parent &&
          strncmp(node->name, name, length) == 0 && node->name[length] == '\0') {
         return i;
      }
   }
   return 0;
}

/* What a checked path is in, which may be a file, and its last name. */
static int32_t
find_parent(const wii_nand_image *image, const char *path, uint32_t *parent, const char **name)
{
   uint32_t node = 0;
   for (;;) {
      path++; /* the '/' */
      const char *slash = strchr(path, '/');
      if (!slash) {
         break;
      }
      node = child_of(image, node, path, (size_t) (slash - path));
      if (node == 0) { /* a file has no children either */
         return WII_FS_ENOENT;
      }
      path = slash;
   }
   *parent = node;
   *name = path;
   return WII_FS_OK;
}

int32_t
wii_nand_image_find(const wii_nand_image *image, const char *path, uint32_t *node)
{
   int32_t result = wii_nand_check_path(path, true);
   if (result != WII_FS_OK) {
      return result;
   }
   *node = 0;
   if (path[1] == '\0') {
      return WII_FS_OK;
   }
   uint32_t parent;
   const char *name;
   result = find_parent(image, path, &parent, &name);
   if (result != WII_FS_OK) {
      return result;
   }
   *node = child_of(image, parent, name, strlen(name));
   return *node != 0 ? WII_FS_OK : WII_FS_ENOENT;
}

int32_t
wii_nand_image_info_of(const wii_nand_image *image, uint32_t node, wii_nand_image_info *info)
{
   if (!node_exists(image, node)) {
      return WII_FS_EINVAL;
   }
   const image_node *found = &image->state.nodes[node];
   info->directory = found->kind == KIND_DIRECTORY;
   info->size = found->size;
   info->attr = found->attr;
   return WII_FS_OK;
}

int32_t
wii_nand_image_create(wii_nand_image *image, const char *path, bool directory,
                      const wii_nand_attr *attr, uint32_t *node)
{
   int32_t result = wii_nand_check_path(path, false);
   if (result != WII_FS_OK || image->broken) {
      return result != WII_FS_OK ? result : WII_FS_EUNKNOWN;
   }
   uint32_t parent;
   const char *name;
   result = find_parent(image, path, &parent, &name);
   if (result != WII_FS_OK) {
      return result;
   }
   if (image->state.nodes[parent].kind != KIND_DIRECTORY) {
      return WII_FS_EINVAL;
   }
   if (child_of(image, parent, name, strlen(name)) != 0) {
      return WII_FS_EEXIST;
   }
   uint32_t index = 1;
   while (index < node_count(&image->state) && image->state.nodes[index].kind != KIND_FREE) {
      index++;
   }
   if (index >= WII_NAND_IMAGE_MAX_NODES ||
       (index == node_count(&image->state) && !add_node_block(&image->state))) {
      return WII_FS_EFSTFULL;
   }
   image_node *created = &image->state.nodes[index];
   created->kind = directory ? KIND_DIRECTORY : KIND_FILE;
   created->parent = parent;
   created->attr = *attr;
   strcpy(created->name, name);
   touch(image, index);
   if (node) {
      *node = index;
   }
   return WII_FS_OK;
}

int32_t
wii_nand_image_set_attr(wii_nand_image *image, uint32_t node, const wii_nand_attr *attr)
{
   if (!node_exists(image, node) || image->broken) {
      return image->broken ? WII_FS_EUNKNOWN : WII_FS_EINVAL;
   }
   image->state.nodes[node].attr = *attr;
   touch(image, node);
   return WII_FS_OK;
}

static void
release_contents(wii_nand_image *image, image_node *node)
{
   for (uint32_t i = 0; i < blocks_of(node->size); i++) {
      release(image, &node->data[i]);
   }
   for (uint32_t i = 0; i < node->list_count; i++) {
      release(image, &node->lists[i]);
   }
   if (node->list_count > 1u) {
      release(image, &node->root);
   }
   node->root = (block_ref) { 0, 0 };
   node->list_count = 0;
   node->size = 0;
}

static void
remove_node(wii_nand_image *image, uint32_t index)
{
   image_state *state = &image->state;
   if (state->nodes[index].kind == KIND_DIRECTORY) {
      for (uint32_t i = 1; i < node_count(state); i++) {
         if (state->nodes[i].kind != KIND_FREE && state->nodes[i].parent == index) {
            remove_node(image, i); /* at most WII_NAND_MAX_DEPTH deep */
         }
      }
   }
   release_contents(image, &state->nodes[index]);
   clear_node(&state->nodes[index]);
   touch(image, index);
}

int32_t
wii_nand_image_remove(wii_nand_image *image, const char *path)
{
   uint32_t node;
   const int32_t result = wii_nand_image_find(image, path, &node);
   if (result != WII_FS_OK || image->broken) {
      return result != WII_FS_OK ? result : WII_FS_EUNKNOWN;
   }
   if (node == 0) {
      return WII_FS_EINVAL;
   }
   remove_node(image, node);
   return WII_FS_OK;
}

/* Levels of directories below a node. */
static unsigned
height_of(const wii_nand_image *image, uint32_t index)
{
   const image_state *state = &image->state;
   unsigned height = 0;
   for (uint32_t i = 1; i < node_count(state); i++) {
      if (state->nodes[i].kind == KIND_FREE) {
         continue;
      }
      unsigned steps = 0;
      for (uint32_t at = i; at != 0; at = state->nodes[at].parent, steps++) {
         if (at == index) {
            height = steps > height ? steps : height;
            break;
         }
      }
   }
   return height;
}

int32_t
wii_nand_image_rename(wii_nand_image *image, const char *from, const char *to)
{
   uint32_t node;
   int32_t result = wii_nand_image_find(image, from, &node);
   if (result == WII_FS_OK) {
      result = wii_nand_check_path(to, false);
   }
   if (result != WII_FS_OK || image->broken) {
      return result != WII_FS_OK ? result : WII_FS_EUNKNOWN;
   }
   const size_t length = strlen(from);
   if (node == 0 || (strncmp(to, from, length) == 0 && to[length] == '/')) {
      return WII_FS_EINVAL; /* the root, or into itself */
   }
   uint32_t parent;
   const char *name;
   result = find_parent(image, to, &parent, &name);
   if (result != WII_FS_OK) {
      return result;
   }
   image_node *nodes = image->state.nodes;
   if (nodes[parent].kind != KIND_DIRECTORY) {
      return WII_FS_EINVAL;
   }
   unsigned depth = 1;
   for (uint32_t at = parent; at != 0; at = nodes[at].parent) {
      depth++;
   }
   if (nodes[node].kind == KIND_DIRECTORY && depth + height_of(image, node) > WII_NAND_MAX_DEPTH) {
      return WII_FS_ETOOMANYPATHCOMP;
   }
   const uint32_t target = child_of(image, parent, name, strlen(name));
   if (target == node) {
      return WII_FS_OK;
   }
   if (target != 0) {
      if (nodes[target].kind != nodes[node].kind) {
         return WII_FS_EINVAL;
      }
      for (uint32_t at = node; at != 0; at = nodes[at].parent) {
         if (at == target) {
            return WII_FS_EINVAL; /* it would remove itself */
         }
      }
      remove_node(image, target);
   }
   nodes[node].parent = parent;
   memset(nodes[node].name, 0, sizeof(nodes[node].name));
   strcpy(nodes[node].name, name);
   touch(image, node);
   return WII_FS_OK;
}

void
wii_nand_image_tree_usage(const wii_nand_image *image, uint32_t node, uint32_t *blocks,
                          uint32_t *nodes)
{
   const image_state *state = &image->state;
   *blocks = 0;
   *nodes = 0;
   for (uint32_t i = 0; i < node_count(state); i++) {
      if (state->nodes[i].kind == KIND_FREE) {
         continue;
      }
      uint32_t at = i;
      while (at != node && at != 0) {
         at = state->nodes[at].parent;
      }
      if (at == node) {
         *blocks += blocks_of(state->nodes[i].size);
         ++*nodes;
      }
   }
}

int32_t
wii_nand_image_list(const wii_nand_image *image, uint32_t node, wii_nand_name_fn fn, void *context)
{
   if (!node_exists(image, node) || image->state.nodes[node].kind != KIND_DIRECTORY) {
      return WII_FS_EINVAL;
   }
   for (uint32_t i = 1; i < node_count(&image->state); i++) {
      const image_node *child = &image->state.nodes[i];
      if (child->kind != KIND_FREE && child->parent == node && !fn(context, child->name)) {
         break;
      }
   }
   return WII_FS_OK;
}

/* ---- Contents ---- */

/* Have a data block in image->data. */
static bool
hold(wii_nand_image *image, block_ref ref)
{
   if (image->held == ref.block) {
      return true;
   }
   if (!write_held(image)) {
      return false;
   }
   image->held = 0;
   if (!image->io.read(image->io.context, ref.block, 1, image->data) ||
       wii_nand_image_crc(0, image->data, BLOCK) != ref.crc) {
      return false;
   }
   image->held = ref.block;
   return true;
}

/* Read whole blocks, as many at once as follow each other on the card. */
static bool
read_run(wii_nand_image *image, const block_ref *refs, uint32_t count, uint8_t *out)
{
   if (!write_held(image)) { /* it can be one of them */
      return false;
   }
   while (count > 0) {
      uint32_t run = 1;
      while (run < count && refs[run].block == refs[0].block + run) {
         run++;
      }
      if (!image->io.read(image->io.context, refs[0].block, run, out)) {
         return false;
      }
      for (uint32_t i = 0; i < run; i++) {
         if (wii_nand_image_crc(0, out + i * BLOCK, BLOCK) != refs[i].crc) {
            return false;
         }
      }
      refs += run;
      count -= run;
      out += run * BLOCK;
   }
   return true;
}

static bool
is_file(const wii_nand_image *image, uint32_t node)
{
   return node_exists(image, node) && image->state.nodes[node].kind == KIND_FILE;
}

int32_t
wii_nand_image_read(wii_nand_image *image, uint32_t node, uint32_t position, void *data,
                    uint32_t size)
{
   if (!is_file(image, node)) {
      return WII_FS_EINVAL;
   }
   const image_node *file = &image->state.nodes[node];
   if (position >= file->size) {
      return 0;
   }
   size = size < file->size - position ? size : file->size - position;
   uint8_t *out = data;
   for (uint32_t left = size; left > 0;) {
      const uint32_t offset = position % BLOCK;
      uint32_t count = left < BLOCK - offset ? left : BLOCK - offset;
      if (count == BLOCK) {
         count = left / BLOCK * BLOCK;
         if (!read_run(image, file->data + position / BLOCK, left / BLOCK, out)) {
            return WII_FS_ECORRUPT;
         }
      } else {
         if (!hold(image, file->data[position / BLOCK])) {
            return WII_FS_ECORRUPT;
         }
         memcpy(out, image->data + offset, count);
      }
      out += count;
      position += count;
      left -= count;
   }
   return (int32_t) size;
}

int32_t
wii_nand_image_write(wii_nand_image *image, uint32_t node, uint32_t position, const void *data,
                     uint32_t size)
{
   if (!is_file(image, node)) {
      return WII_FS_EINVAL;
   }
   if (image->broken) {
      return WII_FS_EUNKNOWN;
   }
   image_node *file = &image->state.nodes[node];
   if (position > file->size || size > INT32_MAX) {
      return WII_FS_EINVAL;
   }
   if (size > MAX_BLOCKS * BLOCK - position) {
      return WII_FS_ENOSPC;
   }
   const uint8_t *in = data;
   for (uint32_t left = size; left > 0;) {
      const uint32_t index = position / BLOCK;
      const uint32_t offset = position % BLOCK;
      const uint32_t count = left < BLOCK - offset ? left : BLOCK - offset;
      const bool exists = index < blocks_of(file->size);
      if (index == file->data_capacity) {
         const uint32_t capacity = index + index / 2u + 4u;
         block_ref *grown = realloc(file->data, capacity * sizeof(*grown));
         if (!grown) {
            return WII_FS_ENOSPC;
         }
         file->data = grown;
         file->data_capacity = capacity;
      }
      if (!exists) {
         file->data[index] = (block_ref) { 0, 0 };
      }
      if (exists && count < BLOCK) {
         if (!hold(image, file->data[index])) {
            return WII_FS_ECORRUPT;
         }
      } else if (image->held == 0 || image->held != file->data[index].block) {
         if (!write_held(image)) {
            return WII_FS_EUNKNOWN;
         }
         image->held = 0;
         memset(image->data, 0, BLOCK); /* what is past the end reads as zeros */
      }
      uint32_t block = file->data[index].block;
      if (!is_fresh(image, block)) {
         block = allocate(image);
         if (block == 0) {
            return WII_FS_ENOSPC;
         }
         image->held = 0; /* the old block keeps what it has */
         release(image, &file->data[index]);
      }
      memcpy(image->data + offset, in, count);
      image->held = block;
      image->held_dirty = true;
      file->data[index] = (block_ref) { block, wii_nand_image_crc(0, image->data, BLOCK) };
      position += count;
      if (position > file->size) {
         file->size = position;
      }
      file->dirty = true;
      touch(image, node);
      in += count;
      left -= count;
   }
   return (int32_t) size;
}

int32_t
wii_nand_image_truncate(wii_nand_image *image, uint32_t node)
{
   if (!is_file(image, node) || image->broken) {
      return image->broken ? WII_FS_EUNKNOWN : WII_FS_EINVAL;
   }
   release_contents(image, &image->state.nodes[node]);
   image->state.nodes[node].dirty = true;
   touch(image, node);
   return WII_FS_OK;
}

int32_t
wii_nand_image_check(wii_nand_image *image, uint32_t *first)
{
   int32_t damaged = 0;
   for (uint32_t i = 0; i < node_count(&image->state); i++) {
      const image_node *node = &image->state.nodes[i];
      for (uint32_t j = 0; j < blocks_of(node->size); j++) {
         if (!hold(image, node->data[j]) && damaged++ == 0 && first) {
            *first = i;
         }
      }
   }
   return damaged;
}

void
wii_nand_image_usage(const wii_nand_image *image, uint32_t *used, uint32_t *available)
{
   uint32_t in_use = 0;
   uint32_t kept = 0;
   for (uint32_t i = FIRST_FREE; i < image->state.total; i++) {
      const bool now = set_has(&image->state.used, i);
      in_use += now;
      kept += now || set_has(&image->committed, i) || set_has(&image->previous, i);
   }
   *used = in_use;
   *available = MAX_BLOCKS - FIRST_FREE - kept;
}
