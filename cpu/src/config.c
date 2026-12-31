/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/config.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The names of an enum's values, in its order. */
typedef struct value_names
{
   const char *const *name;
   unsigned count;
} value_names;

static const char *const s_switch[2] = {"off", "on"};

static const char *const s_corners[WII_OVERLAY_CORNERS] = {
   [WII_OVERLAY_TOP_LEFT] = "top_left",
   [WII_OVERLAY_TOP_RIGHT] = "top_right",
   [WII_OVERLAY_BOTTOM_LEFT] = "bottom_left",
   [WII_OVERLAY_BOTTOM_RIGHT] = "bottom_right",
};

static const char *const s_screens[WII_OVERLAY_SCREENS] = {
   [WII_OVERLAY_BOTH] = "both",
   [WII_OVERLAY_TV] = "tv",
   [WII_OVERLAY_GAMEPAD] = "gamepad",
};

static const char *const s_orientations[WII_PAD_ORIENTATION_COUNT] = {
   [WII_PAD_UPRIGHT] = "upright",
   [WII_PAD_SIDEWAYS] = "sideways",
};

static const char *const s_stick_uses[WII_PAD_STICK_USE_COUNT] = {
   [WII_PAD_STICK_NONE] = "none",
   [WII_PAD_STICK_NUNCHUK] = "nunchuk",
   [WII_PAD_STICK_DPAD] = "dpad",
};

static const char *const s_targets[WII_PAD_TARGET_COUNT] = {
   [WII_PAD_TARGET_NONE] = "none",
   [WII_PAD_TARGET_A] = "A",
   [WII_PAD_TARGET_B] = "B",
   [WII_PAD_TARGET_1] = "1",
   [WII_PAD_TARGET_2] = "2",
   [WII_PAD_TARGET_PLUS] = "plus",
   [WII_PAD_TARGET_MINUS] = "minus",
   [WII_PAD_TARGET_HOME] = "home",
   [WII_PAD_TARGET_UP] = "up",
   [WII_PAD_TARGET_DOWN] = "down",
   [WII_PAD_TARGET_LEFT] = "left",
   [WII_PAD_TARGET_RIGHT] = "right",
   [WII_PAD_TARGET_NUNCHUK_C] = "nunchuk_c",
   [WII_PAD_TARGET_NUNCHUK_Z] = "nunchuk_z",
};

/* The same as a menu shows them. */
static const char *const s_shown_switch[2] = {"Off", "On"};

static const char *const s_shown_corners[WII_OVERLAY_CORNERS] = {
   [WII_OVERLAY_TOP_LEFT] = "Top left",
   [WII_OVERLAY_TOP_RIGHT] = "Top right",
   [WII_OVERLAY_BOTTOM_LEFT] = "Bottom left",
   [WII_OVERLAY_BOTTOM_RIGHT] = "Bottom right",
};

static const char *const s_shown_screens[WII_OVERLAY_SCREENS] = {
   [WII_OVERLAY_BOTH] = "TV and GamePad",
   [WII_OVERLAY_TV] = "TV",
   [WII_OVERLAY_GAMEPAD] = "GamePad",
};

static const char *const s_shown_orientations[WII_PAD_ORIENTATION_COUNT] = {
   [WII_PAD_UPRIGHT] = "Upright",
   [WII_PAD_SIDEWAYS] = "Sideways",
};

static const char *const s_shown_stick_uses[WII_PAD_STICK_USE_COUNT] = {
   [WII_PAD_STICK_NONE] = "Nothing",
   [WII_PAD_STICK_NUNCHUK] = "Nunchuk stick",
   [WII_PAD_STICK_DPAD] = "D-pad",
};

