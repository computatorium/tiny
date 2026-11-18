#ifdef __linux__
#define _GNU_SOURCE
#endif
#include "../common/config.h"
#include "../common/image_formats.h"
#include "formats.h"
#include "login.h"
#include "settings.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif
#include "../common/sibling.h"

static const char usage[] =
    "Usage: pstray [config | help | -h | --help | -V | --version]\n"
    "Run pst from the menu bar or system tray. Start pstray without arguments.\n"
    "Capture a region, window, or all screens, or copy a color to the clipboard.\n"
    "Save screenshots to a file, copy them to the clipboard, or open them in im.\n"
    "In Settings, choose Destination > Also Copy to Clipboard to copy when saving or editing.\n"
    "Capture and Edit opens a selection in im. Use Record > Screen or Record > Region... to start video.\n"
    "Stop Recording finalizes the MP4. Use Settings > Start at Login to toggle automatic launch.\n"
    "Settings > Screenshot Format lists installed writers. Additional choices appear in More Formats.\n"
    "pstray config prints the shared settings file path. Set IMTOOLS_CONFIG to choose another file.\n"
    "Run im config init to create the file if missing. Use one key=value per line.\n"
    "  tray.destination=file    file, clipboard or im\n"
    "  tray.directory           save folder (default ~/Pictures/Screenshots)\n"
    "  tray.format=png          screenshot file extension\n"
    "  tray.quality=90          screenshot quality (1..100)\n"
    "  tray.delay=0             screenshot delay (0..60 seconds)\n"
    "  tray.cursor=0            include cursor (0 or 1)\n"
    "  tray.also_copy=0         also copy saved or edited captures (0 or 1)\n"
    "  tray.notifications=1     show success notifications (0 or 1)\n"
    "  pst.record_fps=30        recording frame rate (1..120)\n"
    "pstray finds pst beside itself, in an adjacent macOS app bundle or ../pst/, then on PATH.\n"
    "macOS requires Screen Recording permission. Linux requires a StatusNotifier tray.\n";

static int options(int argc, char **argv) {
  if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--pstray-login")))
    return -1;
  if (argc == 2 && (!strcmp(argv[1], "-V") || !strcmp(argv[1], "--version")))
    return puts("pstray 1.0"), 0;
  if (argc == 2 && !strcmp(argv[1], "config"))
    return imtools_print_config_path();
  bool help = argc == 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help"));
  fputs(usage, help ? stdout : stderr);
  return help ? 0 : 2;
}

enum { RUN, TOGGLE, RADIO, LOGIN, SUBMENU, DIVIDER };
typedef struct {
  int kind;
  const char *label;
  int *var;
  int value;
  const char *action;
  int parent;
} Item;

enum { DEST_FILE, DEST_CLIPBOARD, DEST_IM };
static int destination, also_copy, cursor, delay, format = IMTOOLS_FMT_PNG, quality = 90, record_fps = 30;
static int notifications = 1;
static bool capturing, recording, finishing, start_at_login;

#define SCREENSHOT_FORMATS(X)                                                                                          \
  X(PNG, "PNG", false)                                                                                                 \
  X(JPG, "JPEG", true)                                                                                                 \
  X(WEBP, "WebP", true)                                                                                                \
  X(JXL, "JPEG XL", true)                                                                                              \
  X(AVIF, "AVIF", true)                                                                                                \
  X(HEIC, "HEIC", true)                                                                                                \
  X(TIFF, "TIFF", false)                                                                                               \
  X(BMP, "BMP", false)                                                                                                 \
  X(GIF, "GIF", false)

#define MORE_SCREENSHOT_FORMATS(X)                                                                                     \
  X(EXR, "OpenEXR", false)                                                                                             \
  X(HDR, "Radiance HDR", false)                                                                                        \
  X(JP2, "JPEG 2000 (JP2)", true)                                                                                      \
  X(J2K, "JPEG 2000 Codestream (J2K)", true)                                                                           \
  X(PSD, "Photoshop (PSD)", false)                                                                                     \
  X(QOI, "QOI", false)                                                                                                 \
  X(TGA, "Targa (TGA)", false)                                                                                         \
  X(ICO, "Windows Icon (ICO)", false)                                                                                  \
  X(ICNS, "Mac Icon (ICNS)", false)                                                                                    \
  X(PPM, "Color Pixmap (PPM)", false)                                                                                  \
  X(PGM, "Graymap (PGM)", false)                                                                                       \
  X(PBM, "Monochrome Bitmap (PBM)", false)                                                                             \
  X(PAM, "Arbitrary Map (PAM)", false)

static uint32_t writers;
static bool writers_checked, format_fallback;

static const bool screenshot_adjusts_quality[IMTOOLS_FMT_COUNT] = {
#define ADJUSTS_QUALITY(id, label, adjustable) [IMTOOLS_FMT_##id] = adjustable,
    SCREENSHOT_FORMATS(ADJUSTS_QUALITY) MORE_SCREENSHOT_FORMATS(ADJUSTS_QUALITY)
#undef ADJUSTS_QUALITY
};

#define ACTION(group, label, action) {RUN, label, NULL, 0, action, group}
#define CHECK(group, label, var) {TOGGLE, label, &var, 1, NULL, group}
#define CHOICE(group, label, var, value) {RADIO, label, &var, value, NULL, group}
#define GROUP(group, label) {SUBMENU, label, NULL, 0, NULL, group}
#define SEPARATOR_ITEM(group) {DIVIDER, NULL, NULL, 0, NULL, group}

enum {
  ROOT,
  REGION,
  WINDOW,
  SCREENS,
  EDIT,
  COLOR,
  CANCEL,
  RECORD_DIVIDER,
  RECORDINGS,
  STOP,
  SETTINGS_DIVIDER,
  SETTINGS,
  FOLDER,
  QUIT_DIVIDER,
  QUIT,
  DESTINATIONS,
  FORMATS,
  QUALITIES,
  DELAYS,
  CURSOR,
  RATE_DIVIDER,
  RATES,
  LOGIN_DIVIDER,
  NOTIFICATIONS,
  START_AT_LOGIN,
#define FORMAT_ROW(id, label, adjustable) ROW_##id,
  SCREENSHOT_FORMATS(FORMAT_ROW)
#undef FORMAT_ROW
      MORE_FORMATS
};
static const Item menu[] = {
    [REGION - 1] = ACTION(ROOT, "Capture Region or Window...", "@"),
    [WINDOW - 1] = ACTION(ROOT, "Capture Focused Window", "."),
    [SCREENS - 1] = ACTION(ROOT, "Capture All Screens", ":"),
    [EDIT - 1] = ACTION(ROOT, "Capture and Edit...", "edit"),
    [COLOR - 1] = ACTION(ROOT, "Pick Color...", "-p"),
    [CANCEL - 1] = ACTION(ROOT, "Cancel Capture", "cancel"),
    [RECORD_DIVIDER - 1] = SEPARATOR_ITEM(ROOT),
    [RECORDINGS - 1] = GROUP(ROOT, "Record"),
    [STOP - 1] = ACTION(ROOT, "Stop Recording", "stop"),
    [SETTINGS_DIVIDER - 1] = SEPARATOR_ITEM(ROOT),
    [SETTINGS - 1] = GROUP(ROOT, "Settings"),
    [FOLDER - 1] = ACTION(ROOT, "Open Screenshots Folder", "open"),
    [QUIT_DIVIDER - 1] = SEPARATOR_ITEM(ROOT),
    [QUIT - 1] = ACTION(ROOT, "Quit pstray", "quit"),
    [DESTINATIONS - 1] = GROUP(SETTINGS, "Destination"),
    [FORMATS - 1] = GROUP(SETTINGS, "Screenshot Format"),
    [QUALITIES - 1] = GROUP(SETTINGS, "Screenshot Quality"),
    [DELAYS - 1] = GROUP(SETTINGS, "Capture Delay"),
    [CURSOR - 1] = CHECK(SETTINGS, "Include Cursor", cursor),
    [RATE_DIVIDER - 1] = SEPARATOR_ITEM(SETTINGS),
    [RATES - 1] = GROUP(SETTINGS, "Recording Frame Rate"),
    [LOGIN_DIVIDER - 1] = SEPARATOR_ITEM(SETTINGS),
    [NOTIFICATIONS - 1] = CHECK(SETTINGS, "Show Capture Notifications", notifications),
    [START_AT_LOGIN - 1] = {LOGIN, "Start at Login", NULL, 0, NULL, SETTINGS},
#define FORMAT_CHOICE(id, label, adjustable) [ROW_##id - 1] = CHOICE(FORMATS, label, format, IMTOOLS_FMT_##id),
    SCREENSHOT_FORMATS(FORMAT_CHOICE)
#undef FORMAT_CHOICE
        [MORE_FORMATS - 1] = GROUP(FORMATS, "More Formats"),
    ACTION(RECORDINGS, "Screen", "record"),
    ACTION(RECORDINGS, "Region...", "record-region"),
    CHOICE(DESTINATIONS, "File", destination, DEST_FILE),
    CHOICE(DESTINATIONS, "Clipboard", destination, DEST_CLIPBOARD),
    CHOICE(DESTINATIONS, "Open in im", destination, DEST_IM),
    SEPARATOR_ITEM(DESTINATIONS),
    CHECK(DESTINATIONS, "Also Copy to Clipboard", also_copy),
    CHOICE(DELAYS, "None", delay, 0),
    CHOICE(DELAYS, "3 Seconds", delay, 3),
    CHOICE(DELAYS, "5 Seconds", delay, 5),
    CHOICE(DELAYS, "10 Seconds", delay, 10),
#define MORE_CHOICE(id, label, adjustable) CHOICE(MORE_FORMATS, label, format, IMTOOLS_FMT_##id),
    MORE_SCREENSHOT_FORMATS(MORE_CHOICE)
#undef MORE_CHOICE
        CHOICE(QUALITIES, "75%", quality, 75),
    CHOICE(QUALITIES, "90%", quality, 90),
    CHOICE(QUALITIES, "100%", quality, 100),
    CHOICE(RATES, "15 fps", record_fps, 15),
    CHOICE(RATES, "30 fps", record_fps, 30),
    CHOICE(RATES, "60 fps", record_fps, 60),
};
enum { ITEMS = sizeof menu / sizeof *menu };

static bool checked(const Item *it) {
  if (it->kind == LOGIN)
    return start_at_login;
  return it->kind == TOGGLE ? *it->var : it->kind == RADIO && *it->var == it->value;
}

static bool screenshot_quality_applies(void) { return destination == DEST_FILE && screenshot_adjusts_quality[format]; }

