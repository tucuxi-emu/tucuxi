/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/channel_icon.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH ((int) WII_CHANNEL_ICON_WIDTH)
#define HEIGHT ((int) WII_CHANNEL_ICON_HEIGHT)

/* Limits that no real icon comes near. */
#define MOST_UNPACKED (4u << 20)
#define MOST_SIDE 1024u
#define MOST_TEXTURES 64u
#define MOST_MATERIALS 128u
#define MOST_DEPTH 16u
#define MOST_PANES 512u

/* Moments of the animation that are compared. */
#define MOMENTS 16u

/* ---- Bytes ------------------------------------------------------------ */

typedef struct bytes
{
   const uint8_t *data;
   size_t size;
} bytes;

static bool
has(bytes b, size_t at, size_t size)
{
   return at <= b.size && size <= b.size - at;
}

static uint32_t
be16(const uint8_t *p)
{
   return (uint32_t) p[0] << 8 | p[1];
}

static uint32_t
be32(const uint8_t *p)
{
   return be16(p) << 16 | be16(p + 2);
}

/* A number that is sure to be finite and of a sensible size. */
static float
be_float(const uint8_t *p)
{
   const uint32_t raw = be32(p);
   float value;
   memcpy(&value, &raw, sizeof(value));
   return value > -1.0e5f && value < 1.0e5f ? value : 0.0f;
}

static bytes
part(bytes b, size_t at, size_t size)
{
   const bytes nothing = { NULL, 0 };
   return has(b, at, size) ? (bytes) { b.data + at, size } : nothing;
}

/* A name that ends within the bytes, or an empty one. */
static const char *
name_at(bytes b, size_t at)
{
   return at < b.size && memchr(b.data + at, 0, b.size - at) ? (const char *) b.data + at : "";
}

/* ---- U8 archives ------------------------------------------------------ */

static bool
same_name(const char *a, const char *b)
{
   for (;; a++, b++) {
      const char x = *a >= 'A' && *a <= 'Z' ? (char) (*a + 32) : *a;
      const char y = *b >= 'A' && *b <= 'Z' ? (char) (*b + 32) : *b;
      if (x != y) {
         return false;
      }
      if (x == '\0') {
         return true;
      }
   }
}

static bool
ends_with(const char *name, const char *end)
{
   const size_t length = strlen(name);
   const size_t tail = strlen(end);
   return length >= tail && same_name(name + length - tail, end);
}

/* The first file whose name ends like this. Folders do not matter: names in an
 * icon are unique. */
static bytes
find_file(bytes archive, const char *end)
{
   const bytes nothing = { NULL, 0 };
   if (!has(archive, 0, 0x20) || be32(archive.data) != 0x55AA382Du) {
      return nothing;
   }
   const uint32_t root = be32(archive.data + 4);
   if (!has(archive, root, 12)) {
      return nothing;
   }
   const uint32_t count = be32(archive.data + root + 8);
   if (count > archive.size / 12u || !has(archive, root, (size_t) count * 12u)) {
      return nothing;
   }
   const size_t names = root + (size_t) count * 12u;
   for (uint32_t i = 1; i < count; i++) {
      const uint8_t *node = archive.data + root + (size_t) i * 12u;
      if (node[0] == 0 &&
          ends_with(name_at(archive, names + (be32(node) & 0xFFFFFFu)), end)) {
         return part(archive, be32(node + 4), be32(node + 8));
      }
   }
   return nothing;
}

/* ---- LZ77 ------------------------------------------------------------- */

/* The caller frees the result. */
static uint8_t *
unpack(bytes in, size_t *size)
{
   if (has(in, 0, 8) && memcmp(in.data, "LZ77", 4) == 0) {
      in = part(in, 4, in.size - 4u);
      if (in.data[0] != 0x10) {
         return NULL;
      }
   }
   if (!has(in, 0, 4)) {
      return NULL;
   }
   if (in.data[0] != 0x10) { /* not packed */
      uint8_t *copy = in.size <= MOST_UNPACKED ? malloc(in.size) : NULL;
      if (copy) {
         memcpy(copy, in.data, in.size);
         *size = in.size;
      }
      return copy;
   }
   const size_t length =
      (size_t) in.data[1] | (size_t) in.data[2] << 8 | (size_t) in.data[3] << 16;
   uint8_t *out = length > 0 && length <= MOST_UNPACKED ? malloc(length) : NULL;
   size_t at = 4;
   size_t used = 0;
   while (out && used < length) {
      if (at >= in.size) {
         break;
      }
      const uint8_t flags = in.data[at++];
      for (unsigned bit = 0x80u; bit != 0 && used < length; bit >>= 1) {
         if ((flags & bit) == 0) {
            if (at >= in.size) {
               goto broken;
            }
            out[used++] = in.data[at++];
            continue;
         }
         if (!has(in, at, 2)) {
            goto broken;
         }
         const uint32_t code = be16(in.data + at);
         const size_t back = (code & 0xFFFu) + 1u;
         at += 2;
         if (back > used) {
            goto broken;
         }
         for (unsigned n = (code >> 12) + 3u; n > 0 && used < length; n--, used++) {
            out[used] = out[used - back];
         }
      }
   }
   if (used == length) {
      *size = length;
      return out;
   }
broken:
   free(out);
   return NULL;
}