static const char *const s_shown_targets[WII_PAD_TARGET_COUNT] = {
   [WII_PAD_TARGET_NONE] = "Nothing",
   [WII_PAD_TARGET_A] = "A",
   [WII_PAD_TARGET_B] = "B",
   [WII_PAD_TARGET_1] = "1",
   [WII_PAD_TARGET_2] = "2",
   [WII_PAD_TARGET_PLUS] = "+",
   [WII_PAD_TARGET_MINUS] = "-",
   [WII_PAD_TARGET_HOME] = "HOME",
   [WII_PAD_TARGET_UP] = "Up",
   [WII_PAD_TARGET_DOWN] = "Down",
   [WII_PAD_TARGET_LEFT] = "Left",
   [WII_PAD_TARGET_RIGHT] = "Right",
   [WII_PAD_TARGET_NUNCHUK_C] = "Nunchuk C",
   [WII_PAD_TARGET_NUNCHUK_Z] = "Nunchuk Z",
};

/* The draw limits a menu offers; a file may have any number in the range. */
static const uint32_t s_draw_limits[] = {512u, 1024u, 2048u, 3072u, 4096u};
#define DRAW_LIMITS (sizeof(s_draw_limits) / sizeof(s_draw_limits[0]))

/* Every key, by section. Those of [overlay] are one per line and two of its
 * own; those of [gamepad] three of its own and one per button. */
enum
{
   KEY_DRAW_LIMIT = 0,
   KEY_OVERLAY,
   KEY_CORNER = KEY_OVERLAY + WII_OVERLAY_ITEMS,
   KEY_SCREENS,
   KEY_FRAME_DUMP,
   KEY_GAMEPAD,
   KEY_ORIENTATION = KEY_GAMEPAD,
   KEY_LEFT_STICK,
   KEY_RIGHT_STICK,
   KEY_BUTTONS,
   KEY_COUNT = KEY_BUTTONS + WII_PAD_BUTTON_COUNT
};

static const char *const s_keys[KEY_COUNT] = {
   [KEY_DRAW_LIMIT] = "draw_limit",
   [KEY_OVERLAY + WII_OVERLAY_FPS] = "fps",
   [KEY_OVERLAY + WII_OVERLAY_SPEED] = "speed",
   [KEY_OVERLAY + WII_OVERLAY_DRAWS] = "draws",
   [KEY_OVERLAY + WII_OVERLAY_VERTICES] = "vertices",
   [KEY_OVERLAY + WII_OVERLAY_TIME] = "time",
   [KEY_CORNER] = "corner",
   [KEY_SCREENS] = "screens",
   [KEY_FRAME_DUMP] = "frame_dump",
   [KEY_ORIENTATION] = "orientation",
   [KEY_LEFT_STICK] = "left_stick",
   [KEY_RIGHT_STICK] = "right_stick",
   [KEY_BUTTONS + WII_PAD_A] = "a",
   [KEY_BUTTONS + WII_PAD_B] = "b",
   [KEY_BUTTONS + WII_PAD_X] = "x",
   [KEY_BUTTONS + WII_PAD_Y] = "y",
   [KEY_BUTTONS + WII_PAD_L] = "l",
   [KEY_BUTTONS + WII_PAD_R] = "r",
   [KEY_BUTTONS + WII_PAD_ZL] = "zl",
   [KEY_BUTTONS + WII_PAD_ZR] = "zr",
   [KEY_BUTTONS + WII_PAD_PLUS] = "plus",
   [KEY_BUTTONS + WII_PAD_MINUS] = "minus",
   [KEY_BUTTONS + WII_PAD_TV] = "tv",
   [KEY_BUTTONS + WII_PAD_LEFT_STICK_CLICK] = "left_stick_click",
   [KEY_BUTTONS + WII_PAD_RIGHT_STICK_CLICK] = "right_stick_click",
};