static const char *menu_label(int id, char *buf, size_t size) {
  const char *label = menu[id - 1].label;
  switch (id) {
#if defined(__linux__)
  case WINDOW:
    return getenv("WAYLAND_DISPLAY") ? "Capture Window or Choose..." : label;
#endif
  case FORMATS:
    if (!writers)
      return writers_checked ? "Screenshot Format (Unavailable)" : "Screenshot Format (Checking...)";
    for (int i = FORMATS; i < ITEMS; i++)
      if (menu[i].var == &format && checked(&menu[i])) {
        snprintf(buf, size, "%s (%s)", label, menu[i].label);
        return buf;
      }
    return label;
  case DESTINATIONS:
    for (int i = id; i < ITEMS; i++)
      if (menu[i].parent == id && menu[i].kind == RADIO && checked(&menu[i])) {
        snprintf(buf, size, "%s (%s)", label, menu[i].label);
        return buf;
      }
    return label;
  case DELAYS:
    if (delay)
      snprintf(buf, size, "%s (%d s)", label, delay);
    else
      snprintf(buf, size, "%s (None)", label);
    return buf;
  case QUALITIES:
    if (!screenshot_quality_applies())
      return label;
    snprintf(buf, size, "%s (%d%%)", label, quality);
    return buf;
  case RATES:
    snprintf(buf, size, "%s (%d fps)", label, record_fps);
    return buf;
  default:
    return label;
  }
}

static bool is_record(const char *action) { return !strcmp(action, "record") || !strcmp(action, "record-region"); }

static bool is_capture(const char *action) {
  return !strcmp(action, "@") || !strcmp(action, ":") || !strcmp(action, ".") || !strcmp(action, "-p") ||
         !strcmp(action, "edit") || is_record(action);
}

static bool visible(const Item *it) {
  if (it->var == &format)
    return (writers & (UINT32_C(1) << it->value)) != 0;
  if (it == &menu[MORE_FORMATS - 1]) {
    for (int i = MORE_FORMATS; i < ITEMS; i++)
      if (menu[i].parent == MORE_FORMATS && visible(&menu[i]))
        return true;
    return false;
  }
  if (it == &menu[STOP - 1])
    return recording;
  if (it == &menu[CANCEL - 1])
    return capturing && !recording;
  return true;
}

static bool enabled(const Item *it) {
  if (!visible(it) || it->kind == DIVIDER)
    return false;
  if (it == &menu[RECORDINGS - 1])
    return !capturing;
  if (it->kind == RUN) {
    if (it == &menu[STOP - 1])
      return !finishing;
    return !capturing || !is_capture(it->action);
  }
  if (it == &menu[FORMATS - 1] || it == &menu[MORE_FORMATS - 1] || it->var == &format)
    return writers && destination == DEST_FILE;
  if (it == &menu[QUALITIES - 1] || it->var == &quality)
    return screenshot_quality_applies();
  return true;
}

static void run(const char *action);
static void changed(void);
static void config_error(const char *message);
static void login_error(const char *message);

static void set_writers(uint32_t available) {
  writers = available;
  writers_checked = true;
  if (writers && !(writers & (UINT32_C(1) << format))) {
    for (int i = 0; i < ITEMS; i++)
      if (menu[i].var == &format && visible(&menu[i])) {
        format = menu[i].value;
        format_fallback = true;
        break;
      }
  }
  changed();
}

static bool refresh_login(void) {
  bool previous = start_at_login;
  start_at_login = login_registration(LOGIN_STATUS) == LOGIN_ON;
  return previous != start_at_login;
}

#ifdef _WIN32
#define SEPARATOR "\\"
#else
#define SEPARATOR "/"
#endif

static const char *home(void) {
  const char *h = getenv("HOME");
#ifdef _WIN32
  if (!h)
    h = getenv("USERPROFILE");
#endif
  return h && *h ? h : ".";
}

static bool path_result(int length, size_t cap) { return length >= 0 && (size_t)length < cap; }

static bool legacy_config_path(char *out, size_t n) {
#ifdef _WIN32
  if (imtools_default_config_path(out, n, "pstray.conf"))
    return true;
  return path_result(snprintf(out, n, "%s\\pstray.conf", home()), n);
#else
  const char *xdg = getenv("XDG_CONFIG_HOME");
  return path_result(snprintf(out, n, "%s/%spstray.conf", xdg && *xdg ? xdg : home(), xdg && *xdg ? "" : ".config/"),
                     n);
#endif
}

static const char *const destinations[] = {"file", "clipboard", "im"};
static char capture_dir[4096];

static void read_screenshot_format(const char *value) {
  static const int legacy_formats[] = {IMTOOLS_FMT_PNG, IMTOOLS_FMT_JPG, IMTOOLS_FMT_JXL, IMTOOLS_FMT_AVIF};
  int old = imtools_config_int(value, 0, sizeof legacy_formats / sizeof *legacy_formats - 1, -1);
  if (old >= 0) {
    format = legacy_formats[old];
    return;
  }
  int id = imtools_format_from_name(value);
  for (int i = FORMATS; i < ITEMS; i++)
    if (menu[i].var == &format && menu[i].value == id) {
      format = id;
      return;
    }
}

static void preference(const char *key, const char *value, void *legacy) {
  if (!legacy && !strcmp(key, "pst.record_fps")) {
    record_fps = imtools_config_int(value, 1, 120, record_fps);
    return;
  }
  if (!legacy) {
    if (strncmp(key, "tray.", 5))
      return;
    key += 5;
  }
  if (!strcmp(key, "destination")) {
    destination = imtools_config_int(value, DEST_FILE, DEST_IM, destination);
    for (int i = DEST_FILE; i <= DEST_IM; i++)
      if (!strcmp(value, destinations[i]))
        destination = i;
  } else if (!strcmp(key, "format"))
    read_screenshot_format(value);
  else if (!strcmp(key, "also_copy"))
    also_copy = imtools_config_int(value, 0, 1, also_copy);
  else if (!strcmp(key, "notifications"))
    notifications = imtools_config_int(value, 0, 1, notifications);
  else if (!strcmp(key, "cursor"))
    cursor = imtools_config_int(value, 0, 1, cursor);
  else if (!strcmp(key, "delay"))
    delay = imtools_config_int(value, 0, 60, delay);
  else if (!strcmp(key, "quality"))
    quality = imtools_config_int(value, 1, 100, quality);
  else if (!strcmp(key, "directory") && strlen(value) < sizeof capture_dir)
    strcpy(capture_dir, value);
  else if (legacy && !strcmp(key, "copy"))
    *(int *)legacy = imtools_config_int(value, 0, 1, 0);
}

static void load(void) {
  char path[4096];
  int copy = 0;
  destination = -1;
  if (!imtools_config_overridden() && legacy_config_path(path, sizeof path))
    imtools_config_read(path, preference, &copy);
  if (destination < 0)
    destination = copy ? DEST_CLIPBOARD : DEST_FILE;
  imtools_config_load(preference, NULL);
}

static const char *save(const int *setting) {
  char path[4096], number[32];
  if (!imtools_config_path(path, sizeof path))
    return "Cannot determine the settings file path";
  static const struct {
    const int *setting;
    const char *key;
  } prefs[] = {
      {&destination, "tray.destination"},
      {&format, "tray.format"},
      {&delay, "tray.delay"},
      {&cursor, "tray.cursor"},
      {&quality, "tray.quality"},
      {&record_fps, "pst.record_fps"},
      {&also_copy, "tray.also_copy"},
      {&notifications, "tray.notifications"},
  };
  snprintf(number, sizeof number, "%d", *setting);
  const char *value = setting == &destination ? destinations[destination]
                      : setting == &format    ? imtools_format_ext[format]
                                              : number;
  for (size_t i = 0; i < sizeof prefs / sizeof *prefs; i++)
    if (prefs[i].setting == setting)
      return pstray_save_setting(path, prefs[i].key, value);
  return "Unknown tray setting";
}

static bool shots_dir(char *out, size_t n) {
  if (*capture_dir)
    return path_result(snprintf(out, n, "%s%s", *capture_dir == '-' ? "." SEPARATOR : "", capture_dir), n);
  return path_result(snprintf(out, n, "%s" SEPARATOR "Pictures" SEPARATOR "Screenshots", home()), n);
}

static bool screenshot_pattern(char *out, size_t cap) {
  char dir[1024];
  if (!shots_dir(dir, sizeof dir))
    return false;
  size_t n = 0;
  for (const char *p = dir; *p; p++) {
    size_t len = *p == '%' ? 2 : 1;
    if (len >= cap - n)
      return false;
    memset(out + n, *p, len);
    n += len;
  }
  return path_result(snprintf(out + n, cap - n, SEPARATOR ".%s", imtools_format_ext[format]), cap - n);
}

static bool make_shots_dir(char *out, size_t n) { return shots_dir(out, n) && pstray_make_dirs(out); }

static bool needs_shots_dir(const char *action) {
  return !strcmp(action, "open") || is_record(action) ||
         (strcmp(action, "-p") && strcmp(action, "edit") && destination == DEST_FILE);
}

#ifndef _WIN32
static int64_t monotonic_ms(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now))
    return -1;
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static int capture_output(int fd, char *out, size_t cap, int64_t deadline, bool (*running)(void *), void *child) {
  size_t used = 0;
  int result = 0;
  for (;;) {
    int timeout = 100;
    if (deadline) {
      int64_t now = monotonic_ms();
      if (now < 0 || now >= deadline) {
        result = now < 0 ? -1 : 1;
        break;
      }
      if (deadline - now < timeout)
        timeout = (int)(deadline - now);
    }
    bool active = running(child);
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int ready = poll(&p, 1, active ? timeout : 0);
    if (ready < 0 && errno == EINTR)
      continue;
    if (ready < 0) {
      result = -1;
      break;
    }
    if (!ready) {
      if (!active)
        break;
      continue;
    }
    char chunk[4096];
    ssize_t n = read(fd, chunk, sizeof chunk);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      result = n < 0 ? -1 : 0;
      break;
    }
    size_t take = (size_t)n < cap - used - 1 ? (size_t)n : cap - used - 1;
    memcpy(out + used, chunk, take);
    used += take;
    if (!active && used == cap - 1)
      break;
  }
  while (used && (out[used - 1] == '\n' || out[used - 1] == '\r'))
    used--;
  out[used] = 0;
  return result;
}
#endif

static int pst_args(const char *action, const char *pst, char *argv[9], char space[1024]) {
  char *start = space;
  int argc = 0;
  argv[argc++] = (char *)pst;
  if (is_record(action)) {
    argv[argc++] = "record";
    argv[argc++] = "--stop-stdin";
    if (cursor)
      argv[argc++] = "-c";
    int n = snprintf(space, 32, "--fps=%d", record_fps);
    if (!path_result(n, 32))
      return -1;
    argv[argc++] = space;
    size_t offset = (size_t)n + 1;
    if (!shots_dir(space + offset, 1024 - offset))
      return -1;
    size_t len = offset + strlen(space + offset);
    if (!path_result(snprintf(space + len, 1024 - len, SEPARATOR), 1024 - len))
      return -1;
    argv[argc++] = "--";
    if (!strcmp(action, "record-region"))
      argv[argc++] = "@";
    argv[argc++] = space + offset;
    argv[argc] = NULL;
    return argc;
  }
  bool edit = !strcmp(action, "edit");
  if (cursor)
    argv[argc++] = "-c";
  if (delay) {
    int n = snprintf(space, 32, "-d%d", delay);
    if (!path_result(n, 32))
      return -1;
    argv[argc++] = space;
    space += n + 1;
  }
  if (!strcmp(action, "-p"))
    argv[argc++] = "-p";
  else {
    if (also_copy && (edit || destination != DEST_CLIPBOARD))
      argv[argc++] = "--copy";
    if (!edit && screenshot_quality_applies()) {
      int n = snprintf(space, 32, "-q%d", quality);
      if (!path_result(n, 32))
        return -1;
      argv[argc++] = space;
      space += n + 1;
    }
    argv[argc++] = edit ? "@" : (char *)action;
    if (edit || destination == DEST_IM)
      strcpy(space, "im");
    else if (destination == DEST_CLIPBOARD)
      strcpy(space, "+"); // Clipboard images use PNG regardless of the selected file format.
    else if (!screenshot_pattern(space, 1024 - (size_t)(space - start)))
      return -1;
    argv[argc++] = space;
  }
  argv[argc] = NULL;
  return argc;
}