/* ---- Textures --------------------------------------------------------- */

typedef struct texture
{
   uint32_t width;
   uint32_t height;
   uint8_t *rgba; /* NULL if it could not be read */
} texture;

static uint8_t
widen(uint32_t value, unsigned bits)
{
   value &= (1u << bits) - 1u;
   return (uint8_t) (value * 255u / ((1u << bits) - 1u));
}

static void
set(uint8_t *out, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
   out[0] = r;
   out[1] = g;
   out[2] = b;
   out[3] = a;
}

static void
from_rgb565(uint8_t *out, uint32_t v)
{
   set(out, widen(v >> 11, 5), widen(v >> 5, 6), widen(v, 5), 255);
}

static void
from_rgb5a3(uint8_t *out, uint32_t v)
{
   if ((v & 0x8000u) != 0) {
      set(out, widen(v >> 10, 5), widen(v >> 5, 5), widen(v, 5), 255);
   } else {
      set(out, widen(v >> 8, 4), widen(v >> 4, 4), widen(v, 4), widen(v >> 12, 3));
   }
}

static void
from_ia8(uint8_t *out, uint32_t v)
{
   const uint8_t light = (uint8_t) v;
   set(out, light, light, light, (uint8_t) (v >> 8));
}

static void
from_palette(uint8_t *out, bytes palette, uint32_t format, uint32_t index)
{
   const uint32_t v = has(palette, index * 2u, 2) ? be16(palette.data + index * 2u) : 0;
   if (format == 0) {
      from_ia8(out, v);
   } else if (format == 1) {
      from_rgb565(out, v);
   } else {
      from_rgb5a3(out, v);
   }
}

/* The four colours of a CMPR piece, then the one of a texel. */
static void
from_cmpr(uint8_t *out, const uint8_t *piece, unsigned texel)
{
   uint8_t colors[4][4];
   const uint32_t a = be16(piece);
   const uint32_t b = be16(piece + 2);
   from_rgb565(colors[0], a);
   from_rgb565(colors[1], b);
   for (unsigned i = 0; i < 3u; i++) {
      const unsigned x = colors[0][i];
      const unsigned y = colors[1][i];
      colors[2][i] = (uint8_t) (a > b ? (2u * x + y) / 3u : (x + y) / 2u);
      colors[3][i] = (uint8_t) (a > b ? (x + 2u * y) / 3u : (x + y) / 2u);
   }
   colors[2][3] = 255;
   colors[3][3] = a > b ? 255 : 0;
   memcpy(out, colors[be32(piece + 4) >> (30u - 2u * texel) & 3u], 4);
}