static const char *const s_labels[KEY_COUNT] = {
   [KEY_DRAW_LIMIT] = "Draw limit",
   [KEY_OVERLAY + WII_OVERLAY_FPS] = "Frames per second",
   [KEY_OVERLAY + WII_OVERLAY_SPEED] = "Speed",
   [KEY_OVERLAY + WII_OVERLAY_DRAWS] = "Draws",
   [KEY_OVERLAY + WII_OVERLAY_VERTICES] = "Vertices",
   [KEY_OVERLAY + WII_OVERLAY_TIME] = "Where the time goes",
   [KEY_CORNER] = "Place",
   [KEY_SCREENS] = "Screens",
   [KEY_FRAME_DUMP] = "ZL + ZR + - saves a frame",
   [KEY_ORIENTATION] = "Wii Remote is held",
   [KEY_LEFT_STICK] = "Left stick moves",
   [KEY_RIGHT_STICK] = "Right stick moves",
   [KEY_BUTTONS + WII_PAD_A] = "A presses",
   [KEY_BUTTONS + WII_PAD_B] = "B presses",
   [KEY_BUTTONS + WII_PAD_X] = "X presses",
   [KEY_BUTTONS + WII_PAD_Y] = "Y presses",
   [KEY_BUTTONS + WII_PAD_L] = "L presses",
   [KEY_BUTTONS + WII_PAD_R] = "R presses",
   [KEY_BUTTONS + WII_PAD_ZL] = "ZL presses",
   [KEY_BUTTONS + WII_PAD_ZR] = "ZR presses",
   [KEY_BUTTONS + WII_PAD_PLUS] = "+ presses",
   [KEY_BUTTONS + WII_PAD_MINUS] = "- presses",
   [KEY_BUTTONS + WII_PAD_TV] = "TV presses",
   [KEY_BUTTONS + WII_PAD_LEFT_STICK_CLICK] = "Left stick click presses",
   [KEY_BUTTONS + WII_PAD_RIGHT_STICK_CLICK] = "Right stick click presses",
};

/* The sections, each a run of keys. */
typedef struct key_section
{
   const char *name;
   const char *heading; /* in a menu */
   unsigned first;
   unsigned end;
} key_section;

static const key_section s_sections[] = {
   {"graphics", "Graphics", KEY_DRAW_LIMIT, KEY_OVERLAY},
   {"overlay", "Debug overlay", KEY_OVERLAY, KEY_FRAME_DUMP},
   {"debug", "Debugging", KEY_FRAME_DUMP, KEY_GAMEPAD},
   {"gamepad", "GamePad", KEY_GAMEPAD, KEY_COUNT},
};
#define SECTIONS (sizeof(s_sections) / sizeof(s_sections[0]))

/* The values of a key other than draw_limit, as the file or a menu names
 * them. */
static value_names
key_values(unsigned key, bool shown)
{
   if (key < KEY_CORNER || key == KEY_FRAME_DUMP) {
      return (value_names){shown ? s_shown_switch : s_switch, 2};
   }
   if (key == KEY_CORNER) {
      return (value_names){shown ? s_shown_corners : s_corners, WII_OVERLAY_CORNERS};
   }
   if (key == KEY_SCREENS) {
      return (value_names){shown ? s_shown_screens : s_screens, WII_OVERLAY_SCREENS};
   }
   if (key == KEY_ORIENTATION) {
      return (value_names){shown ? s_shown_orientations : s_orientations,
                           WII_PAD_ORIENTATION_COUNT};
   }
   if (key < KEY_BUTTONS) {
      return (value_names){shown ? s_shown_stick_uses : s_stick_uses, WII_PAD_STICK_USE_COUNT};
   }
   return (value_names){shown ? s_shown_targets : s_targets, WII_PAD_TARGET_COUNT};
}

/* A key's value: a number, or its place among key_values(). */
static unsigned
get_value(const wii_config *config, unsigned key)
{
   const wii_pad_map *map = &config->gamepad;
   if (key == KEY_DRAW_LIMIT) {
      return config->draw_limit;
   }
   if (key < KEY_CORNER) {
      return config->overlay.item[key - KEY_OVERLAY] ? 1u : 0u;
   }
   if (key == KEY_CORNER) {
      return (unsigned) config->overlay.corner;
   }
   if (key == KEY_SCREENS) {
      return (unsigned) config->overlay.screens;
   }
   if (key == KEY_FRAME_DUMP) {
      return config->frame_dump ? 1u : 0u;
   }
   if (key == KEY_ORIENTATION) {
      return (unsigned) map->orientation;
   }
   if (key < KEY_BUTTONS) {
      return (unsigned) map->stick[key - KEY_LEFT_STICK];
   }
   return (unsigned) map->button[key - KEY_BUTTONS];
}

