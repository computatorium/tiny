#ifndef PST_HELP_H
#define PST_HELP_H

#include <stdbool.h>
#include "../common/help.h"

#define PST_OPTION_SUMMARY                                                                                             \
  "Capture options:\n"                                                                                                 \
  "  -c, --cursor           Include the pointer when supported\n"                                                      \
  "  -d, --delay SECS       Wait before capture (fractions accepted)\n"                                                \
  "  -q, --quality N        Set encoder quality (1 to 100, default 90)\n"                                              \
  "      --copy             Also copy the screenshot as PNG\n"                                                         \
  "  -s, --silent           Suppress success messages\n"                                                               \
  "  -v, --verbose          Report capture details on standard error\n\n"                                              \
  "Other options:\n"                                                                                                   \
  "  -l, --list             List screens and windows\n"                                                                \
  "  -i, --info             Show backend, display, clipboard, and encoder details\n"                                   \
  "      --formats          List installed screenshot writers\n"                                                       \
  "  -p, --pick-color       Print a pixel's color and copy its hex value\n"                                            \
  "      --no-copy          With -p, print the color without copying it\n"                                             \
  "  -V, --version          Print the version\n"                                                                       \
  "  -h, --help [topic]     Show help\n"                                                                               \
  "      --                 End option parsing"