static void choose(int i) {
  if (i < 0 || i >= ITEMS)
    return;
  const Item *it = &menu[i];
  if (!enabled(it) || it->kind == SUBMENU)
    return;
  if (it->kind == RUN)
    return run(it->action);
  if (it->kind == LOGIN) {
    refresh_login();
    LoginState state = login_registration(start_at_login ? LOGIN_DISABLE : LOGIN_ENABLE);
    if (state == LOGIN_CONFLICT)
      login_error("Start at Login already has a different entry");
    else if (state == LOGIN_ERROR)
      login_error("Cannot change Start at Login");
    refresh_login();
    changed();
    return;
  }
  int previous = *it->var;
  int next = it->kind == TOGGLE ? !previous : it->value;
  if (previous == next && !(it->var == &format && format_fallback))
    return;
  *it->var = next;
  const char *error = save(it->var);
  if (error) {
    *it->var = previous;
    config_error(error);
  } else if (it->var == &format)
    format_fallback = false;
  changed();
}

#if defined(__APPLE__)
#import <AppKit/AppKit.h>
#include "pstray_icon.h"

static NSStatusItem *status;
static NSTask *active_task;
static NSFileHandle *record_control;
static bool cancelling, quit_after_recording;
static NSUInteger flash_generation;

static void find_pst(char *out, size_t n) {
  if (!imtools_sibling(out, n, "pst"))
    snprintf(out, n, "/usr/bin/env");
}

static void mac_status(NSString *tip) {
  flash_generation++;
  status.button.toolTip = tip;
  status.button.accessibilityHelp = tip;
}

static void flash(NSString *tip) {
  mac_status(tip);
  NSAccessibilityPostNotificationWithUserInfo(
      NSApp, NSAccessibilityAnnouncementRequestedNotification,
      @{NSAccessibilityAnnouncementKey : tip,
        NSAccessibilityPriorityKey : @(NSAccessibilityPriorityMedium)});
  NSUInteger generation = flash_generation;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    if (flash_generation == generation)
      mac_status(capturing ? @"pst is capturing" : @"pstray");
  });
}

static void config_error(const char *message) { flash(@(message)); }
static void login_error(const char *message) { flash(@(message)); }

static void mac_stop(NSTask *task) {
  if (task.running)
    kill(task.processIdentifier, SIGTERM);
  int64_t started = monotonic_ms();
  while (task.running) {
    int64_t now = monotonic_ms();
    if (started < 0 || now < 0 || now - started >= 2000)
      break;
    poll(NULL, 0, 50);
  }
  if (task.running)
    kill(task.processIdentifier, SIGKILL);
  [task waitUntilExit];
}

static bool mac_wait(NSTask *task, int64_t deadline) {
  if (!deadline) {
    [task waitUntilExit];
    return true;
  }
  while (task.running) {
    int64_t now = monotonic_ms();
    if (now < 0 || now >= deadline)
      return mac_stop(task), false;
    poll(NULL, 0, deadline - now > 100 ? 100 : (int)(deadline - now));
  }
  [task waitUntilExit];
  return true;
}

static bool mac_running(void *child) { return [(__bridge NSTask *)child isRunning]; }

static void mac_on_main(void (^block)(void)) {
  CFRunLoopRef loop = CFRunLoopGetMain();
  // Deferred app termination runs AppKit's modal run-loop mode.
  CFRunLoopPerformBlock(loop, (__bridge CFArrayRef) @[ NSDefaultRunLoopMode, NSModalPanelRunLoopMode ], block);
  CFRunLoopWakeUp(loop);
}

static void mac_finish_recording(void) {
  if (!recording || finishing)
    return;
  [record_control closeFile];
  record_control = nil;
  finishing = true;
  mac_status(@"Saving recording...");
}

static void mac_cancel(void) {
  if (recording)
    return mac_finish_recording();
  cancelling = capturing;
  if (active_task.running)
    kill(active_task.processIdentifier, SIGKILL);
}

static void run(const char *action) {
  if (!strcmp(action, "quit")) {
    [NSApp terminate:nil];
    return;
  }
  if (!strcmp(action, "stop"))
    return mac_finish_recording();
  if (!strcmp(action, "cancel"))
    return mac_cancel();
  if (capturing && is_capture(action))
    return;
  char pst[1024], space[1024], *argv[9];
  if (needs_shots_dir(action) && !make_shots_dir(pst, sizeof pst)) {
    flash(@"Cannot create screenshots folder");
    return;
  }
  if (!strcmp(action, "open")) {
    if (![NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:@(pst)]])
      flash(@"Cannot open screenshots folder");
    return;
  }
  find_pst(pst, sizeof pst);
  int argc = pst_args(action, "pst", argv, space);
  if (argc < 0) {
    flash(@"Screenshot path too long");
    return;
  }
  NSTask *task = [NSTask new];
  NSPipe *out = [NSPipe pipe];
  NSMutableArray *args = [NSMutableArray array];
  if (!strcmp(pst, "/usr/bin/env"))
    [args addObject:@"pst"];
  for (int i = 1; i < argc; i++)
    [args addObject:@(argv[i])];
  task.executableURL = [NSURL fileURLWithPath:@(pst)], task.arguments = args;
  task.standardOutput = out, task.standardError = out;
  bool movie = is_record(action);
  NSPipe *control = movie ? [NSPipe pipe] : nil;
  if (movie)
    task.standardInput = control;
  NSError *err;
  if (![task launchAndReturnError:&err]) {
    flash(err.localizedDescription);
    return;
  }
  [out.fileHandleForWriting closeFile];
  active_task = task;
  recording = movie;
  record_control = control.fileHandleForWriting;
  finishing = false;
  capturing = true;
  cancelling = false;
  mac_status(movie ? @"Recording screen" : @"pst is capturing");
  bool interactive = movie || !strcmp(action, "edit") || !strcmp(action, "@") || !strcmp(action, "-p");
  int64_t started = monotonic_ms();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    char output[1024] = "";
    int64_t deadline = interactive ? 0 : started < 0 ? -1 : started + 120000;
    int output_status = -1;
    if (deadline >= 0)
      output_status = capture_output(out.fileHandleForReading.fileDescriptor, output, sizeof output, deadline,
                                     mac_running, (__bridge void *)task);
    [out.fileHandleForReading closeFile];
    bool timed_out = output_status == 1 || (!interactive && deadline >= 0 && monotonic_ms() >= deadline);
    if (movie && output_status) {
      mac_on_main(^{
        if (active_task == task)
          mac_finish_recording();
      });
      [task waitUntilExit];
    } else if (output_status || timed_out)
      mac_stop(task);
    else
      timed_out = !mac_wait(task, deadline);
    NSString *text = [[NSString alloc] initWithBytes:output length:strlen(output) encoding:NSUTF8StringEncoding];
    if (!text && *output)
      text = @"pst returned non-UTF-8 output";
    mac_on_main(^{
      active_task = nil;
      record_control = nil;
      recording = finishing = capturing = false;
      mac_status(@"pstray");
      if (quit_after_recording) {
        quit_after_recording = false;
        [NSApp replyToApplicationShouldTerminate:YES];
        return;
      }
      if (cancelling)
        return;
      if (timed_out)
        flash(@"pst timed out");
      else if (output_status)
        flash(@"cannot read pst output");
      else if (task.terminationStatus == 0) {
        if (notifications)
          flash(text.length ? text : @"Copied to the clipboard");
      } else if (text.length)
        flash(text);
      else if (task.terminationStatus != 1 || (strcmp(action, "-p") && strcmp(action, "@")))
        flash(@"Capture failed");
    });
  });
}

@interface Tray : NSObject <NSApplicationDelegate, NSMenuDelegate>
@end
@implementation Tray
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication *)sender {
  (void)sender;
  if (!recording)
    return NSTerminateNow;
  quit_after_recording = true;
  mac_finish_recording();
  return NSTerminateLater;
}
- (void)applicationWillTerminate:(NSNotification *)notification {
  (void)notification;
  mac_cancel();
}
- (void)pick:(NSMenuItem *)m {
  choose((int)m.tag);
}
- (void)menuNeedsUpdate:(NSMenu *)m {
  for (NSMenuItem *item in m.itemArray)
    if (!item.separatorItem && item.tag >= 0 && item.tag < ITEMS) {
      char label[96];
      if (menu[item.tag].kind == LOGIN)
        refresh_login();
      item.title = @(menu_label((int)item.tag + 1, label, sizeof label));
      item.hidden = !visible(&menu[item.tag]);
      item.enabled = enabled(&menu[item.tag]);
      item.state = checked(&menu[item.tag]) ? NSControlStateValueOn : NSControlStateValueOff;
    }
}
@end

static void changed(void) {} // AppKit refreshes the menu immediately before displaying it.

int main(int argc, char **argv) {
  if (argc == 2 && !strncmp(argv[1], "-psn_", 5))
    argc = 1;
  int result = options(argc, argv);
  if (result >= 0)
    return result;
  @autoreleasepool {
    load();
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    __attribute__((objc_precise_lifetime)) Tray *tray = [Tray new];
    NSApp.delegate = tray;
    NSMenu *m = [NSMenu new];
    m.delegate = tray, m.autoenablesItems = NO;
    NSMenu *submenus[ITEMS + 1] = {m};
    for (int i = 0; i < ITEMS; i++) {
      NSMenu *parent = submenus[menu[i].parent];
      if (menu[i].kind == DIVIDER) {
        [parent addItem:NSMenuItem.separatorItem];
        continue;
      }
      SEL action = menu[i].kind == SUBMENU ? NULL : @selector(pick:);
      NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:@(menu[i].label) action:action keyEquivalent:@""];
      item.target = tray;
      item.tag = i;
      if (menu[i].kind == SUBMENU) {
        NSMenu *sub = [[NSMenu alloc] initWithTitle:item.title];
        sub.delegate = tray;
        sub.autoenablesItems = NO;
        submenus[i + 1] = sub;
        item.submenu = sub;
      }
      [parent addItem:item];
    }
    status = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
    NSImage *icon = [[NSImage alloc] initWithData:[NSData dataWithBytes:imtools_icon length:sizeof imtools_icon]];
    icon.size = NSMakeSize(18, 18);
    icon.template = YES;
    icon.accessibilityDescription = @"pstray";
    status.button.image = icon;
    if (!icon)
      status.button.title = @"pst";
    status.button.accessibilityLabel = @"pstray";
    mac_status(@"pstray");
    status.menu = m;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      uint32_t available = pstray_writers();
      dispatch_async(dispatch_get_main_queue(), ^{
        set_writers(available);
      });
    });
    [NSApp run];
  }
  return 0;
}

#elif defined(_WIN32)
#include "../common/windows_argv.h"
#include "../desktop/icon_resource.h"
#include <math.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>