static void
set_value(wii_config *config, unsigned key, unsigned value)
{
   wii_pad_map *map = &config->gamepad;
   if (key == KEY_DRAW_LIMIT) {
      config->draw_limit = value;
   } else if (key < KEY_CORNER) {
      config->overlay.item[key - KEY_OVERLAY] = value != 0u;
   } else if (key == KEY_CORNER) {
      config->overlay.corner = (wii_overlay_corner) value;
   } else if (key == KEY_SCREENS) {
      config->overlay.screens = (wii_overlay_screens) value;
   } else if (key == KEY_FRAME_DUMP) {
      config->frame_dump = value != 0u;
   } else if (key == KEY_ORIENTATION) {
      map->orientation = (wii_pad_orientation) value;
   } else if (key < KEY_BUTTONS) {
      map->stick[key - KEY_LEFT_STICK] = (wii_pad_stick_use) value;
   } else {
      map->button[key - KEY_BUTTONS] = (wii_pad_target) value;
   }
}

static void
value_text(const wii_config *config, unsigned key, bool shown, char *text, size_t size)
{
   const unsigned value = get_value(config, key);
   if (key == KEY_DRAW_LIMIT) {
      snprintf(text, size, "%u", value);
   } else {
      snprintf(text, size, "%s", key_values(key, shown).name[value]);
   }
}

/* A piece of the file; not NUL-terminated. */
typedef struct span
{
   const char *text;
   size_t size;
} span;

/* ASCII only: ctype.h depends on the locale and on char's sign. */
static char
lower(char c)
{
   return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
}