/* The first picture of a TPL file. */
static texture
read_texture(bytes tpl)
{
   /* Per format: a tile's size, and its bytes. */
   static const struct
   {
      uint8_t width, height, bytes;
   } tiles[15] = {
      [0] = { 8, 8, 32 }, [1] = { 8, 4, 32 },  [2] = { 8, 4, 32 }, [3] = { 4, 4, 32 },
      [4] = { 4, 4, 32 }, [5] = { 4, 4, 32 },  [6] = { 4, 4, 64 }, [8] = { 8, 8, 32 },
      [9] = { 8, 4, 32 }, [10] = { 4, 4, 32 }, [14] = { 8, 8, 32 },
   };
   texture made = { 0, 0, NULL };
   if (!has(tpl, 0, 12) || be32(tpl.data) != 0x0020AF30u || be32(tpl.data + 4) == 0) {
      return made;
   }
   const uint32_t table = be32(tpl.data + 8);
   if (!has(tpl, table, 8)) {
      return made;
   }
   const uint32_t image = be32(tpl.data + table);
   const uint32_t colors = be32(tpl.data + table + 4);
   if (!has(tpl, image, 12)) {
      return made;
   }
   made.height = be16(tpl.data + image);
   made.width = be16(tpl.data + image + 2);
   const uint32_t format = be32(tpl.data + image + 4);
   if (format >= 15u || tiles[format].width == 0 || made.width == 0 || made.height == 0 ||
       made.width > MOST_SIDE || made.height > MOST_SIDE) {
      return made;
   }
   bytes palette = { NULL, 0 };
   uint32_t palette_format = 0;
   if (format >= 8u && format <= 10u) {
      if (colors == 0 || !has(tpl, colors, 12)) {
         return made;
      }
      palette = part(tpl, be32(tpl.data + colors + 8), be16(tpl.data + colors) * 2u);
      palette_format = be32(tpl.data + colors + 4);
   }
   const uint32_t tile_width = tiles[format].width;
   const uint32_t tile_height = tiles[format].height;
   const uint32_t columns = (made.width + tile_width - 1u) / tile_width;
   const uint32_t rows = (made.height + tile_height - 1u) / tile_height;
   const bytes data = part(tpl, be32(tpl.data + image + 8),
                           (size_t) columns * rows * tiles[format].bytes);
   made.rgba = data.data ? malloc((size_t) made.width * made.height * 4u) : NULL;
   if (!made.rgba) {
      return made;
   }
   for (uint32_t y = 0; y < made.height; y++) {
      for (uint32_t x = 0; x < made.width; x++) {
         const uint8_t *tile = data.data + (size_t) (y / tile_height * columns + x / tile_width) *
                                              tiles[format].bytes;
         const uint32_t tx = x % tile_width;
         const uint32_t ty = y % tile_height;
         const uint32_t at = ty * tile_width + tx;
         uint8_t *out = made.rgba + ((size_t) y * made.width + x) * 4u;
         const uint32_t nibble = tile[(at / 2u) % 32u] >> (at % 2u == 0 ? 4 : 0) & 15u;
         switch (format) {
         case 0:
            memset(out, widen(nibble, 4), 4);
            break;
         case 1:
            memset(out, tile[at], 4);
            break;
         case 2:
            memset(out, widen(tile[at], 4), 3);
            out[3] = widen((uint32_t) tile[at] >> 4, 4);
            break;
         case 3:
            from_ia8(out, be16(tile + at * 2u));
            break;
         case 4:
            from_rgb565(out, be16(tile + at * 2u));
            break;
         case 5:
            from_rgb5a3(out, be16(tile + at * 2u));
            break;
         case 6:
            set(out, tile[at * 2u + 1u], tile[at * 2u + 32u], tile[at * 2u + 33u], tile[at * 2u]);
            break;
         case 8:
            from_palette(out, palette, palette_format, nibble);
            break;
         case 9:
            from_palette(out, palette, palette_format, tile[at]);
            break;
         case 10:
            from_palette(out, palette, palette_format, be16(tile + at * 2u) & 0x3FFFu);
            break;
         default: /* CMPR: four pieces of 4x4 */
            from_cmpr(out, tile + (ty / 4u * 2u + tx / 4u) * 8u, ty % 4u * 4u + tx % 4u);
            break;
         }
      }
   }
   return made;
}

/* ---- The animation ---------------------------------------------------- */

typedef enum target_group
{
   GROUP_PLACE = 0x524C5041,   /* RLPA */
   GROUP_VISIBLE = 0x524C5649, /* RLVI */
   GROUP_COLOR = 0x524C5643,   /* RLVC */
   GROUP_TEXTURE_PLACE = 0x524C5453, /* RLTS */
   GROUP_TEXTURE = 0x524C5450, /* RLTP */
   GROUP_MATERIAL = 0x524C4D43 /* RLMC */
} target_group;

typedef struct animation
{
   bytes data; /* its pai1 section; none without an animation */
   uint32_t frames;
   float frame; /* the moment that is drawn */
} animation;