enum { WM_TRAY = WM_APP + 1, WM_CAPTURE_DONE, WM_WRITERS_READY };

static DWORD WINAPI query_writers(void *window) {
  PostMessageA((HWND)window, WM_WRITERS_READY, (WPARAM)pstray_writers(), 0);
  return 0;
}

static NOTIFYICONDATAA nid = {.cbSize = sizeof nid, .uID = 1};
static UINT taskbar_created;
static bool tray_version_four;
static HWND menu_foreground;
static HANDLE capture_thread, capture_stop;

static void find_pst(char *out, size_t n) {
  if (imtools_sibling(out, n, "pst"))
    return;
  const char *path = getenv("PATH");
  DWORD found = path && *path ? SearchPathA(path, "pst.exe", NULL, (DWORD)n, out, NULL) : 0;
  if (!found || found >= n)
    *out = 0;
}

static void balloon(const char *text, bool error) {
  NOTIFYICONDATAA b = nid;
  b.uFlags = NIF_INFO, b.dwInfoFlags = error ? NIIF_WARNING : NIIF_INFO;
  snprintf(b.szInfoTitle, sizeof b.szInfoTitle, "pst");
  snprintf(b.szInfo, sizeof b.szInfo, "%s", text);
  Shell_NotifyIconA(NIM_MODIFY, &b);
}

static void config_error(const char *message) { balloon(message, true); }
static void login_error(const char *message) { balloon(message, true); }

typedef struct {
  char pst[MAX_PATH], space[1024], focused_source[32];
  char *argv[9];
  bool interactive, error;
  HANDLE input, control;
  char result[512];
} Capture;

static Capture *capture_job;

static DWORD capture_done(Capture *job, const char *text, bool error) {
  snprintf(job->result, sizeof job->result, "%s", text);
  job->error = error;
  PostMessageA(nid.hWnd, WM_CAPTURE_DONE, 0, (LPARAM)job);
  return 0;
}

static void win_finish_recording(void) {
  if (capture_job && capture_job->control) {
    CloseHandle(capture_job->control);
    capture_job->control = NULL;
    finishing = true;
  }
}

static void finish_capture(bool cancel) {
  if (!capturing)
    return;
  if (recording)
    win_finish_recording();
  else if (cancel && capture_stop)
    SetEvent(capture_stop);
  WaitForSingleObject(capture_thread, INFINITE);
  CloseHandle(capture_thread);
  if (!cancel && *capture_job->result && (capture_job->error || notifications))
    balloon(capture_job->result, capture_job->error);
  MSG message;
  PeekMessageA(&message, nid.hWnd, WM_CAPTURE_DONE, WM_CAPTURE_DONE, PM_REMOVE);
  if (capture_job->input)
    CloseHandle(capture_job->input);
  free(capture_job);
  capture_job = NULL;
  recording = finishing = capturing = false;
  snprintf(nid.szTip, sizeof nid.szTip, "pst: click for a region or window");
  Shell_NotifyIconA(NIM_MODIFY, &nid);
}
static DWORD WINAPI capture(LPVOID arg) {
  Capture *job = arg;
  char pst[MAX_PATH], line[2048] = "", out[512] = "";
  memcpy(pst, job->pst, sizeof pst);
  bool quoted = imtools_windows_command(line, sizeof line, job->argv);
  bool interactive = job->interactive;
  if (!quoted)
    return capture_done(job, "pst command too long", true);
  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  HANDLE rd, wr;
  if (!CreatePipe(&rd, &wr, &sa, 0))
    return capture_done(job, "cannot create pst output pipe", true);
  HANDLE input =
      job->input ? job->input
                 : CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
  PROCESS_INFORMATION pi;
  BOOL ok = input != INVALID_HANDLE_VALUE && SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0) &&
            imtools_windows_spawn(pst, line, input, wr, wr, &pi);
  if (!job->input && input != INVALID_HANDLE_VALUE)
    CloseHandle(input);
  CloseHandle(wr);
  DWORD n, used = 0, code = 1, start = GetTickCount();
  bool read_ok = true, timed_out = false, cancelled = false;
  char chunk[4096];
  while (ok) {
    if (WaitForSingleObject(capture_stop, 0) == WAIT_OBJECT_0) {
      cancelled = true;
      break;
    }
    if (!interactive && GetTickCount() - start >= 120000) {
      timed_out = true;
      break;
    }
    DWORD available = 0;
    if (!PeekNamedPipe(rd, NULL, 0, NULL, &available, NULL)) {
      read_ok = GetLastError() == ERROR_BROKEN_PIPE;
      break;
    }
    if (available) {
      DWORD size = available < sizeof chunk ? available : sizeof chunk;
      if (!ReadFile(rd, chunk, size, &n, NULL)) {
        read_ok = GetLastError() == ERROR_BROKEN_PIPE;
        break;
      }
      for (DWORD i = 0; i < n && used < sizeof out - 1; i++)
        out[used++] = chunk[i];
    } else {
      if (WaitForSingleObject(pi.hProcess, 0) == WAIT_OBJECT_0)
        break;
      WaitForSingleObject(capture_stop, 50);
    }
  }
  out[used] = 0;
  while (used && (out[used - 1] == '\n' || out[used - 1] == '\r'))
    out[--used] = 0;
  if (ok) {
    HANDLE wait_for[] = {capture_stop, pi.hProcess};
    DWORD elapsed = GetTickCount() - start;
    DWORD wait_ms = interactive ? INFINITE : elapsed >= 120000 ? 0 : 120000 - elapsed;
    if (!cancelled && !timed_out && read_ok) {
      DWORD waited = WaitForMultipleObjects(2, wait_for, FALSE, wait_ms);
      cancelled = waited == WAIT_OBJECT_0;
      timed_out = waited == WAIT_TIMEOUT;
      read_ok = waited != WAIT_FAILED;
    }
    if (cancelled || timed_out || !read_ok) {
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 2000);
    }
    read_ok = read_ok && GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
  }
  CloseHandle(rd);
  if (cancelled)
    return capture_done(job, "", false);
  if (!ok)
    return capture_done(job, "cannot start pst.exe", true);
  if (timed_out)
    return capture_done(job, "pst timed out", true);
  if (!read_ok)
    return capture_done(job, "cannot read pst result", true);
  if (code == 0)
    return capture_done(job, *out ? out : "Copied to the clipboard", false);
  if (*out)
    return capture_done(job, out, true);
  if (code != 1 || !interactive)
    return capture_done(job, "Capture failed", true);
  return capture_done(job, "", false);
}

static void run(const char *action) {
  if (!strcmp(action, "quit")) {
    finish_capture(true);
    PostQuitMessage(0);
    return;
  }
  if (!strcmp(action, "stop"))
    return win_finish_recording();
  if (!strcmp(action, "cancel"))
    return finish_capture(true);
  if (capturing && is_capture(action))
    return;
  char dir[1024];
  if (needs_shots_dir(action) && !make_shots_dir(dir, sizeof dir)) {
    balloon("cannot create screenshots folder", true);
    return;
  }
  if (!strcmp(action, "open")) {
    if ((INT_PTR)ShellExecuteA(NULL, "open", dir, NULL, NULL, SW_SHOWNORMAL) <= 32)
      balloon("cannot open screenshots folder", true);
  } else {
    Capture *job = calloc(1, sizeof *job);
    if (!job) {
      balloon("not enough memory for capture", true);
      return;
    }
    find_pst(job->pst, sizeof job->pst);
    bool movie = is_record(action);
    job->interactive = movie || !strcmp(action, "edit") || !strcmp(action, "@") || !strcmp(action, "-p");
    int argc = pst_args(action, job->pst, job->argv, job->space);
    if (argc < 0) {
      free(job);
      balloon("screenshot path too long", true);
      return;
    }
    if (!strcmp(action, ".") && menu_foreground) {
      // SetForegroundWindow for the tray popup can change the window that pst would see.
      snprintf(job->focused_source, sizeof job->focused_source, "%" PRIdPTR, (intptr_t)menu_foreground);
      job->argv[argc - 2] = job->focused_source;
    }
    if (movie) {
      SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
      if (!CreatePipe(&job->input, &job->control, &sa, 0) ||
          !SetHandleInformation(job->control, HANDLE_FLAG_INHERIT, 0)) {
        if (job->input)
          CloseHandle(job->input);
        if (job->control)
          CloseHandle(job->control);
        free(job);
        balloon("cannot create recording control pipe", true);
        return;
      }
    }
    ResetEvent(capture_stop);
    capture_thread = CreateThread(NULL, 0, capture, job, 0, NULL);
    if (!capture_thread) {
      if (movie) {
        CloseHandle(job->input);
        CloseHandle(job->control);
      }
      free(job);
      balloon("cannot start capture worker", true);
      return;
    }
    capture_job = job;
    recording = movie;
    finishing = false;
    capturing = true;
    snprintf(nid.szTip, sizeof nid.szTip, "%s", movie ? "Recording screen" : "pst is capturing");
    Shell_NotifyIconA(NIM_MODIFY, &nid);
  }
}

static void changed(void) {} // Windows rebuilds the popup whenever it opens.

static void show_menu(HWND h, POINT p) {
  refresh_login();
  HMENU m = CreatePopupMenu();
  if (!m)
    return;
  HMENU submenus[ITEMS + 1] = {m};
  for (int i = 0; i < ITEMS; i++) {
    const Item *item = &menu[i];
    HMENU parent = submenus[item->parent];
    if (!parent || !visible(item))
      continue;
    char label[96];
    MENUITEMINFOA info = {
        .cbSize = sizeof info,
        .fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING,
        .fType = item->kind == RADIO     ? MFT_RADIOCHECK
                 : item->kind == DIVIDER ? MFT_SEPARATOR
                                         : MFT_STRING,
        .fState = (checked(item) ? MFS_CHECKED : 0) | (!enabled(item) ? MFS_GRAYED : 0),
        .wID = i + 1,
        .dwTypeData = (char *)menu_label(i + 1, label, sizeof label),
    };
    if (item->kind == DIVIDER)
      info.fMask = MIIM_FTYPE;
    if (item->kind == SUBMENU) {
      info.hSubMenu = CreatePopupMenu();
      if (!info.hSubMenu)
        continue;
      info.fMask |= MIIM_SUBMENU;
    }
    if (InsertMenuItemA(parent, GetMenuItemCount(parent), TRUE, &info))
      submenus[i + 1] = info.hSubMenu;
    else if (info.hSubMenu)
      DestroyMenu(info.hSubMenu);
  }
  HWND foreground = GetForegroundWindow();
  SetForegroundWindow(h); // Foreground ownership lets an outside click dismiss the popup.
  int chosen = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, NULL);
  PostMessageA(h, WM_NULL, 0, 0);
  DestroyMenu(m);
  if (chosen) {
    menu_foreground = foreground;
    choose(chosen - 1);
    menu_foreground = NULL;
  } else
    Shell_NotifyIconA(NIM_SETFOCUS, &nid);
}

static bool read_color_setting(const wchar_t *key, const wchar_t *name, DWORD *value) {
  DWORD size = sizeof *value;
  return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, NULL, value, &size) == ERROR_SUCCESS;
}