static bool
is_space(char c)
{
   return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

static span
trim(span s)
{
   while (s.size > 0 && is_space(s.text[0])) {
      s.text++;
      s.size--;
   }
   while (s.size > 0 && is_space(s.text[s.size - 1u])) {
      s.size--;
   }
   return s;
}

/* The part before the first of any of these characters, or all of it. */
static span
before(span s, const char *stops)
{
   for (size_t i = 0; i < s.size; i++) {
      if (s.text[i] != '\0' && strchr(stops, s.text[i])) {
         s.size = i;
         break;
      }
   }
   return s;
}

static bool
equals(span s, const char *name)
{
   if (s.size != strlen(name)) {
      return false;
   }
   for (size_t i = 0; i < s.size; i++) {
      if (lower(s.text[i]) != lower(name[i])) {
         return false;
      }
   }
   return true;
}

/* The index of a name, or count if it is not there. */
static unsigned
find(span s, const char *const *names, unsigned count)
{
   unsigned i = 0;
   while (i < count && !equals(s, names[i])) {
      i++;
   }
   return i;
}

static void
warn(wii_config_warnings *warnings, unsigned line, const char *format, ...)
{
   if (!warnings) {
      return;
   }
   if (warnings->count < WII_CONFIG_WARNINGS_KEPT) {
      wii_config_warning *entry = &warnings->entry[warnings->count];
      entry->line = line;
      va_list args;
      va_start(args, format);
      vsnprintf(entry->text, sizeof(entry->text), format, args);
      va_end(args);
      /* The text quotes the file, which may hold anything. */
      for (char *c = entry->text; *c != '\0'; c++) {
         if (*c < ' ' || *c > '~') {
            *c = '?';
         }
      }
   }
   warnings->count++;
}

/* How much of the file a warning quotes. */
static int
quoted(span s)
{
   return s.size > 24u ? 24 : (int) s.size;
}

/* A whole number of at most six digits, or UINT32_MAX. */
static uint32_t
parse_number(span s)
{
   uint32_t value = 0;
   if (s.size == 0 || s.size > 6u) {
      return UINT32_MAX;
   }
   for (size_t i = 0; i < s.size; i++) {
      if (s.text[i] < '0' || s.text[i] > '9') {
         return UINT32_MAX;
      }
      value = value * 10u + (uint32_t) (s.text[i] - '0');
   }
   return value;
}

static void
parse_setting(wii_config *config, const key_section *where, span line, unsigned number,
              wii_config_warnings *warnings)
{
   span key = before(line, "=");
   if (key.size == line.size) {
      warn(warnings, number, "no '=' in '%.*s'", quoted(line), line.text);
      return;
   }
   const span value = trim((span){key.text + key.size + 1u, line.size - key.size - 1u});
   key = trim(key);
   const unsigned index = where->first + find(key, s_keys + where->first, where->end - where->first);
   if (index == where->end) {
      warn(warnings, number, "unknown key '%.*s'", quoted(key), key.text);
      return;
   }
   if (index == KEY_DRAW_LIMIT) {
      const uint32_t limit = parse_number(value);
      if (limit < WII_CONFIG_DRAW_LIMIT_MIN || limit > WII_CONFIG_DRAW_LIMIT_MAX) {
         warn(warnings, number, "'%.*s' is not %u to %u, for %s", quoted(value), value.text,
              WII_CONFIG_DRAW_LIMIT_MIN, WII_CONFIG_DRAW_LIMIT_MAX, s_keys[index]);
         return;
      }
      set_value(config, index, limit);
      return;
   }
   const value_names values = key_values(index, false);
   const unsigned choice = find(value, values.name, values.count);
   if (choice == values.count) {
      warn(warnings, number, "'%.*s' is not a value for %s", quoted(value), value.text,
           s_keys[index]);
      return;
   }
   set_value(config, index, choice);
}

/* What the lines being read belong to. */
typedef struct place
{
   const key_section *section; /* NULL: none, or an unknown one */
   bool unknown; /* already warned about: its keys are passed over */
} place;

static place
parse_section(span line, unsigned number, wii_config_warnings *warnings)
{
   if (line.text[line.size - 1u] == ']') {
      const span name = trim((span){line.text + 1, line.size - 2u});
      for (size_t i = 0; i < SECTIONS; i++) {
         if (equals(name, s_sections[i].name)) {
            return (place){&s_sections[i], false};
         }
      }
   }
   warn(warnings, number, "unknown section '%.*s', skipped", quoted(line), line.text);
   return (place){NULL, true};
}

static void
parse_line(wii_config *config, span line, unsigned number, place *where,
           wii_config_warnings *warnings)
{
   line = trim(before(line, ";#"));
   if (line.size == 0) {
      return;
   }
   if (line.size > WII_CONFIG_LINE_MAX) {
      warn(warnings, number, "line too long (over %u characters)", WII_CONFIG_LINE_MAX);
   } else if (line.text[0] == '[') {
      *where = parse_section(line, number, warnings);
   } else if (where->section) {
      parse_setting(config, where->section, line, number, warnings);
   } else if (!where->unknown) {
      warn(warnings, number, "'%.*s' is not below a [section]", quoted(line), line.text);
   }
}

void
wii_config_defaults(wii_config *config)
{
   config->draw_limit = WII_CONFIG_DRAW_LIMIT_DEFAULT;
   memset(&config->overlay, 0, sizeof(config->overlay));
   config->frame_dump = false;
   wii_pad_map_defaults(&config->gamepad);
}

void
wii_config_parse(wii_config *config, const char *text, size_t size,
                 wii_config_warnings *warnings)
{
   wii_config_defaults(config);
   wii_config_apply(config, text, size, warnings);
}

void
wii_config_apply(wii_config *config, const char *text, size_t size,
                 wii_config_warnings *warnings)
{
   if (warnings) {
      memset(warnings, 0, sizeof(*warnings));
   }
   if (size == 0) {
      return;
   }
   if (memchr(text, '\0', size)) {
      /* Most likely UTF-16, which some editors call "Unicode". */
      warn(warnings, 0, "not a plain text file; save it as UTF-8");
      return;
   }
   span rest = {text, size};
   if (rest.size >= 3u && memcmp(rest.text, "\xEF\xBB\xBF", 3) == 0) {
      rest.text += 3;
      rest.size -= 3u;
   }
   place where = {NULL, false};
   for (unsigned number = 1; rest.size > 0; number++) {
      const span line = before(rest, "\n");
      const size_t used = line.size < rest.size ? line.size + 1u : line.size;
      rest.text += used;
      rest.size -= used;
      parse_line(config, line, number, &where, warnings);
   }
}

/* Append to text, cutting what does not fit; *used counts it all the same. */
static void
append(char *text, size_t size, size_t *used, const char *format, ...)
{
   const size_t at = *used < size ? *used : size;
   va_list args;
   va_start(args, format);
   const int length = vsnprintf(at < size ? text + at : NULL, size - at, format, args);
   va_end(args);
   *used += length > 0 ? (size_t) length : 0u;
}

/* The comment above a key, or NULL. */
static const char *
key_comment(unsigned key)
{
   switch (key) {
   case KEY_DRAW_LIMIT:
      return "; How many draws one picture may have, 512 to 4096. Raise it for a title\n"
             "; whose busiest pictures are incomplete.\n";
   case KEY_OVERLAY:
      return "; Numbers over the picture, each on or off: pictures a second, speed against a\n"
             "; Wii, draws, vertices, and what the processor's time goes to.\n";
   case KEY_CORNER:
      return "\n; top_left, top_right, bottom_left or bottom_right; on both, tv or gamepad.\n";
   case KEY_FRAME_DUMP:
      return "; For finding out what is wrong with a picture, or slow: with on, hold ZL and ZR\n"
             "; on the GamePad and press - to save how the next frame is drawn, step by step,\n"
             "; to the SD card. The picture stands still meanwhile, for up to a minute or two.\n";
   case KEY_ORIENTATION:
      return "\n; How the Wii Remote is held: upright, or sideways like a NES controller.\n"
             "; Sideways turns the D-pad and the tilt to match.\n";
   case KEY_LEFT_STICK:
      return "\n; What each stick moves: nunchuk, dpad or none.\n";
   case KEY_BUTTONS:
      return "\n; What each GamePad button presses: A, B, 1, 2, plus, minus, home, up, down,\n"
             "; left, right, nunchuk_c, nunchuk_z or none. Here up, down, left and right\n"
             "; are the Wii Remote's own directions; sideways does not turn them.\n";
   default:
      return NULL;
   }
}

size_t
wii_config_format(const wii_config *config, char *text, size_t size)
{
   size_t used = 0;
   append(text, size, &used,
          "; Tucuxi's settings. Edit them with any text editor; they are read each time\n"
          "; a program starts. Lines that start with ; or # are comments.\n"
          "; A setting with a mistake keeps its default, and sd:/vm_test.txt says on\n"
          "; which line it is. Delete this file to get the defaults back.\n"
          "\n");
   for (size_t i = 0; i < SECTIONS; i++) {
      append(text, size, &used, "%s[%s]\n", i > 0 ? "\n" : "", s_sections[i].name);
      if (s_sections[i].first == KEY_GAMEPAD) {
         append(text, size, &used,
                "; For the GamePad only; real Wii Remotes work as they are. The Wii sees a\n"
                "; Nunchuk when a stick or a button below is set to one. For programs that\n"
                "; want a Wii Remote alone, set all of those to something else.\n");
      }
      for (unsigned key = s_sections[i].first; key < s_sections[i].end; key++) {
         const char *comment = key_comment(key);
         char value[16];
         value_text(config, key, false, value, sizeof(value));
         append(text, size, &used, "%s%s = %s\n", comment ? comment : "", s_keys[key], value);
      }
   }
   return used < size ? used : 0u;
}

size_t
wii_config_format_changes(const wii_config *config, const wii_config *general,
                          const char *name, char *text, size_t size)
{
   size_t used = 0;
   append(text, size, &used, "; Settings for ");
   for (; *name != '\0'; name++) {
      if ((unsigned char) *name >= ' ') { /* it must stay one line */
         append(text, size, &used, "%c", *name);
      }
   }
   append(text, size, &used,
          "\n; Written by Tucuxi's menu. Settings that are not here are those of\n"
          "; sd:/wiiu/vm/config.ini, whose format this file has.\n");
   bool changed = false;
   for (size_t i = 0; i < SECTIONS; i++) {
      bool begun = false;
      for (unsigned key = s_sections[i].first; key < s_sections[i].end; key++) {
         if (wii_config_equal(config, general, key)) {
            continue;
         }
         if (!begun) {
            append(text, size, &used, "\n[%s]\n", s_sections[i].name);
            begun = true;
            changed = true;
         }
         char value[16];
         value_text(config, key, false, value, sizeof(value));
         append(text, size, &used, "%s = %s\n", s_keys[key], value);
      }
   }
   return changed && used < size ? used : 0u;
}

static bool
is_name(const char *text, size_t length)
{
   for (size_t i = 0; i < length; i++) {
      const char c = lower(text[i]);
      if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
         return false;
      }
   }
   return true;
}