/* The value of a curve at a moment. */
static bool
curve_value(const animation *animation, size_t entry, float *value)
{
   const bytes data = animation->data;
   const uint32_t type = data.data[entry + 2u];
   const uint32_t count = be16(data.data + entry + 4u);
   const size_t keys = entry + be32(data.data + entry + 8u);
   const size_t size = type == 2u ? 12u : 8u;
   if (count == 0 || (type != 1u && type != 2u) || keys < entry ||
       !has(data, keys, count * size)) {
      return false;
   }
   uint32_t next = 0;
   while (next < count && be_float(data.data + keys + next * size) <= animation->frame) {
      next++;
   }
   const uint8_t *before = data.data + keys + (next > 0 ? next - 1u : 0u) * size;
   if (type == 1u) {
      *value = (float) be16(before + 4);
      return true;
   }
   *value = be_float(before + 4);
   if (next == 0 || next == count) {
      return true;
   }
   /* A cubic curve from one key to the next, with a slope at each. */
   const uint8_t *after = data.data + keys + next * size;
   const float length = be_float(after) - be_float(before);
   if (length <= 0.0f) {
      return true;
   }
   const float t = (animation->frame - be_float(before)) / length;
   const float rest = be_float(after + 4) - *value;
   const float out = be_float(before + 8) * length;
   const float in = be_float(after + 8) * length;
   *value += t * (out + t * (3.0f * rest - 2.0f * out - in + t * (out + in - 2.0f * rest)));
   return true;
}

/* What the animation makes of a value of a pane or a material; unchanged if it
 * has no curve for it. */
static bool
animate(const animation *animation, const char *name, size_t name_size, bool material,
        target_group group, unsigned index, unsigned target, float *value)
{
   const bytes data = animation->data;
   if (!data.data) {
      return false;
   }
   const uint32_t count = be16(data.data + 14);
   const size_t table = be32(data.data + 16);
   if (!has(data, table, count * 4u)) {
      return false;
   }
   for (uint32_t i = 0; i < count; i++) {
      const size_t at = be32(data.data + table + i * 4u);
      if (!has(data, at, 24) || strncmp((const char *) data.data + at, name, name_size) != 0 ||
          (data.data[at + 21u] != 0) != material) {
         continue;
      }
      const uint32_t tags = data.data[at + 20u];
      for (uint32_t j = 0; j < tags && has(data, at + 24u, (j + 1u) * 4u); j++) {
         const size_t tag = at + be32(data.data + at + 24u + j * 4u);
         if (!has(data, tag, 8) || be32(data.data + tag) != (uint32_t) group) {
            continue;
         }
         const uint32_t entries = data.data[tag + 4u];
         for (uint32_t k = 0; k < entries && has(data, tag + 8u, (k + 1u) * 4u); k++) {
            const size_t entry = tag + be32(data.data + tag + 8u + k * 4u);
            if (has(data, entry, 12) && data.data[entry] == index &&
                data.data[entry + 1u] == target) {
               return curve_value(animation, entry, value);
            }
         }
      }
   }
   return false;
}

/* The next section of a layout or an animation at @p at. */
static bool
next_section(bytes file, size_t *at, uint32_t *kind, bytes *section)
{
   if (!has(file, *at, 8)) {
      return false;
   }
   const uint32_t size = be32(file.data + *at + 4u);
   *kind = be32(file.data + *at);
   *section = part(file, *at, size);
   *at += size;
   return size >= 8u && section->data;
}

static animation
read_animation(bytes file)
{
   animation made = { { NULL, 0 }, 1, 0.0f };
   if (!has(file, 0, 16) || be32(file.data) != 0x524C414Eu) { /* RLAN */
      return made;
   }
   size_t at = be16(file.data + 12);
   uint32_t kind;
   bytes section;
   while (at >= 16u && next_section(file, &at, &kind, &section)) {
      if (kind == 0x70616931u && section.size >= 20u) { /* pai1 */
         made.data = section;
         made.frames = be16(section.data + 8);
      }
   }
   return made;
}

/* ---- The layout ------------------------------------------------------- */

/* x' = a x + b y + c, y' = d x + e y + f */
typedef struct transform
{
   float a, b, c, d, e, f;
} transform;

static transform
combine(const transform *o, const transform *i)
{
   return (transform) { o->a * i->a + o->b * i->d, o->a * i->b + o->b * i->e,
                        o->a * i->c + o->b * i->f + o->c, o->d * i->a + o->e * i->d,
                        o->d * i->b + o->e * i->e, o->d * i->c + o->e * i->f + o->f };
}

/* What a pane hands down to those inside it. */
typedef struct surroundings
{
   transform place;
   float alpha;
   bool visible;
} surroundings;

typedef struct layout
{
   bytes file;
   bytes archive;
   bytes texture_names; /* the txl1 section */
   uint32_t texture_count;
   texture textures[MOST_TEXTURES];
   bytes materials[MOST_MATERIALS]; /* each to the end of its section */
   uint32_t material_count;
   /* Textures that only the animation names, in the order of its list. */
   texture swapped[MOST_TEXTURES];
   uint32_t swapped_count;
   animation animation;
} layout;

static texture
load_named(bytes archive, const char *name)
{
   const texture nothing = { 0, 0, NULL };
   return name[0] != '\0' ? read_texture(find_file(archive, name)) : nothing;
}