static double srgb_luminance(BYTE channel) {
  double srgb = channel / 255.0;
  return srgb <= 0.04045 ? srgb / 12.92 : pow((srgb + 0.055) / 1.055, 2.4);
}

static COLORREF tray_icon_color(void) {
  HIGHCONTRASTW contrast = {.cbSize = sizeof contrast};
  if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof contrast, &contrast, 0) &&
      (contrast.dwFlags & HCF_HIGHCONTRASTON))
    return GetSysColor(COLOR_BTNTEXT);
  const wchar_t *personalize = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
  DWORD light, colored, accent;
  if (read_color_setting(personalize, L"SystemUsesLightTheme", &light) && light)
    return RGB(0, 0, 0);
  if (read_color_setting(personalize, L"ColorPrevalence", &colored) && colored &&
      read_color_setting(L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"StartColorMenu",
                         &accent)) {
    // Use the Start accent as an estimate of the tinted taskbar background.
    double background = 0.2126 * srgb_luminance(GetRValue(accent)) + 0.7152 * srgb_luminance(GetGValue(accent)) +
                        0.0722 * srgb_luminance(GetBValue(accent));
    if (background > 0.17913)
      return RGB(0, 0, 0);
  }
  return RGB(255, 255, 255);
}

static void tray_icon_size(int *width, int *height) {
  APPBARDATA bar = {.cbSize = sizeof bar};
  HMONITOR monitor =
      SHAppBarMessage(ABM_GETTASKBARPOS, &bar) ? MonitorFromRect(&bar.rc, MONITOR_DEFAULTTOPRIMARY) : NULL;
  HMODULE shcore = monitor ? LoadLibraryExW(L"shcore.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32) : NULL;
  typedef HRESULT(WINAPI * MonitorScale)(HMONITOR, DEVICE_SCALE_FACTOR *);
  MonitorScale monitor_scale = shcore ? (MonitorScale)(void *)GetProcAddress(shcore, "GetScaleFactorForMonitor") : NULL;
  DEVICE_SCALE_FACTOR scale;
  bool scaled = monitor_scale && SUCCEEDED(monitor_scale(monitor, &scale));
  if (shcore)
    FreeLibrary(shcore);
  if (scaled) {
    typedef int(WINAPI * MetricsForDpi)(int, UINT);
    MetricsForDpi metrics =
        (MetricsForDpi)(void *)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetSystemMetricsForDpi");
    UINT dpi = MulDiv(USER_DEFAULT_SCREEN_DPI, scale, 100);
    *width = metrics ? metrics(SM_CXSMICON, dpi) : MulDiv(16, scale, 100);
    *height = metrics ? metrics(SM_CYSMICON, dpi) : MulDiv(16, scale, 100);
  } else {
    *width = GetSystemMetrics(SM_CXSMICON);
    *height = GetSystemMetrics(SM_CYSMICON);
  }
}

static HICON themed_tray_icon(HINSTANCE inst, int width, int height, COLORREF color) {
  if (width <= 0 || height <= 0)
    return NULL;
  HICON mask = LoadImageW(inst, MAKEINTRESOURCEW(IMTOOLS_TRAY_TEMPLATE), IMAGE_ICON, width, height, LR_DEFAULTCOLOR);
  if (!mask)
    return NULL;
  ICONINFO original;
  BOOL decoded = GetIconInfo(mask, &original);
  DestroyIcon(mask);
  if (!decoded)
    return NULL;

  BITMAPINFO info = {
      .bmiHeader = {
          .biSize = sizeof info.bmiHeader, .biWidth = width, .biHeight = -height, .biPlanes = 1, .biBitCount = 32}};
  RGBQUAD *pixels;
  HDC screen = original.hbmColor ? GetDC(NULL) : NULL;
  HBITMAP image = screen ? CreateDIBSection(screen, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0) : NULL;
  HICON icon = NULL;
  if (image && GetDIBits(screen, original.hbmColor, 0, height, pixels, &info, DIB_RGB_COLORS) == height) {
    bool visible = false;
    for (size_t i = 0; i < (size_t)width * height; i++) {
      BYTE alpha = pixels[i].rgbReserved;
      pixels[i].rgbBlue = (GetBValue(color) * alpha + 127) / 255;
      pixels[i].rgbGreen = (GetGValue(color) * alpha + 127) / 255;
      pixels[i].rgbRed = (GetRValue(color) * alpha + 127) / 255;
      visible |= alpha != 0;
    }
    if (visible) {
      ICONINFO icon_info = {.fIcon = TRUE, .hbmColor = image, .hbmMask = original.hbmMask};
      icon = CreateIconIndirect(&icon_info);
    }
  }
  if (image)
    DeleteObject(image);
  if (screen)
    ReleaseDC(NULL, screen);
  if (original.hbmColor)
    DeleteObject(original.hbmColor);
  DeleteObject(original.hbmMask);
  return icon;
}

static void update_tray_icon(bool add) {
  static int last_width, last_height;
  static COLORREF last_color;
  if (!nid.hWnd)
    return;
  int width, height;
  tray_icon_size(&width, &height);
  COLORREF color = tray_icon_color();
  HICON previous = nid.hIcon, next = NULL;
  bool themed = false;
  if (!previous || width != last_width || height != last_height || color != last_color) {
    HINSTANCE inst = GetModuleHandleW(NULL);
    next = themed_tray_icon(inst, width, height, color);
    themed = next != NULL;
    if (!next && !previous) {
      next = LoadImageW(inst, MAKEINTRESOURCEW(IMTOOLS_APP_ICON), IMAGE_ICON, width, height, 0);
      if (!next)
        next = CopyIcon(LoadIcon(NULL, IDI_APPLICATION));
    }
  }
  NOTIFYICONDATAA notify = nid;
  if (next)
    notify.hIcon = next;
  if (!notify.hIcon)
    return;
  if (add) {
    notify.uVersion = NOTIFYICON_VERSION_4;
    tray_version_four = (Shell_NotifyIconA(NIM_ADD, &notify) || Shell_NotifyIconA(NIM_MODIFY, &notify)) &&
                        Shell_NotifyIconA(NIM_SETVERSION, &notify);
  } else if (next) {
    notify.uFlags = NIF_ICON;
    if (!Shell_NotifyIconA(NIM_MODIFY, &notify)) {
      DestroyIcon(next);
      return;
    }
  }
  if (next) {
    nid.hIcon = next;
    if (themed) {
      last_width = width;
      last_height = height;
      last_color = color;
    }
    if (previous)
      DestroyIcon(previous);
  }
}

static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_WRITERS_READY)
    set_writers((uint32_t)wp);
  else if (msg == WM_CAPTURE_DONE && capture_job == (Capture *)lp)
    finish_capture(false);
  else if (msg == WM_TRAY) {
    UINT event = LOWORD(lp);
    if (tray_version_four ? event == NIN_SELECT || event == NIN_KEYSELECT : event == WM_LBUTTONUP)
      run("@");
    else if (event == WM_CONTEXTMENU || (!tray_version_four && event == WM_RBUTTONUP)) {
      POINT p = {GET_X_LPARAM(wp), GET_Y_LPARAM(wp)};
      if (tray_version_four || GetCursorPos(&p))
        show_menu(h, p);
    }
  } else if (taskbar_created && msg == taskbar_created)
    update_tray_icon(true);
  else if (msg == WM_THEMECHANGED || msg == WM_SETTINGCHANGE || msg == WM_SYSCOLORCHANGE ||
           msg == WM_DWMCOLORIZATIONCOLORCHANGED || msg == WM_DISPLAYCHANGE || msg == WM_DPICHANGED)
    update_tray_icon(false);
  else
    return DefWindowProcA(h, msg, wp, lp);
  return 0;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
  (void)prev, (void)cmd, (void)show;
  if (__argc > 1 && strcmp(__argv[1], "--pstray-login") && AttachConsole(ATTACH_PARENT_PROCESS)) {
    if (_fileno(stdout) < 0 || _get_osfhandle(_fileno(stdout)) < 0)
      freopen("CONOUT$", "w", stdout);
    if (_fileno(stderr) < 0 || _get_osfhandle(_fileno(stderr)) < 0)
      freopen("CONOUT$", "w", stderr);
  }
  int result = options(__argc, __argv);
  if (result >= 0)
    return result;
  load();
  taskbar_created = RegisterWindowMessageA("TaskbarCreated");
  WNDCLASSA wc = {.lpfnWndProc = proc, .hInstance = inst, .lpszClassName = "pstray"};
  if (!RegisterClassA(&wc))
    return 1;
  nid.hWnd = CreateWindowA("pstray", "pstray", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, inst, NULL);
  if (!nid.hWnd)
    return 1;
  nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
  nid.uCallbackMessage = WM_TRAY;
  snprintf(nid.szTip, sizeof nid.szTip, "pst: click for a region or window");
  capture_stop = CreateEventA(NULL, TRUE, FALSE, NULL);
  if (!capture_stop) {
    DestroyWindow(nid.hWnd);
    return 1;
  }
  update_tray_icon(true);
  if (!nid.hIcon) {
    CloseHandle(capture_stop);
    DestroyWindow(nid.hWnd);
    return 1;
  }
  HANDLE probe = CreateThread(NULL, 0, query_writers, nid.hWnd, 0, NULL);
  if (probe)
    CloseHandle(probe);
  else
    set_writers(0);
  for (MSG m; GetMessageA(&m, NULL, 0, 0) > 0;)
    TranslateMessage(&m), DispatchMessageA(&m);
  finish_capture(true);
  CloseHandle(capture_stop);
  Shell_NotifyIconA(NIM_DELETE, &nid);
  DestroyIcon(nid.hIcon);
  DestroyWindow(nid.hWnd);
  return 0;
}

#else
#include "../common/process.h"
#include <dbus/dbus.h>
#include "pstray_icon.h"
#include <sys/stat.h>

#define ITEM_PATH "/StatusNotifierItem"
#define MENU_PATH "/MenuBar"
#define WATCHER "org.kde.StatusNotifierWatcher"
#define TRAY_ICON "org.imtools.pstray-symbolic"

static DBusConnection *bus;
static char bus_name[64];
static const char *tray_icon = "";
static uint32_t revision = 1;
static pid_t capture_worker;
static int record_control = -1;
static volatile sig_atomic_t quitting;

static bool installed_tray_icon(const char *dir, size_t length, const char *subdir) {
  char path[PATH_MAX];
  if (!length || dir[0] != '/' || length >= sizeof path)
    return false;
  int n =
      snprintf(path, sizeof path, "%.*s%s/icons/hicolor/scalable/status/" TRAY_ICON ".svg", (int)length, dir, subdir);
  struct stat st;
  return n > 0 && (size_t)n < sizeof path && !stat(path, &st) && S_ISREG(st.st_mode) && !access(path, R_OK);
}

static const char *tray_icon_name(void) {
  const char *home = getenv("XDG_DATA_HOME");
  if (home && *home == '/') {
    if (installed_tray_icon(home, strlen(home), ""))
      return TRAY_ICON;
  } else {
    home = getenv("HOME");
    if (home && installed_tray_icon(home, strlen(home), "/.local/share"))
      return TRAY_ICON;
  }
  const char *dirs = getenv("XDG_DATA_DIRS");
  if (!dirs || !*dirs)
    dirs = "/usr/local/share:/usr/share";
  for (;;) {
    size_t length = strcspn(dirs, ":");
    if (installed_tray_icon(dirs, length, ""))
      return TRAY_ICON;
    if (!dirs[length])
      return "";
    dirs += length + 1;
  }
}