/* Two hex digits, or -1. */
static int
hex_byte(const char *text)
{
   int value = 0;
   for (unsigned i = 0; i < 2; i++) {
      const char c = lower(text[i]);
      if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
         return -1;
      }
      value = value * 16 + (c <= '9' ? c - '0' : c - 'a' + 10);
   }
   return value;
}

bool
wii_config_title_id(const char *program, char *id, size_t size)
{
   static const char title[] = "nand:/title/";
   const char *file = strrchr(program, '/');
   file = file ? file + 1 : program;
   if (*file == '\0') {
      return false;
   }
   int length = -1;
   if (strncmp(program, title, sizeof(title) - 1u) == 0) {
      /* nand:/title/00010001/57585941/content/00000001.app */
      const char *high = program + sizeof(title) - 1u;
      if (strlen(high) < 18u || high[8] != '/' || high[17] != '/') {
         return false;
      }
      const char *low = high + 9;
      char code[5] = "";
      for (unsigned i = 0; i < 4; i++) {
         const int byte = hex_byte(low + 2u * i);
         if (byte < 0) {
            return false;
         }
         code[i] = (char) byte;
      }
      if (strncmp(high, "00010001", 8) == 0 && is_name(code, 4)) {
         length = snprintf(id, size, "nand-%s", code);
      } else {
         length = snprintf(id, size, "nand-%.8s-%.8s", high, low);
      }
   } else {
      /* .../apps/<folder>/boot.dol, or a loose file. */
      const char *folder = file > program ? file - 1 : program;
      const char *end = folder;
      while (folder > program && folder[-1] != '/') {
         folder--;
      }
      const size_t before_folder = (size_t) (folder - program);
      if (end > folder && before_folder >= 5u && strncmp(folder - 5, "apps/", 5) == 0 &&
          (before_folder == 5u || folder[-6] == '/')) {
         length = snprintf(id, size, "app-%.*s", (int) (end - folder), folder);
      } else {
         length = snprintf(id, size, "file-%s", file);
      }
   }
   return length > 0 && (size_t) length < size;
}