static void
read_textures(layout *layout, bytes section)
{
   if (section.size < 12u) {
      return;
   }
   const uint32_t count = be16(section.data + 8);
   for (uint32_t i = 0; i < count && i < MOST_TEXTURES && has(section, 12, (i + 1u) * 8u); i++) {
      const char *name = name_at(section, 12u + (size_t) be32(section.data + 12u + i * 8u));
      layout->textures[i] = load_named(layout->archive, name);
      layout->texture_count = i + 1u;
   }
}

static void
read_materials(layout *layout, bytes section)
{
   if (section.size < 12u) {
      return;
   }
   const uint32_t count = be16(section.data + 8);
   for (uint32_t i = 0; i < count && i < MOST_MATERIALS && has(section, 12, (i + 1u) * 4u); i++) {
      const size_t at = be32(section.data + 12u + i * 4u);
      if (has(section, at, 0x40)) {
         layout->materials[i] = part(section, at, section.size - at);
      }
      layout->material_count = i + 1u;
   }
}

static void
read_swapped(layout *layout)
{
   const bytes data = layout->animation.data;
   if (!data.data) {
      return;
   }
   const uint32_t count = be16(data.data + 12);
   for (uint32_t i = 0; i < count && i < MOST_TEXTURES && has(data, 20, (i + 1u) * 4u); i++) {
      layout->swapped[i] =
         load_named(layout->archive, name_at(data, 20u + (size_t) be32(data.data + 20u + i * 4u)));
      layout->swapped_count = i + 1u;
   }
}

/* Where a coordinate outside a texture ends up. */
static int
wrap(int at, int size, uint32_t mode)
{
   if (mode == 1u) { /* repeated */
      at %= size;
      return at < 0 ? at + size : at;
   }
   if (mode == 2u) { /* mirrored */
      at %= 2 * size;
      at = at < 0 ? at + 2 * size : at;
      return at < size ? at : 2 * size - 1 - at;
   }
   return at < 0 ? 0 : at >= size ? size - 1 : at;
}

static void
sample(const texture *texture, float u, float v, uint32_t wrap_u, uint32_t wrap_v, float out[4])
{
   const int width = (int) texture->width;
   const int height = (int) texture->height;
   const float x = u * (float) width - 0.5f;
   const float y = v * (float) height - 0.5f;
   if (!(fabsf(x) < 1.0e6f) || !(fabsf(y) < 1.0e6f)) {
      memset(out, 0, 4u * sizeof(*out));
      return;
   }
   const int x0 = (int) floorf(x);
   const int y0 = (int) floorf(y);
   const float fx = x - (float) x0;
   const float fy = y - (float) y0;
   const int left = wrap(x0, width, wrap_u);
   const int right = wrap(x0 + 1, width, wrap_u);
   const uint8_t *top = texture->rgba + (size_t) wrap(y0, height, wrap_v) * texture->width * 4u;
   const uint8_t *low = texture->rgba + (size_t) wrap(y0 + 1, height, wrap_v) * texture->width * 4u;
   for (int c = 0; c < 4; c++) {
      const float a = (float) top[left * 4 + c] * (1.0f - fx) + (float) top[right * 4 + c] * fx;
      const float b = (float) low[left * 4 + c] * (1.0f - fx) + (float) low[right * 4 + c] * fx;
      out[c] = (a * (1.0f - fy) + b * fy) / 255.0f;
   }
}

/* What a picture's material makes of it. */
typedef struct surface
{
   const texture *texture; /* NULL: a plain colour */
   uint32_t wrap_u, wrap_v;
   transform place;  /* of the texture */
   float black[4];   /* what a texture's 0 and 1 become */
   float white[4];
} surface;

static float
unit(float value)
{
   return value > 0.0f ? (value < 1.0f ? value : 1.0f) : 0.0f; /* also for NaN */
}