static void find_pst(char *out, size_t n) {
  if (!imtools_sibling(out, n, "pst"))
    snprintf(out, n, "pst");
}

static const char *notification_text(const char *text) {
  return dbus_validate_utf8(text, NULL) ? text : "pst returned non-UTF-8 output";
}

static void notify(const char *summary, const char *body) {
  body = notification_text(body);
  DBusConnection *c = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
  if (!c)
    return;
  DBusMessage *m = dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
                                                "org.freedesktop.Notifications", "Notify");
  DBusMessageIter it, sub;
  const char *app = "pstray", *icon = "camera-photo";
  uint32_t replaces = 0;
  int32_t timeout = 4000;
  if (!m) {
    dbus_connection_close(c);
    dbus_connection_unref(c);
    return;
  }
  dbus_message_iter_init_append(m, &it);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &app);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &replaces);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &icon);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &summary);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &body);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &sub), dbus_message_iter_close_container(&it, &sub);
  dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &sub), dbus_message_iter_close_container(&it, &sub);
  dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &timeout);
  DBusMessage *reply = dbus_connection_send_with_reply_and_block(c, m, 2000, NULL);
  if (reply)
    dbus_message_unref(reply);
  dbus_message_unref(m), dbus_connection_close(c), dbus_connection_unref(c);
}

static void config_error(const char *message) {
  fprintf(stderr, "pstray: %s\n", message);
  notify("Screenshot settings", message);
}

// Reap the child within the same deadline as its output, including after pipe EOF.
static int capture_status(pid_t child, int64_t deadline) {
  for (;;) {
    int status;
    pid_t got = waitpid(child, &status, WNOHANG);
    if (got == child)
      return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (got < 0 && errno != EINTR)
      return -1;
    int64_t now = deadline ? monotonic_ms() : 0;
    if (quitting || (deadline && (now < 0 || now >= deadline))) {
      kill(child, SIGKILL);
      imtools_wait_status(child);
      return now < 0 ? -1 : -2;
    }
    int remaining = !deadline || deadline - now > 100 ? 100 : (int)(deadline - now);
    if (poll(NULL, 0, remaining) < 0 && errno != EINTR) {
      kill(child, SIGKILL);
      imtools_wait_status(child);
      return -1;
    }
  }
}

static void login_error(const char *message) {
  fprintf(stderr, "pstray: %s\n", message);
  notify("Start at Login", message);
}

static bool child_running(pid_t child) {
  siginfo_t status = {0};
  int result;
  do
    result = waitid(P_PID, child, &status, WEXITED | WNOHANG | WNOWAIT);
  while (result < 0 && errno == EINTR);
  return !result && !status.si_pid;
}

static bool linux_running(void *data) { return !quitting && child_running(*(pid_t *)data); }

static void linux_finish_recording(void) {
  if (record_control >= 0) {
    close(record_control);
    record_control = -1;
    finishing = true;
    changed();
  }
}

static void capture_finished(void) {
  if (record_control >= 0)
    close(record_control);
  record_control = -1;
  capture_worker = 0;
  recording = finishing = capturing = false;
  changed();
}

static void stop_capture(void) {
  if (!capture_worker)
    return;
  if (recording) {
    linux_finish_recording();
    imtools_wait_status(capture_worker);
    return capture_finished();
  }
  kill(-capture_worker, SIGTERM);
  for (int i = 0; i < 20 && child_running(capture_worker); i++)
    poll(NULL, 0, 25);
  // Keep the group leader unreaped until any remaining capture descendants are stopped.
  kill(-capture_worker, SIGKILL);
  imtools_wait_status(capture_worker);
  capture_finished();
}

static void on_quit(int signal) {
  (void)signal;
  quitting = 1;
}

static void run(const char *action) {
  if (!strcmp(action, "quit")) {
    quitting = 1;
    return;
  }
  if (!strcmp(action, "stop"))
    return linux_finish_recording();
  if (!strcmp(action, "cancel"))
    return stop_capture();
  bool opening = !strcmp(action, "open");
  if (capturing && !opening)
    return;
  char pst[1024], dir[1024], space[1024], *argv[9], out[1024];
  bool movie = is_record(action);
  int control[2] = {-1, -1};
  if (movie && pipe2(control, O_CLOEXEC)) {
    notify("Recording failed", "cannot create control pipe");
    return;
  }
  pid_t worker = fork();
  if (worker < 0) {
    if (movie)
      close(control[0]), close(control[1]);
    notify("Capture failed", "cannot start capture worker");
    return;
  }
  if (worker) {
    if (movie) {
      close(control[0]);
      record_control = control[1];
    }
    if (!opening) {
      recording = movie;
      finishing = false;
      setpgid(worker, worker);
      capture_worker = worker;
      capturing = true;
      changed();
    }
    return;
  }
  if (record_control >= 0)
    close(record_control);
  int bus_fd;
  if (bus && dbus_connection_get_unix_fd(bus, &bus_fd))
    close(bus_fd);
  if (movie) {
    close(control[1]);
    if (control[0] == STDIN_FILENO) {
      if (fcntl(STDIN_FILENO, F_SETFD, 0) < 0)
        _exit(1);
    } else {
      if (dup2(control[0], STDIN_FILENO) < 0)
        _exit(1);
      close(control[0]);
    }
  }
  if (opening ? setsid() < 0 : setpgid(0, 0) < 0)
    _exit(1);
  if (needs_shots_dir(action) && !make_shots_dir(dir, sizeof dir)) {
    notify("Capture failed", "cannot create screenshots folder");
    _exit(1);
  }
  if (opening) {
    execlp("xdg-open", "xdg-open", dir, (char *)NULL);
    notify("Cannot open screenshots folder", "");
    _exit(1);
  }
  find_pst(pst, sizeof pst);
  if (pst_args(action, pst, argv, space) < 0) {
    notify("Capture failed", "screenshot path too long");
    _exit(1);
  }
  int fd[2];
  if (pipe(fd)) {
    notify("Capture failed", "cannot create output pipe");
    _exit(1);
  }
  pid_t child = fork();
  if (!child) {
    close(fd[0]);
    if (dup2(fd[1], 1) < 0 || dup2(fd[1], 2) < 0)
      _exit(126);
    if (fd[1] > 2)
      close(fd[1]);
    execvp(pst, argv);
    _exit(127);
  }
  close(fd[1]);
  if (child < 0) {
    close(fd[0]);
    notify("Capture failed", "cannot start pst");
    _exit(1);
  }
  bool interactive = movie || !strcmp(action, "edit") || !strcmp(action, "@") || !strcmp(action, "-p");
  int64_t started = monotonic_ms();
  int64_t deadline = interactive ? 0 : started < 0 ? -1 : started + 120000;
  int output_status = deadline < 0 ? -1 : capture_output(fd[0], out, sizeof out, deadline, linux_running, &child);
  close(fd[0]);
  if (output_status || quitting)
    kill(child, movie ? SIGTERM : SIGKILL);
  int code = (output_status || movie) ? imtools_wait_status(child) : capture_status(child, deadline);
  if (quitting)
    _exit(0);
  if (output_status || code == -2)
    notify("Capture failed", output_status == 1 || code == -2 ? "pst timed out" : "cannot read pst output");
  else if (code < 0)
    notify("Capture failed", "Cannot confirm the capture result");
  else if (code == 127)
    notify("pst not found", "install pst or put it next to pstray");
  else if (code == 0) {
    if (notifications)
      notify(movie                  ? "Recording"
             : strcmp(action, "-p") ? "Screenshot"
                                    : "Color",
             *out ? out : "Copied to the clipboard");
  } else if (*out)
    notify("Capture failed", out);
  else if (code != 1 || (strcmp(action, "-p") && strcmp(action, "@")))
    notify("Capture failed", "");
  _exit(0);
}

static void basic(DBusMessageIter *it, int type, const void *value) {
  DBusMessageIter v;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, (char[]){type, 0}, &v);
  dbus_message_iter_append_basic(&v, type, value);
  dbus_message_iter_close_container(it, &v);
}

static void entry(DBusMessageIter *dict, const char *key, int type, const void *value) {
  DBusMessageIter e;
  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &e);
  dbus_message_iter_append_basic(&e, DBUS_TYPE_STRING, &key);
  basic(&e, type, value);
  dbus_message_iter_close_container(dict, &e);
}

enum { TRAY_PIXMAP_EDGE = 32, TRAY_PIXMAP_LENGTH = TRAY_PIXMAP_EDGE * TRAY_PIXMAP_EDGE * 4 };

static uint32_t icon_u32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static const uint8_t *tray_pixmap(void) {
  enum { directory_header = 6, entry_size = 16, dib_header = 40 };
  const size_t size = sizeof imtools_icon;
  if (size < directory_header || icon_u32(imtools_icon) != 0x00010000)
    return NULL;
  size_t entries = imtools_icon[4] | (size_t)imtools_icon[5] << 8;
  if (entries > (size - directory_header) / entry_size)
    return NULL;
  size_t directory_size = directory_header + entries * entry_size;
  for (size_t i = directory_header; i < directory_size; i += entry_size) {
    const uint8_t *entry = imtools_icon + i;
    if (entry[0] != TRAY_PIXMAP_EDGE || entry[1] != TRAY_PIXMAP_EDGE)
      continue;
    uint32_t length = icon_u32(entry + 8), offset = icon_u32(entry + 12);
    if (length < dib_header + TRAY_PIXMAP_LENGTH || offset < directory_size || offset > size || length > size - offset)
      continue;
    const uint8_t *dib = imtools_icon + offset;
    if (icon_u32(dib) == dib_header && icon_u32(dib + 4) == TRAY_PIXMAP_EDGE &&
        icon_u32(dib + 8) == TRAY_PIXMAP_EDGE * 2 && dib[12] == 1 && dib[13] == 0 && dib[14] == 32 && dib[15] == 0 &&
        !icon_u32(dib + 16) && !icon_u32(dib + 32))
      return dib + dib_header;
  }
  return NULL;
}

static void pixmap(DBusMessageIter *it) { // The IconPixmap value stores ARGB32 in network byte order.
  DBusMessageIter v, a;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "a(iiay)", &v);
  dbus_message_iter_open_container(&v, DBUS_TYPE_ARRAY, "(iiay)", &a);
  const uint8_t *bgra = tray_pixmap();
  if (bgra) {
    const int32_t edge = TRAY_PIXMAP_EDGE;
    uint8_t bytes[TRAY_PIXMAP_LENGTH];
    const uint8_t *pixels = bytes;
    // The DIB stores bottom-up BGRA rows.
    for (int y = 0; y < edge; y++) {
      const uint8_t *source = bgra + (edge - y - 1) * edge * 4;
      uint8_t *dest = bytes + y * edge * 4;
      for (int x = 0; x < edge * 4; x += 4) {
        dest[x] = source[x + 3];
        dest[x + 1] = source[x + 2];
        dest[x + 2] = source[x + 1];
        dest[x + 3] = source[x];
      }
    }
    DBusMessageIter s, b;
    dbus_message_iter_open_container(&a, DBUS_TYPE_STRUCT, NULL, &s);
    dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &edge);
    dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &edge);
    dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "y", &b);
    dbus_message_iter_append_fixed_array(&b, DBUS_TYPE_BYTE, &pixels, TRAY_PIXMAP_LENGTH);
    dbus_message_iter_close_container(&s, &b);
    dbus_message_iter_close_container(&a, &s);
  }
  dbus_message_iter_close_container(&v, &a), dbus_message_iter_close_container(it, &v);
}