bool
wii_config_disc_title_id(const char *disc_id, char *id, size_t size)
{
   if (strlen(disc_id) != 6u || !is_name(disc_id, 6)) {
      return false;
   }
   const int length = snprintf(id, size, "disc-%s", disc_id);
   return length > 0 && (size_t) length < size;
}

unsigned
wii_config_keys(void)
{
   return KEY_COUNT;
}

const char *
wii_config_heading(unsigned key)
{
   for (size_t i = 0; i < SECTIONS; i++) {
      if (s_sections[i].first == key) {
         return s_sections[i].heading;
      }
   }
   return NULL;
}

const char *
wii_config_label(unsigned key)
{
   return s_labels[key];
}

const char *
wii_config_help(unsigned key)
{
   switch (key) {
   case KEY_DRAW_LIMIT:
      return "Raise it if busy pictures are incomplete. Uses more time when needed.";
   case KEY_OVERLAY + WII_OVERLAY_FPS:
      return "How many pictures the title finishes each second.";
   case KEY_OVERLAY + WII_OVERLAY_SPEED:
      return "How fast it runs, compared with a Wii.";
   case KEY_OVERLAY + WII_OVERLAY_DRAWS:
      return "Draws in a picture, the most so far, and those over the limit.";
   case KEY_OVERLAY + WII_OVERLAY_VERTICES:
      return "How much geometry it draws, each picture and each second.";
   case KEY_OVERLAY + WII_OVERLAY_TIME:
      return "What the Wii U's processor is busy with.";
   case KEY_CORNER:
      return "The corner that the numbers are in.";
   case KEY_SCREENS:
      return "Which screens show the numbers.";
   case KEY_FRAME_DUMP:
      return "For debugging: how one picture is drawn, on the SD card. Takes a while.";
   case KEY_ORIENTATION:
      return "Sideways is for games held like a NES controller.";
   case KEY_LEFT_STICK:
   case KEY_RIGHT_STICK:
      return "What the GamePad's stick does on the Wii.";
   default:
      return "What this GamePad button presses on the Wii Remote.";
   }
}