static const help_topic pst_topics[] = {
    {"capture", NULL,
     "pst [options] [source] [destination]\n"
     "With no arguments, capture all screens to a timestamped PNG in the current directory.\n"
     "Example: pst -d2 . shot.png\nSee: source, destination, options."},
    {"record", "recording video --fps --duration --stop-stdin",
     "pst record [options] [source] [FILE.mp4 | DIR/]\n"
     "Record video without audio. Press Enter or Ctrl-C to finalize the MP4.\n\n"
     "Options:\n"
     "      --fps N            Set 1 to 120 fps (default 30, pst.record_fps)\n"
     "      --duration SECS    Stop after SECS (positive fractions accepted)\n"
     "      --stop-stdin       Stop on input or EOF from stdin\n"
     "  -c, --cursor           Include the pointer when supported\n"
     "  -s, --silent           Suppress the saved path\n"
     "      --                 End option parsing\n\n"
     "Use :N, @, a window with known bounds, or WxH+X+Y for a fixed area. A moving window can leave the area.\n"
     "With no source, macOS records the main display, Windows and X11 record the desktop, and Wayland asks the "
     "portal or uses a native output. macOS records one display at a time.\n"
     "Interactive @ requires a native region picker. On portal-only desktops, supply WxH+X+Y to crop the chosen "
     "monitor.\n"
     "Windows, X11 and direct Wayland use FFmpeg with libx264. Portal recording uses GStreamer with PipeWire, "
     "x264enc and mp4mux.\n"
     "Use .mp4, an existing directory ending in a slash, or no filename for a timestamped recording.\n"
     "Timestamped names add a suffix on collision. Recordings preserve existing files.\n"
     "Examples: pst record --duration 5 :0 demo.mp4    pst record @ clips/"},
    {"source", "sources window screen region query : . :N ID WxH+X+Y",
     "pst [source] [destination]\n"
     "Use : for all screens, :N for screen N, . for the focused window, or a window ID from pst -l.\n"
     "On Wayland, . opens the picker if the focused window cannot be captured directly.\n"
     "Use @ for the picker or WxH+X+Y for a fixed desktop rectangle. X and Y can be negative.\n"
     "Regions use points on macOS and logical coordinates on Wayland.\n"
     "Other text matches application names and titles. Quote a multiword query: pst \"pr review\" shot.png.\n"
     "Use pst -- help shot.png to match the word help. See: destination, platforms."},
    {"picker", "pick @",
     "pst @ [destination]\n"
     "Drag to select a region, or click a window. Space toggles window snapping.\n"
     "Screenshots show output pixel dimensions and desktop X/Y. Recordings show desktop WxH+X+Y.\n"
     "Arrow keys move the pointer. Enter selects a window or marks a region corner.\n"
     "Escape or right-click cancels. On Wayland the native picker selects regions. Portals use a desktop dialog."},
    {"destination", "dest destinations output",
     "pst [source] [destination]\n"
     "Use a filename, .ext for a timestamped file, or dir/ for a timestamped PNG.\n"
     "Use -[.ext] for stdout, +[.ext] for the clipboard, or im to open the viewer.\n"
     "Add --copy to put a PNG on the clipboard alongside a file, stdout, or im.\n"
     "A destination alone captures all screens. To match a window named notes.png, use pst notes.png out.png.\n"
     "Run pst --formats for the extensions available on this machine.\nSee: file, stdout, clipboard, im, formats."},
    {"file", "filename naming",
     "pst [source] [name.ext | .ext | dir/]\n"
     "With both arguments, a filename without an extension gets .png. The directory must exist.\n"
     "The default name is pst-%Y%m%d-%H%M%S.png. Automatic names add -2, -3, ... on collision.\n"
     "Explicit filenames can replace files. strftime codes expand in paths; %% is a literal percent.\n"
     "Example: pst . shots/%Y-%m-%d.png"},
    {"stdout", "- pipe",
     "pst [source] -[.ext]\nWrite encoded image bytes to standard output. The default format is PNG.\n"
     "Example: pst @ - | im t -"},
    {"clipboard", "+",
     "pst [source] +[.ext]\nCopy the encoded image. The default is PNG. Run pst -i for the clipboard method.\n"
     "Examples: pst +   pst @ +.jpg\nSee: copy, pick-color."},
    {"im", "viewer",
     "pst [source] im\nOpen the capture in a graphical im viewer using an RGB PPM (P6) stream.\n"
     "pst finds im beside itself, in an adjacent macOS app bundle or ../im/, then on PATH.\n"
     "Use matching pst and im versions. For terminal viewing, use pst @ - | im t -."},
    {"formats",
     "format encoders --formats png jpg jpeg ppm webp jxl avif heic tiff bmp gif "
     ".png .jpg .jpeg .ppm .webp .jxl .avif .heic .tiff .bmp .gif",
     "pst --formats\nPrint one installed screenshot writer extension per line without a leading dot.\n"
     "Use an extension on a filename, .ext, -.ext, or +.ext. PNG is the default.\n"
     "PNG, JPEG, and binary PPM have built-in writers. For additional writers, pst can pass RGB pixels to im.\n"
     "Use im formats --write for the viewer's writers, pst -i for encoder details,\n"
     "or pst -v to report the encoder used for a capture."},
    {"options", "flags --",
     "pst [options] [source] [destination]\n\n" PST_OPTION_SUMMARY "\n\n"
     "Short flags can be combined (-cd2).\n"
     "Run pst help FLAG for details, or pst help record for recording options."},
    {"cursor", "-c --cursor",
     "pst -c [source] [destination]\nInclude the pointer when the capture backend supports it."},
    {"delay", "-d --delay",
     "pst -d SECS [source] [destination]\nWait 0 to 604800 seconds before capture. Fractions are accepted.\n"
     "Examples: pst --delay=0.5 .   pst -cd2 :0 shot.png"},
    {"quality", "-q --quality",
     "pst -q N [source] [destination]\nSet quality from 1 to 100 (default 90, configurable with pst.quality). "
     "100 requests lossless JPEG XL or AVIF and can require an optional encoder. PNG is always lossless.\n"
     "Example: pst -q80 . .jpg"},
    {"copy", "--copy",
     "pst --copy [source] [destination]\n"
     "Copy a PNG of the screenshot alongside a file, standard output, or the im viewer.\n"
     "Both outputs are attempted. Exit 1 if either fails.\n"
     "Examples: pst --copy @ shot.png   pst --copy . im"},
    {"info", "-i --info", "pst -i\nPrint the available backends, display details, clipboard method, and encoders."},
    {"list", "-l --list",
     "pst -l\nList available screens and windows. Use :N or a window ID as the source.\n"
     "A terminal listing groups screens and windows. Redirected output contains one row per screen or window.\n"
     "Wayland omits window geometry. The portal cannot enumerate screens or windows."},
    {"pick-color", "color -p --pick-color",
     "pst -p [--no-copy | -s]\nClick or press Enter to print #rrggbb and rgb(r, g, b) "
     "and copy the hex value. Escape cancels.\nUse --no-copy for stdout only or -s for clipboard only."},
    {"no-copy", "--no-copy",
     "pst -p --no-copy\nPrint the picked color without accessing the clipboard. Requires -p and cannot be used with "
     "-s."},
    {"silent", "-s --silent",
     "pst -s [options] [source] [destination]\nOmit success messages and picked color output. "
     "Image bytes still go to stdout for a - destination."},
    {"verbose", "-v --verbose",
     "pst -v [options] [source] [destination]\nReport the backend, window match, and encoder on standard error."},
    {"version", "-V --version", "pst -V\nPrint the version and exit."},
    {"config", "configuration settings",
     "pst config\nPrint the shared settings file path. Set IMTOOLS_CONFIG to choose another file.\n"
     "Run im config init to create the file if missing. Use one key=value per line.\n"
     "Set capture quality with pst.quality=85 (1 to 100) or recording rate with pst.record_fps=30 (1 to 120).\n"
     "The command-line flags -q and --fps take precedence.\n"
     "Set pst.picker_motion=off to disable picker animation. The default, system, follows reduced-motion preferences.\n"
     "Set pst.picker_guides=0, pst.picker_loupe=0, or pst.picker_hints=0 to hide guides, magnification, or hints.\n"
     "These settings apply to the native screenshot, color, and recording pickers. See: picker.\n"
     "Use pst -- config to capture a window named config."},
    {"platforms", "backends macos windows linux wayland x11 portal",
     "macOS uses ScreenCaptureKit. Screen Recording permission allows capture. Windows uses GDI.\n"
     "Linux tries Wayland, the desktop portal, then X11, subject to build and session support.\n"
     "The portal uses a desktop dialog for the focused window, interactive capture, and color picking.\nSee: info."},
    {"status", "exit",
     "Exit 0 on success, 1 on failure or picker cancellation, and 2 for a usage error.\n"
     "Diagnostics go to standard error. File captures print the saved path unless -s is set."},
    {"help", "-h --help",
     "pst help [topic]\n"
     "Use pst help TOPIC, pst --help TOPIC, or pst TOPIC --help. "
     "Flags also work as topics, for example pst help -q. Run pst help topics to list all topic names."},
};