static void tooltip(DBusMessageIter *it) {
  const char *icon = "", *title = "pstray";
  const char *text = "Click to capture a region or window. Right-click for capture options.";
  DBusMessageIter v, s, images;
  dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "(sa(iiay)ss)", &v);
  dbus_message_iter_open_container(&v, DBUS_TYPE_STRUCT, NULL, &s);
  dbus_message_iter_append_basic(&s, DBUS_TYPE_STRING, &icon);
  dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "(iiay)", &images);
  dbus_message_iter_close_container(&s, &images);
  dbus_message_iter_append_basic(&s, DBUS_TYPE_STRING, &title);
  dbus_message_iter_append_basic(&s, DBUS_TYPE_STRING, &text);
  dbus_message_iter_close_container(&v, &s);
  dbus_message_iter_close_container(it, &v);
}

static bool property(bool on_menu, const char *name, DBusMessageIter *it) {
  const char *s = NULL, *path = MENU_PATH;
  dbus_bool_t no = FALSE;
  uint32_t version = 3;
  int32_t window = 0;
  if (on_menu) {
    if (!strcmp(name, "Version"))
      return basic(it, DBUS_TYPE_UINT32, &version), true;
    s = !strcmp(name, "TextDirection") ? "ltr" : !strcmp(name, "Status") ? "normal" : NULL;
  } else {
    if (!strcmp(name, "ItemIsMenu"))
      return basic(it, DBUS_TYPE_BOOLEAN, &no), true;
    if (!strcmp(name, "Menu"))
      return basic(it, DBUS_TYPE_OBJECT_PATH, &path), true;
    if (!strcmp(name, "WindowId"))
      return basic(it, DBUS_TYPE_INT32, &window), true;
    if (!strcmp(name, "IconPixmap"))
      return pixmap(it), true;
    if (!strcmp(name, "ToolTip"))
      return tooltip(it), true;
    s = !strcmp(name, "Category")   ? "ApplicationStatus"
        : !strcmp(name, "Id")       ? "pstray"
        : !strcmp(name, "Title")    ? "pstray"
        : !strcmp(name, "Status")   ? "Active"
        : !strcmp(name, "IconName") ? tray_icon
                                    : NULL;
  }
  if (s)
    basic(it, DBUS_TYPE_STRING, &s);
  return s;
}

static const char *const item_props[] = {"Category", "Id",         "Title", "Status",   "IconName", "IconPixmap",
                                         "ToolTip",  "ItemIsMenu", "Menu",  "WindowId", NULL};
static const char *const menu_props[] = {"Version", "TextDirection", "Status", NULL};

static bool requested(DBusMessageIter *filter, const char *name) {
  DBusMessageIter it = *filter;
  if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_INVALID)
    return true;
  do {
    const char *key;
    dbus_message_iter_get_basic(&it, &key);
    if (!strcmp(key, name))
      return true;
  } while (dbus_message_iter_next(&it));
  return false;
}

static void item_entry(DBusMessageIter *dict, DBusMessageIter *filter, const char *key, int type, const void *value) {
  if (requested(filter, key))
    entry(dict, key, type, value);
}

// Menu IDs start at one, with zero reserved for the root.
static void item(DBusMessageIter *dict, int id, DBusMessageIter *filter) {
  if (!id || menu[id - 1].kind == SUBMENU) {
    const char *kids = "submenu";
    item_entry(dict, filter, "children-display", DBUS_TYPE_STRING, &kids);
    if (!id)
      return;
  }
  const Item *it = &menu[id - 1];
  if (it->kind == DIVIDER) {
    const char *type = "separator";
    item_entry(dict, filter, "type", DBUS_TYPE_STRING, &type);
    return;
  }
  const char *toggle = it->kind == RADIO ? "radio" : "checkmark";
  dbus_bool_t available = enabled(it), shown = visible(it);
  int32_t state = checked(it);
  char buf[96];
  const char *label = menu_label(id, buf, sizeof buf);
  item_entry(dict, filter, "label", DBUS_TYPE_STRING, &label);
  item_entry(dict, filter, "enabled", DBUS_TYPE_BOOLEAN, &available);
  if (id == STOP || id == CANCEL || id == MORE_FORMATS || it->var == &format)
    item_entry(dict, filter, "visible", DBUS_TYPE_BOOLEAN, &shown);
  if (it->kind == TOGGLE || it->kind == RADIO || it->kind == LOGIN) {
    item_entry(dict, filter, "toggle-type", DBUS_TYPE_STRING, &toggle);
    item_entry(dict, filter, "toggle-state", DBUS_TYPE_INT32, &state);
  }
}

static void node(DBusMessageIter *it, int32_t id, int32_t depth, DBusMessageIter *filter) {
  DBusMessageIter s, d, kids, v;
  dbus_message_iter_open_container(it, DBUS_TYPE_STRUCT, NULL, &s);
  dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &id);
  dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "{sv}", &d);
  item(&d, id, filter);
  dbus_message_iter_close_container(&s, &d);
  dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "v", &kids);
  for (int i = 0; depth != 0 && i < ITEMS; i++) {
    if (menu[i].parent != id)
      continue;
    dbus_message_iter_open_container(&kids, DBUS_TYPE_VARIANT, "(ia{sv}av)", &v);
    node(&v, i + 1, depth < 0 ? -1 : depth - 1, filter);
    dbus_message_iter_close_container(&kids, &v);
  }
  dbus_message_iter_close_container(&s, &kids);
  dbus_message_iter_close_container(it, &s);
}

static void changed(void) {
  DBusMessage *sig = dbus_message_new_signal(MENU_PATH, "com.canonical.dbusmenu", "LayoutUpdated");
  int32_t parent = 0;
  revision++;
  if (!sig)
    return;
  dbus_message_append_args(sig, DBUS_TYPE_UINT32, &revision, DBUS_TYPE_INT32, &parent, DBUS_TYPE_INVALID);
  dbus_connection_send(bus, sig, NULL), dbus_message_unref(sig);
}

static const char item_introspection[] =
    "<node><interface name='org.kde.StatusNotifierItem'>"
    "<property name='Category' type='s' access='read'/><property name='Id' type='s' access='read'/>"
    "<property name='Title' type='s' access='read'/><property name='Status' type='s' access='read'/>"
    "<property name='IconName' type='s' access='read'/><property name='IconPixmap' type='a(iiay)' access='read'/>"
    "<property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
    "<property name='ItemIsMenu' type='b' access='read'/><property name='Menu' type='o' access='read'/>"
    "<property name='WindowId' type='i' access='read'/>"
    "<method name='Activate'><arg type='i'/><arg type='i'/></method>"
    "<method name='SecondaryActivate'><arg type='i'/><arg type='i'/></method>"
    "<method name='ContextMenu'><arg type='i'/><arg type='i'/></method>"
    "<method name='Scroll'><arg type='i'/><arg type='s'/></method></interface></node>";

static const char menu_introspection[] =
    "<node><interface name='com.canonical.dbusmenu'><property name='Version' type='u' access='read'/>"
    "<property name='TextDirection' type='s' access='read'/><property name='Status' type='s' access='read'/>"
    "<method name='GetLayout'><arg type='i' direction='in'/><arg type='i' direction='in'/><arg type='as' "
    "direction='in'/>"
    "<arg type='u' direction='out'/><arg type='(ia{sv}av)' direction='out'/></method>"
    "<method name='GetGroupProperties'><arg type='ai' direction='in'/><arg type='as' direction='in'/>"
    "<arg type='a(ia{sv})' direction='out'/></method>"
    "<method name='Event'><arg type='i' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='in'/>"
    "<arg type='u' direction='in'/></method>"
    "<method name='EventGroup'><arg type='a(isvu)' direction='in'/><arg type='ai' direction='out'/></method>"
    "<method name='AboutToShow'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
    "<method name='AboutToShowGroup'><arg type='ai' direction='in'/><arg type='ai' direction='out'/>"
    "<arg type='ai' direction='out'/></method>"
    "<signal name='LayoutUpdated'><arg type='u'/><arg type='i'/></signal></interface></node>";

enum {
  INTROSPECT,
  GET,
  GET_ALL,
  ACTIVATE,
  SECONDARY,
  CONTEXT,
  SCROLL,
  LAYOUT,
  GROUP,
  EVENT,
  EVENTS,
  ABOUT,
  ABOUT_GROUP
};
#define ITEM_IFACE "org.kde.StatusNotifierItem"
#define MENU_IFACE "com.canonical.dbusmenu"

static bool valid_id(int32_t id) { return id >= ROOT && id <= ITEMS; }

static void menu_event(int32_t id, DBusMessageIter *args) {
  const char *kind;
  dbus_message_iter_next(args);
  dbus_message_iter_get_basic(args, &kind);
  if (id && !strcmp(kind, "clicked"))
    choose(id - 1);
}

static void group_item(DBusMessageIter *group, int32_t id, DBusMessageIter *filter) {
  DBusMessageIter s, d;
  dbus_message_iter_open_container(group, DBUS_TYPE_STRUCT, NULL, &s);
  dbus_message_iter_append_basic(&s, DBUS_TYPE_INT32, &id);
  dbus_message_iter_open_container(&s, DBUS_TYPE_ARRAY, "{sv}", &d);
  item(&d, id, filter);
  dbus_message_iter_close_container(&s, &d);
  dbus_message_iter_close_container(group, &s);
}