static bool
read_surface(const layout *layout, uint32_t index, surface *made)
{
   if (index >= layout->material_count || !layout->materials[index].data) {
      return false;
   }
   const bytes data = layout->materials[index];
   const animation *animation = &layout->animation;
   const char *name = (const char *) data.data;
   const uint32_t flags = be32(data.data + 0x3C);
   const uint32_t maps = flags & 15u;
   const uint32_t places = flags >> 4 & 15u;
   memset(made, 0, sizeof(*made));
   made->place = (transform) { 1, 0, 0, 0, 1, 0 };
   for (unsigned i = 0; i < 4u; i++) {
      float black = (float) (int16_t) be16(data.data + 0x14 + i * 2u);
      float white = (float) (int16_t) be16(data.data + 0x1C + i * 2u);
      (void) animate(animation, name, 20, true, GROUP_MATERIAL, 0, 4u + i, &black);
      (void) animate(animation, name, 20, true, GROUP_MATERIAL, 0, 8u + i, &white);
      made->black[i] = unit(black / 255.0f);
      made->white[i] = unit(white / 255.0f);
   }
   if (maps == 0) {
      return true;
   }
   if (!has(data, 0x40, maps * 4u)) {
      return false;
   }
   const uint32_t number = be16(data.data + 0x40);
   made->texture = number < layout->texture_count ? &layout->textures[number] : NULL;
   made->wrap_u = data.data[0x42];
   made->wrap_v = data.data[0x43];
   float swapped;
   if (animate(animation, name, 20, true, GROUP_TEXTURE, 0, 0, &swapped) &&
       swapped < (float) layout->swapped_count) {
      made->texture = &layout->swapped[(uint32_t) swapped];
   }
   if (places > 0 && has(data, 0x40u + maps * 4u, 20)) {
      float v[5]; /* place, turn and size */
      for (unsigned i = 0; i < 5u; i++) {
         v[i] = be_float(data.data + 0x40u + maps * 4u + i * 4u);
         (void) animate(animation, name, 20, true, GROUP_TEXTURE_PLACE, 0, i, &v[i]);
      }
      const float turn = v[2] * 0.017453293f;
      const float c = cosf(turn);
      const float s = sinf(turn);
      /* Turned and sized around the middle. */
      made->place = (transform) { c * v[3], -s * v[4], 0, s * v[3], c * v[4], 0 };
      made->place.c = 0.5f + v[0] - 0.5f * (made->place.a + made->place.b);
      made->place.f = 0.5f + v[1] - 0.5f * (made->place.d + made->place.e);
   }
   return made->texture && made->texture->rgba;
}