enum { PST_TOPIC_COUNT = sizeof pst_topics / sizeof *pst_topics };

static bool pst_help_topic(const char *topic) {
  if (!strcmp(topic, "topics")) {
    help_list(pst_topics, PST_TOPIC_COUNT);
    puts("topics");
    return true;
  }
  const help_topic *entry = help_find(pst_topics, PST_TOPIC_COUNT, topic);
  if (entry)
    puts(entry->body);
  return entry != NULL;
}

static int pst_help(int argc, char **argv) {
  if (!argc) {
    puts("usage: pst [options] [source] [destination]\n"
         "       pst record [options] [source] [FILE.mp4 | DIR/]\n"
         "       pst help [topic] | pst config\n\n"
         "With no arguments, save all screens to a timestamped PNG.\n"
         "Sources: : all screens, :N screen N, . focused window, @ picker,\n"
         "         WxH+X+Y region, a window ID, or an app or title query.\n"
         "Outputs: filename, dir/, .ext, - (stdout), + (clipboard), or im.\n\n" PST_OPTION_SUMMARY "\n\n"
         "Examples:\n"
         "  pst @ +                          Pick a region or window and copy it\n"
         "  pst --copy . shot.png            Save the focused window and copy it\n"
         "  pst record --duration 5 :0       Record screen 0 for five seconds\n\n"
         "Run pst help FLAG for details, pst help record for recording options,\n"
         "or pst help topics for all topics.");
    return 0;
  }
  if (argc > 1) {
    fprintf(stderr, "pst: expected one help topic; unexpected argument '%s'\n", argv[1]);
    return 2;
  }
  if (pst_help_topic(argv[0]))
    return 0;
  fprintf(stderr, "pst: unknown help topic '%s'\nTry 'pst help topics'.\n", argv[0]);
  return 2;
}

#undef PST_OPTION_SUMMARY

#endif