void
wii_config_value(const wii_config *config, unsigned key, char *text, size_t size)
{
   value_text(config, key, true, text, size);
}

void
wii_config_step(wii_config *config, unsigned key, bool forward)
{
   const unsigned value = get_value(config, key);
   if (key == KEY_DRAW_LIMIT) {
      /* The next one offered, also from a number typed into the file. */
      uint32_t next = forward ? s_draw_limits[0] : s_draw_limits[DRAW_LIMITS - 1u];
      for (size_t i = 0; i < DRAW_LIMITS; i++) {
         const uint32_t offered = s_draw_limits[forward ? i : DRAW_LIMITS - 1u - i];
         if (forward ? offered > value : offered < value) {
            next = offered;
            break;
         }
      }
      set_value(config, key, next);
      return;
   }
   const unsigned count = key_values(key, true).count;
   set_value(config, key, (value + (forward ? 1u : count - 1u)) % count);
}

void
wii_config_copy(wii_config *config, const wii_config *from, unsigned key)
{
   set_value(config, key, get_value(from, key));
}

bool
wii_config_equal(const wii_config *a, const wii_config *b, unsigned key)
{
   return get_value(a, key) == get_value(b, key);
}

void
wii_config_summary(const wii_config *config, const wii_config_warnings *warnings,
                   char *text, size_t size)
{
   size_t used = 0;
   for (size_t i = 0; i < SECTIONS; i++) {
      append(text, size, &used, "config %s", s_sections[i].name);
      for (unsigned key = s_sections[i].first; key < s_sections[i].end; key++) {
         char value[16];
         value_text(config, key, false, value, sizeof(value));
         append(text, size, &used, " %s=%s", s_keys[key], value);
      }
      append(text, size, &used, "\n");
   }
   if (!warnings) {
      return;
   }
   for (unsigned i = 0; i < warnings->count && i < WII_CONFIG_WARNINGS_KEPT; i++) {
      append(text, size, &used, "config warning line %u: %s\n", warnings->entry[i].line,
             warnings->entry[i].text);
   }
   if (warnings->count > WII_CONFIG_WARNINGS_KEPT) {
      append(text, size, &used, "config warnings not shown: %u\n",
             warnings->count - WII_CONFIG_WARNINGS_KEPT);
   }
}