static DBusMessage *call_reply(DBusMessage *m) {
  static const struct {
    const char *iface, *member, *signature;
    int method;
  } methods[] = {
      {"org.freedesktop.DBus.Introspectable", "Introspect", "", INTROSPECT},
      {"org.freedesktop.DBus.Properties", "Get", "ss", GET},
      {"org.freedesktop.DBus.Properties", "GetAll", "s", GET_ALL},
      {ITEM_IFACE, "Activate", "ii", ACTIVATE},
      {ITEM_IFACE, "SecondaryActivate", "ii", SECONDARY},
      {ITEM_IFACE, "ContextMenu", "ii", CONTEXT},
      {ITEM_IFACE, "Scroll", "is", SCROLL},
      {MENU_IFACE, "GetLayout", "iias", LAYOUT},
      {MENU_IFACE, "GetGroupProperties", "aias", GROUP},
      {MENU_IFACE, "Event", "isvu", EVENT},
      {MENU_IFACE, "EventGroup", "a(isvu)", EVENTS},
      {MENU_IFACE, "AboutToShow", "i", ABOUT},
      {MENU_IFACE, "AboutToShowGroup", "ai", ABOUT_GROUP},
  };
  const char *path = dbus_message_get_path(m), *iface = dbus_message_get_interface(m);
  const char *member = dbus_message_get_member(m);
  if (!path || (strcmp(path, MENU_PATH) && strcmp(path, ITEM_PATH)))
    return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_OBJECT, "no such object");
  bool on_menu = !strcmp(path, MENU_PATH);
  const char *object_iface = on_menu ? MENU_IFACE : ITEM_IFACE;
  int method = -1;
  for (size_t i = 0; iface && member && i < sizeof methods / sizeof *methods; i++) {
    if (strcmp(iface, methods[i].iface) || strcmp(member, methods[i].member))
      continue;
    if ((!strcmp(iface, ITEM_IFACE) || !strcmp(iface, MENU_IFACE)) && strcmp(iface, object_iface))
      break;
    if (!dbus_message_has_signature(m, methods[i].signature))
      return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "wrong method signature");
    method = methods[i].method;
    break;
  }
  if (method < 0)
    return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_METHOD, "no such method on this interface");

  DBusMessageIter args, ids, filter;
  dbus_message_iter_init(m, &args);
  const char *name = NULL;
  int32_t id = 0, depth = 0;
  if (method == GET || method == GET_ALL) {
    const char *on;
    dbus_message_iter_get_basic(&args, &on);
    if (strcmp(on, object_iface) && !(method == GET_ALL && !*on))
      return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_INTERFACE, "no such interface on this object");
    if (method == GET) {
      dbus_message_iter_next(&args);
      dbus_message_iter_get_basic(&args, &name);
    }
  } else if (method == LAYOUT || method == EVENT || method == ABOUT) {
    dbus_message_iter_get_basic(&args, &id);
    if (!valid_id(id))
      return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "invalid menu ID");
    if (method == LAYOUT) {
      dbus_message_iter_next(&args);
      dbus_message_iter_get_basic(&args, &depth);
      if (depth < -1)
        return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "invalid recursion depth");
      dbus_message_iter_next(&args);
      dbus_message_iter_recurse(&args, &filter);
    }
  } else if (method == GROUP) {
    dbus_message_iter_recurse(&args, &ids);
    DBusMessageIter check = ids;
    int count = 0;
    while (dbus_message_iter_get_arg_type(&check) != DBUS_TYPE_INVALID) {
      if (++count > 256)
        return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "too many menu IDs");
      dbus_message_iter_get_basic(&check, &id);
      if (!valid_id(id))
        return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "invalid menu ID");
      dbus_message_iter_next(&check);
    }
    dbus_message_iter_next(&args);
    dbus_message_iter_recurse(&args, &filter);
  }

  DBusMessage *reply = dbus_message_new_method_return(m);
  if (!reply)
    return NULL;
  DBusMessageIter it, sub, d;
  dbus_message_iter_init_append(reply, &it);
  switch (method) {
  case INTROSPECT: {
    const char *xml = on_menu ? menu_introspection : item_introspection;
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &xml);
    break;
  }
  case GET:
    if (!property(on_menu, name, &it)) {
      dbus_message_unref(reply);
      return dbus_message_new_error(m, DBUS_ERROR_UNKNOWN_PROPERTY, "no such property");
    }
    break;
  case GET_ALL: {
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &sub);
    const char *const *names = on_menu ? menu_props : item_props;
    for (size_t i = 0; names[i]; i++) {
      dbus_message_iter_open_container(&sub, DBUS_TYPE_DICT_ENTRY, NULL, &d);
      dbus_message_iter_append_basic(&d, DBUS_TYPE_STRING, &names[i]);
      property(on_menu, names[i], &d);
      dbus_message_iter_close_container(&sub, &d);
    }
    dbus_message_iter_close_container(&it, &sub);
    break;
  }
  case ACTIVATE:
    run("@");
    break;
  case SECONDARY:
    run(":");
    break;
  case LAYOUT:
    if (refresh_login())
      changed();
    dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &revision);
    node(&it, id, depth, &filter);
    break;
  case GROUP:
    if (refresh_login())
      changed();
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(ia{sv})", &sub);
    if (dbus_message_iter_get_arg_type(&ids) == DBUS_TYPE_INVALID)
      for (id = ROOT; id <= ITEMS; id++)
        group_item(&sub, id, &filter);
    else
      do {
        dbus_message_iter_get_basic(&ids, &id);
        group_item(&sub, id, &filter);
      } while (dbus_message_iter_next(&ids));
    dbus_message_iter_close_container(&it, &sub);
    break;
  case EVENT:
    menu_event(id, &args);
    break;
  case EVENTS: {
    bool found = false;
    dbus_message_iter_recurse(&args, &ids);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &sub);
    while (dbus_message_iter_get_arg_type(&ids) != DBUS_TYPE_INVALID) {
      DBusMessageIter event;
      dbus_message_iter_recurse(&ids, &event);
      dbus_message_iter_get_basic(&event, &id);
      if (valid_id(id)) {
        found = true;
        if (!quitting)
          menu_event(id, &event);
      } else
        dbus_message_iter_append_basic(&sub, DBUS_TYPE_INT32, &id);
      dbus_message_iter_next(&ids);
    }
    dbus_message_iter_close_container(&it, &sub);
    if (!found) {
      dbus_message_unref(reply);
      return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "no valid menu IDs in event group");
    }
    break;
  }
  case ABOUT: {
    dbus_bool_t update = refresh_login();
    if (update)
      changed();
    dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &update);
    break;
  }
  case ABOUT_GROUP: {
    bool found = false;
    bool update = refresh_login();
    if (update)
      changed();
    dbus_message_iter_recurse(&args, &ids);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &sub);
    while (dbus_message_iter_get_arg_type(&ids) != DBUS_TYPE_INVALID) {
      dbus_message_iter_get_basic(&ids, &id);
      if (valid_id(id)) {
        found = true;
        if (update && (id == ROOT || id == SETTINGS))
          dbus_message_iter_append_basic(&sub, DBUS_TYPE_INT32, &id);
      }
      dbus_message_iter_next(&ids);
    }
    dbus_message_iter_close_container(&it, &sub);
    if (!found) {
      dbus_message_unref(reply);
      return dbus_message_new_error(m, DBUS_ERROR_INVALID_ARGS, "no valid menu IDs in about-to-show group");
    }
    dbus_message_iter_recurse(&args, &ids);
    dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "i", &sub);
    while (dbus_message_iter_get_arg_type(&ids) != DBUS_TYPE_INVALID) {
      dbus_message_iter_get_basic(&ids, &id);
      if (!valid_id(id))
        dbus_message_iter_append_basic(&sub, DBUS_TYPE_INT32, &id);
      dbus_message_iter_next(&ids);
    }
    dbus_message_iter_close_container(&it, &sub);
    break;
  }
  default:
    break;
  }
  return reply;
}

static DBusHandlerResult on_call(DBusConnection *c, DBusMessage *m, void *data) {
  (void)data;
  if (dbus_message_get_type(m) != DBUS_MESSAGE_TYPE_METHOD_CALL)
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  DBusMessage *reply = call_reply(m);
  if (!reply)
    return DBUS_HANDLER_RESULT_NEED_MEMORY;
  if (!dbus_message_get_no_reply(m))
    dbus_connection_send(c, reply, NULL);
  dbus_message_unref(reply);
  return DBUS_HANDLER_RESULT_HANDLED;
}

static void register_item(void) {
  DBusMessage *m =
      dbus_message_new_method_call(WATCHER, "/StatusNotifierWatcher", WATCHER, "RegisterStatusNotifierItem");
  const char *name = bus_name;
  if (!m)
    return;
  dbus_message_append_args(m, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
  DBusMessage *reply = dbus_connection_send_with_reply_and_block(bus, m, 2000, NULL);
  if (!reply)
    fputs("pstray: waiting for a StatusNotifier-compatible system tray\n", stderr);
  else
    dbus_message_unref(reply);
  dbus_message_unref(m);
}

static DBusHandlerResult on_signal(DBusConnection *c, DBusMessage *m, void *data) {
  const char *name, *old, *now;
  (void)c, (void)data;
  if (dbus_message_is_signal(m, "org.freedesktop.DBus", "NameOwnerChanged") &&
      dbus_message_has_sender(m, "org.freedesktop.DBus") &&
      dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &old, DBUS_TYPE_STRING, &now,
                            DBUS_TYPE_INVALID) &&
      !strcmp(name, WATCHER) && *now)
    register_item();
  return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

int main(int argc, char **argv) {
  int result = options(argc, argv);
  if (result >= 0)
    return result;
  imtools_waitable_children();
  struct sigaction sa = {.sa_handler = on_quit};
  sigemptyset(&sa.sa_mask);
  if (sigaction(SIGINT, &sa, NULL) || sigaction(SIGTERM, &sa, NULL))
    return perror("pstray: sigaction"), 1;
  load();
  // Some hosts choose any nonempty name even if their theme cannot load it.
  tray_icon = tray_icon_name();
  DBusError err;
  dbus_error_init(&err);
  if (!(bus = dbus_bus_get(DBUS_BUS_SESSION, &err))) {
    fprintf(stderr, "pstray: %s\n", dbus_error_is_set(&err) ? err.message : "cannot connect to session bus");
    dbus_error_free(&err);
    return 1;
  }
  dbus_connection_set_exit_on_disconnect(bus, FALSE);
  snprintf(bus_name, sizeof bus_name, "org.kde.StatusNotifierItem-%d-1", (int)getpid());
  int owned = dbus_bus_request_name(bus, bus_name, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
  static const DBusObjectPathVTable vtable = {.message_function = on_call};
  bool ready = !dbus_error_is_set(&err) && owned == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER &&
               dbus_connection_register_object_path(bus, ITEM_PATH, &vtable, NULL) &&
               dbus_connection_register_object_path(bus, MENU_PATH, &vtable, NULL);
  if (ready) {
    dbus_bus_add_match(
        bus, "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='" WATCHER "'", &err);
    ready = !dbus_error_is_set(&err) && dbus_connection_add_filter(bus, on_signal, NULL, NULL);
  }
  if (!ready) {
    fprintf(stderr, "pstray: %s\n", dbus_error_is_set(&err) ? err.message : "cannot register tray on session bus");
    dbus_error_free(&err);
    dbus_connection_unref(bus);
    return 1;
  }
  int probe[2] = {-1, -1};
  pid_t writer_worker = -1;
  if (!pipe2(probe, O_CLOEXEC | O_NONBLOCK)) {
    writer_worker = fork();
    if (!writer_worker) {
      close(probe[0]);
      int bus_fd;
      if (dbus_connection_get_unix_fd(bus, &bus_fd))
        close(bus_fd);
      uint32_t mask = pstray_writers();
      ssize_t sent = write(probe[1], &mask, sizeof mask);
      _exit(sent == sizeof mask ? 0 : 1);
    }
    close(probe[1]);
  }
  if (writer_worker < 0)
    set_writers(0);
  register_item();
  while (!quitting && dbus_connection_read_write_dispatch(bus, capturing ? 100 : 250)) {
    pid_t child;
    while ((child = waitpid(-1, NULL, WNOHANG)) > 0)
      if (child == capture_worker)
        capture_finished();
      else if (child == writer_worker) {
        uint32_t mask;
        set_writers(read(probe[0], &mask, sizeof mask) == sizeof mask ? mask : 0);
        writer_worker = -1;
      }
  }
  if (probe[0] >= 0)
    close(probe[0]);
  stop_capture();
  dbus_connection_flush(bus);
  dbus_connection_unref(bus);
  return 0;
}
#endif