/* Draw a rectangle; its place is from (0,0) to (1,1), y down. */
static void
draw_picture(float *picture, const surface *surface, const transform *place, const float uv[8],
             const float colors[4][4])
{
   const float determinant = place->a * place->e - place->b * place->d;
   if (!(fabsf(determinant) > 1.0e-3f)) {
      return;
   }
   float left = place->c;
   float right = place->c;
   float top = place->f;
   float bottom = place->f;
   for (unsigned i = 1; i < 4u; i++) {
      const float x = place->c + (i & 1u ? place->a : 0.0f) + (i & 2u ? place->b : 0.0f);
      const float y = place->f + (i & 1u ? place->d : 0.0f) + (i & 2u ? place->e : 0.0f);
      left = fminf(left, x);
      right = fmaxf(right, x);
      top = fminf(top, y);
      bottom = fmaxf(bottom, y);
   }
   const int x0 = (int) floorf(fmaxf(left, 0.0f));
   const int y0 = (int) floorf(fmaxf(top, 0.0f));
   const int x1 = (int) ceilf(fminf(right, (float) WIDTH));
   const int y1 = (int) ceilf(fminf(bottom, (float) HEIGHT));
   for (int y = y0; y < y1; y++) {
      for (int x = x0; x < x1; x++) {
         const float px = (float) x + 0.5f - place->c;
         const float py = (float) y + 0.5f - place->f;
         const float s = (place->e * px - place->b * py) / determinant;
         const float t = (place->a * py - place->d * px) / determinant;
         if (!(s >= 0.0f && s < 1.0f && t >= 0.0f && t < 1.0f)) {
            continue;
         }
         const float weight[4] = { (1.0f - s) * (1.0f - t), s * (1.0f - t), (1.0f - s) * t,
                                   s * t };
         float texel[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
         if (surface->texture) {
            float u = 0.0f;
            float v = 0.0f;
            for (unsigned i = 0; i < 4u; i++) {
               u += uv[i * 2u] * weight[i];
               v += uv[i * 2u + 1u] * weight[i];
            }
            const transform *p = &surface->place;
            sample(surface->texture, p->a * u + p->b * v + p->c, p->d * u + p->e * v + p->f,
                   surface->wrap_u, surface->wrap_v, texel);
         }
         float color[4];
         for (unsigned c = 0; c < 4u; c++) {
            color[c] = surface->black[c] + (surface->white[c] - surface->black[c]) * texel[c];
            float shade = 0.0f;
            for (unsigned i = 0; i < 4u; i++) {
               shade += colors[i][c] * weight[i];
            }
            color[c] *= shade;
         }
         float *out = picture + (y * WIDTH + x) * 3;
         for (unsigned c = 0; c < 3u; c++) {
            out[c] += (color[c] - out[c]) * color[3];
         }
      }
   }
}

/* Place a pane in what is around it, and draw it if it is a picture. */
static surroundings
draw_pane(const layout *layout, float *picture, bytes section, const surroundings *around,
          bool is_picture)
{
   const animation *animation = &layout->animation;
   const char *name = (const char *) section.data + 12;
   const uint32_t flags = section.data[8];
   const uint32_t origin = section.data[9] % 9u;
   float v[10]; /* place, turns, size and extent */
   for (unsigned i = 0; i < 10u; i++) {
      v[i] = be_float(section.data + 36u + i * 4u);
      (void) animate(animation, name, 16, false, GROUP_PLACE, 0, i, &v[i]);
   }
   float visible = (float) (flags & 1u);
   float alpha = section.data[10];
   (void) animate(animation, name, 16, false, GROUP_VISIBLE, 0, 0, &visible);
   (void) animate(animation, name, 16, false, GROUP_COLOR, 0, 16, &alpha);
   alpha = unit(alpha / 255.0f) * around->alpha;

   /* Up is positive in a layout. A turn around x or y makes it narrower. */
   const float turn = v[5] * 0.017453293f;
   const float sx = v[6] * cosf(v[4] * 0.017453293f);
   const float sy = v[7] * cosf(v[3] * 0.017453293f);
   const transform own = { cosf(turn) * sx, sinf(turn) * sy,  v[0],
                           -sinf(turn) * sx, cosf(turn) * sy, -v[1] };
   surroundings inside = { combine(&around->place, &own), around->alpha,
                           around->visible && visible != 0.0f };

   if (is_picture && inside.visible && alpha > 0.0f && section.size >= 0x60u) {
      const uint32_t material = be16(section.data + 0x5C);
      float uv[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
      float colors[4][4];
      surface surface;
      if (section.data[0x5E] > 0 && has(section, 0x60, 32)) {
         for (unsigned i = 0; i < 8u; i++) {
            uv[i] = be_float(section.data + 0x60u + i * 4u);
         }
      }
      for (unsigned i = 0; i < 16u; i++) {
         float value = section.data[0x4Cu + i];
         (void) animate(animation, name, 16, false, GROUP_COLOR, 0, i, &value);
         colors[i / 4u][i % 4u] = unit(value / 255.0f) * (i % 4u == 3u ? alpha : 1.0f);
      }
      if (read_surface(layout, material, &surface)) {
         const transform extent = { v[8], 0, -v[8] * (float) (origin % 3u) * 0.5f,
                                    0, v[9], -v[9] * (float) (origin / 3u) * 0.5f };
         const transform place = combine(&inside.place, &extent);
         draw_picture(picture, &surface, &place, uv, (const float (*)[4]) colors);
      }
   }
   if ((flags & 2u) != 0) { /* those inside fade with it */
      inside.alpha = alpha;
   }
   return inside;
}

static void
draw_layout(const layout *layout, float *picture)
{
   surroundings around[MOST_DEPTH];
   unsigned depth = 0;
   unsigned panes = 0;
   around[0] = (surroundings) { { 1, 0, (float) WIDTH * 0.5f, 0, 1, (float) HEIGHT * 0.5f }, 1.0f,
                                true };
   surroundings last = around[0];
   memset(picture, 0, (size_t) (WIDTH * HEIGHT * 3) * sizeof(*picture));

   size_t at = be16(layout->file.data + 12);
   uint32_t kind;
   bytes section;
   while (next_section(layout->file, &at, &kind, &section)) {
      switch (kind) {
      case 0x70617331u: /* pas1: the next are inside the last one */
         if (depth + 1u == MOST_DEPTH) {
            return;
         }
         around[++depth] = last;
         break;
      case 0x70616531u: /* pae1 */
         if (depth == 0) {
            return;
         }
         last = around[depth--];
         break;
      case 0x70616E31u: /* pan1 */
      case 0x626E6431u: /* bnd1 */
      case 0x77696E31u: /* wnd1 */
      case 0x74787431u: /* txt1 */
      case 0x70696331u: /* pic1 */
         if (section.size < 0x4Cu || ++panes > MOST_PANES) {
            return;
         }
         last = draw_pane(layout, picture, section, &around[depth], kind == 0x70696331u);
         break;
      default:
         break;
      }
   }
}

/* How much a picture looks like one of a title: what there is to see is in the
 * middle, and the edges are calm. A scene has as much everywhere, and a title
 * that is fading in has less. */
static float
title_score(const float *picture)
{
   float inner = 0.0f;
   float outer = 0.0f;
   unsigned inner_count = 0;
   unsigned outer_count = 0;
   for (int y = 0; y + 1 < HEIGHT; y++) {
      for (int x = 0; x + 1 < WIDTH; x++) {
         const float *p = picture + (y * WIDTH + x) * 3;
         float change = 0.0f;
         for (int c = 0; c < 3; c++) {
            change += fabsf(p[c] - p[3 + c]) + fabsf(p[c] - p[WIDTH * 3 + c]);
         }
         if (x >= WIDTH / 8 && x < WIDTH * 7 / 8 && y >= HEIGHT / 6 && y < HEIGHT * 5 / 6) {
            inner += change;
            inner_count++;
         } else {
            outer += change;
            outer_count++;
         }
      }
   }
   return inner / (float) inner_count - 2.0f * outer / (float) outer_count;
}

static bool
is_empty(const float *picture)
{
   for (int i = 3; i < WIDTH * HEIGHT * 3; i++) {
      if (fabsf(picture[i] - picture[i % 3]) > 0.02f) {
         return false;
      }
   }
   return true;
}

static bool
draw_archive(layout *layout, uint8_t *rgba)
{
   layout->file = find_file(layout->archive, ".brlyt");
   if (!has(layout->file, 0, 16) || be32(layout->file.data) != 0x524C5954u || /* RLYT */
       be16(layout->file.data + 12) < 16u) {
      return false;
   }
   layout->animation = read_animation(find_file(layout->archive, ".brlan"));
   size_t at = be16(layout->file.data + 12);
   uint32_t kind;
   bytes section;
   while (next_section(layout->file, &at, &kind, &section)) {
      if (kind == 0x74786C31u && layout->texture_count == 0) { /* txl1 */
         read_textures(layout, section);
      } else if (kind == 0x6D617431u && layout->material_count == 0) { /* mat1 */
         read_materials(layout, section);
      }
   }
   read_swapped(layout);

   const size_t values = (size_t) (WIDTH * HEIGHT * 3);
   float *now = malloc(2u * values * sizeof(*now));
   if (!now) {
      return false;
   }
   float *best = now + values;
   bool found = false; /* a picture of one colour is none */
   float most = 0.0f;
   const uint32_t frames = layout->animation.frames;
   const uint32_t moments = !layout->animation.data.data || frames < 2u ? 1u : MOMENTS;
   for (uint32_t i = 0; i < moments; i++) {
      layout->animation.frame = (float) (frames * i / moments);
      draw_layout(layout, now);
      if (is_empty(now)) {
         continue;
      }
      const float score = title_score(now);
      if (!found || score > most + 0.002f) { /* the first of those that are as good */
         found = true;
         most = score;
         memcpy(best, now, values * sizeof(*now));
      }
   }
   for (size_t i = 0; found && i < values / 3u; i++) {
      for (unsigned c = 0; c < 3u; c++) {
         rgba[i * 4u + c] = (uint8_t) (unit(best[i * 3u + c]) * 255.0f + 0.5f);
      }
      rgba[i * 4u + 3u] = 255;
   }
   free(now);
   return found;
}

bool
wii_channel_icon_draw(const uint8_t *content, size_t size, uint8_t rgba[WII_CHANNEL_ICON_BYTES])
{
   const bytes file = { content, size };
   if (!content || !rgba) {
      return false;
   }
   /* The archive comes after the header with the names. */
   bytes banner = { NULL, 0 };
   for (size_t at = 0; at <= 0x800u && has(file, at, 0x20) && !banner.data; at += 0x40u) {
      if (be32(content + at) == 0x55AA382Du) {
         banner = part(file, at, size - at);
      }
   }
   bytes icon = find_file(banner, "icon.bin");
   if (has(icon, 0, 32) && memcmp(icon.data, "IMD5", 4) == 0) {
      icon = part(icon, 32, icon.size - 32u);
   }
   size_t length = 0;
   uint8_t *unpacked = unpack(icon, &length);
   layout *made = calloc(1, sizeof(*made));
   bool drawn = false;
   if (unpacked && made) {
      made->archive = (bytes) { unpacked, length };
      drawn = draw_archive(made, rgba);
      for (uint32_t i = 0; i < MOST_TEXTURES; i++) {
         free(made->textures[i].rgba);
         free(made->swapped[i].rgba);
      }
   }
   free(made);
   free(unpacked);
   return drawn;
}
