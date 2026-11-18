#ifndef IM_HELP_TOPICS_H
#define IM_HELP_TOPICS_H

#include "../../common/help.h"
#include "edit.h"
#include "palette.h"
#include "view/view.h"

static const help_topic im_topics[] = {
    {"help", "-h --help",
     "im help TOPIC, im --help TOPIC, im TOPIC --help\n"
     "List all topics with im help topics. Examples: im help crop, im v --help, im help .webp."},
    {"convert", NULL,
     "im [options] [operations] INPUT... TARGET\n"
     "Operations run left to right. Examples: im photo.jpg 1600x q80 out.webp\n"
     "                                        im *.jpg 1600x q80 .avif out/"},
    {"info", "i",
     "im i [-j N] [--] FILE...\nShow dimensions, format, effective channels, file size and decoder.\n"
     "A bare file shows dimensions and format. Use i or -v for details."},
    {"view", "v controls editor",
     "im v [--siblings] [--handoff] [--] FILE|DIRECTORY...\nOpen images in a window. Directories use natural filename "
     "order.\n"
     "--siblings opens a single file with its folder available for navigation.\n"
     "File > Capture Region or Window... or Capture All Screens opens a screenshot in a new viewer.\n"
     "Colors > Pick Color from Screen... samples a brush color without changing the clipboard.\n"
     "Press D to paint. Click the brush preview or press Tab to choose a tip. Press ? for controls.\n"
     "See im help blur, im help dither-brush and im help appearance."},
    {"appearance", "theme im.appearance",
     "Settings > Appearance selects System (default), Light or Dark.\n"
     "The viewer saves im.appearance and the default System paint palette follows the live theme.\n"
     "Settings > Feedback controls action notices. View > Show Image Bounds toggles image guides.\n"
     "On macOS and Windows, im uses available native appearance and system colors. On Linux,\n"
     "im reads desktop portal or GNOME appearance preferences, KDE or GTK theme colors,\n"
     "and X11 settings, resources or twm colors where available. Missing colors or theme variants\n"
     "use derived or built-in colors.\n"
     "For CLI conversion, dither:METHOD,System uses the built-in dark palette with im.appearance=dark\n"
     "and the built-in light palette with im.appearance=light or system."},
    {"dither-brush", NULL,
     "In the viewer, choose Tools > Brushes > Dither and drag over the area to change.\n"
     "Settings > Color Mapping controls the palette, dither method and strength for the brush and for whole-image "
     "edits.\n"
     "At the start of a stroke, Adaptive Palette takes a bounded sample of the image and the first dab.\n"
     "Active Paint Palette needs at least one swatch. Above 256, mapping uses up to 256 evenly spaced\n"
     "swatches in palette order, including the first and last.\n"
     "The brush preserves source alpha and uses brush color alpha as opacity. Brush RGB is ignored.\n"
     "Error diffusion runs independently within each tile. U undoes the finished stroke.\n"
     "For CLI strokes, use im help stroke. For whole images, use im help dither."},
    {"desktop", "install",
     "From the imtools directory, run python3 desktop/package.py install to install all three tools.\n"
     "Find the apps in ~/Applications/imtools on macOS or in the imtools Start menu folder on Windows.\n"
     "On Linux, launch them from the application menu. Desktops with submenu support group them under imtools.\n"
     "Choose your default viewer separately after installation.\n"
     "On macOS, select an image in Finder and choose File > Get Info > Open with > im > Change All.\n"
     "On Windows, use Settings > Apps > Default apps > im Image Viewer.\n"
     "On Linux, choose a default in the file manager's Open With menu or run python3 desktop/package.py default\n"
     "to set im for supported image MIME types and keep the current PDF handler. See man im for install paths."},
    {"terminal", "t IM_TERM",
     "im t [--] FILE|DIRECTORY...\nDisplay images using Kitty, iTerm2, sixel or half blocks.\n"
     "Set IM_TERM to kitty, iterm, sixel or blocks to choose a protocol.\n"
     "Redirected output defaults to plain image information."},
    {"tui", NULL,
     "im tui [--siblings] [--] FILE|DIRECTORY...\nBrowse images interactively in a terminal. Directories use natural "
     "filename order.\n"
     "--siblings opens a single file with its folder available for navigation.\n"
     "Arrows or N/P browse. WASD pans. + and - zoom. 0 fits. 1 shows one source pixel per sample.\n"
     "? shows keys. Q quits. Pipe an image into im tui - from an interactive terminal."},
    {"diff", "d compare",
     "im d [--] A B\nCompare decoded pixels. Print a size mismatch, identical, or PSNR and the\n"
     "maximum channel difference. Exit 0 for identical, 1 for different and 2 for errors."},
    {"sheet", "--columns --cell --gap --background",
     "im sheet [options] -o OUTPUT [--] FILE...\n"
     "Make a contact sheet in input order, from left to right and top to bottom. Images\n"
     "are centered and only scaled down. The output limit is 64 million pixels.\n"
     "  --columns N             Maximum columns per row (default 4)\n"
     "  --cell WxH              Cell size in pixels (default 160x120)\n"
     "  --gap N                 Pixels between cells and at edges (default 8)\n"
     "  --background COLOR      RRGGBB, RRGGBBAA or transparent (default FFFFFF)\n"
     "Use one - as an input for stdin. The output extension selects the encoder.\n"
     "Use -o - to write PNG to stdout. The output cannot replace an input.\n"
     "  im sheet --columns 3 --cell 240x180 -o contact.png *.jpg"},
    {"operations", "ops",
     "Up to 64 pixel operations run left to right. Example: im photo.jpg r90 c600x400 50% out.png\n"
     "  800x600  800x  x600  50%   fit or scale\n"
     "  '800x600!'  '800x600^'    force exact dimensions or fill and center crop\n"
     "  c300x200  c300x200+10+20   crop at center or offset\n"
     "  r90  fh  fv  bw            rotate, flip or grayscale\n"
     "  b+10  k-20  g2.2           adjust brightness, contrast or gamma\n"
     "  blur:X,Y,W,H  redact:X,Y,W,H  stroke:X1,Y1,X2,Y2,SIZE,COLOR\n"
     "  quantize:N                 reduce colors using an adaptive palette\n"
     "  dither:METHOD[,PALETTE]    map colors to a fixed palette\n"
     "  q80  e5  ll                set encoding quality, effort or lossless mode"},
    {"resize", "size",
     "WxH fits, 'WxH!' stretches, and 'WxH^' fills then center crops.\n"
     "Wx or xH preserves aspect ratio. N% scales both dimensions. Example: im photo.jpg 800x out.png"},
    {"fit", NULL,
     "WxH fits inside a box, preserving aspect ratio. Omit one dimension for a fixed width or height.\n"
     "  im photo.jpg 800x600 fit.png"},
    {"fill", "cover",
     "'WxH^' scales to cover the box, preserving aspect ratio, then center crops to W by H.\n"
     "  im photo.jpg '800x600^' fill.png"},
    {"exact", NULL,
     "'WxH!' resizes to exactly W by H pixels and can stretch the image.\n  im photo.jpg '800x600!' out.png"},
    {"scale", NULL,
     "N% scales both dimensions by a positive percentage, including fractions.\n  im photo.jpg 50% half.png"},
    {"crop", NULL,
     "cWxH crops at the center. cWxH+X+Y starts at pixel X,Y from the upper left.\n"
     "The crop is clipped to the image and must intersect it.\n  im photo.jpg c300x200+10+20 out.png"},
    {"blur", NULL,
     "blur:X,Y,W,H[,RADIUS[,METHOD]] blurs a rectangle in source pixels from the upper left.\n"
     "The rectangle must intersect the image. Radius is in pixels (1..4096).\n"
     "Defaults are im.blur_radius=12 and im.blur_method=box. Methods are box, gaussian, motion and surface.\n"
     "Box averages nearby pixels. Gaussian gives greater weight to nearby pixels. Motion streaks from upper left to "
     "lower right.\n"
     "Surface smooths similar colors while preserving contrast edges. Settings > Blur configures both Blur Area\n"
     "and the Blur brush. Diameter sets the brush footprint. Above radius 16 the brush samples a bounded\n"
     "set of neighbors to keep strokes responsive.\n  im shot.png blur:20,30,180,40,12,gaussian out.png"},
    {"redact", NULL,
     "redact:X,Y,W,H[,RRGGBB] covers a rectangle with opaque color. The rectangle must intersect the image.\n"
     "  im shot.png redact:20,30,180,40 out.png"},
    {"stroke", "brush",
     "stroke:X1,Y1,X2,Y2,SIZE,COLOR[,BRUSH[,SEED]] draws between two source pixel centers.\n"
     "Diameter is 1..1024. Use six-digit RGB or eight-digit RGBA. The default brush is Round.\n"
     "Brush names are case insensitive. SEED is an unsigned decimal integer in 0..4294967295.\n"
     "Velocity draws a smooth constant-width stroke with round ends in the CLI.\n"
     "Ribbon draws twisting strands, Charcoal leaves a grainy mark and Confetti scatters flecks.\n"
     "Blur uses im.blur_method and im.blur_radius. Use im help blur for methods.\n"
     "Dither uses the configured palette source, count, quantizer, method and strength (im help config).\n"
     "Dither preserves source alpha and uses COLOR alpha as opacity. It ignores COLOR RGB and SEED.\n"
     "  im shot.png stroke:5,8,150,40,6,FF0000FF,soft,42 out.png\n"
     "  im shot.png stroke:5,8,150,40,24,000000FF,dither out.png"},
    {"rotate", "rotation",
     "rN rotates clockwise by a multiple of 90 degrees. Negative angles rotate counterclockwise.\n"
     "  im photo.jpg r90 out.png"},
    {"flip", NULL, "fh mirrors left to right. fv mirrors top to bottom.\n  im photo.jpg fh out.png"},
    {"grayscale", "gray", "bw converts RGB to grayscale and preserves alpha.\n  im photo.jpg bw out.png"},
    {"quantize", NULL,
     "quantize:N[,QUANTIZER[,DITHER[,STRENGTH]]] builds a palette of up to N colors (1..256).\n"
     "Defaults are median-cut, none and 100. Strength is an integer in 0..100.\n"
     "Quantizer aliases are median and k-means.\n"
     "Median-cut divides color ranges. Wu splits colors to reduce squared error, and kmeans refines\n"
     "that result by reassigning colors to their nearest clusters. Popularity picks the most frequent bins.\n"
     "The operation preserves alpha and skips RGB under zero alpha.\n"
     "  im photo.png quantize:16,wu,bayer4,75 out.png"},
    {"dither", NULL,
     "dither:METHOD[,PALETTE[,STRENGTH]] maps pixels to a fixed palette.\n"
     "Defaults are mono and strength 100. Strength is an integer in 0..100.\n"
     "Use none or strength 0 for nearest-color mapping. Alpha and RGB under zero alpha are preserved.\n"
     "Bayer methods repeat square patterns, and random gives repeatable grain. Floyd-Steinberg\n"
     "and the other error diffusion methods spread rounding error into neighboring pixels.\n"
     "Aliases are fs, jjn, bayer or ordered (bayer4), and sierra2.\n"
     "Palettes include mono, gray2 through gray256, web, gameboy, cga, ega and pico8.\n"
     "Use a paint palette by name (see im help config) or join up to 256 RGB colors with +.\n"
     "  im photo.png dither:floyd-steinberg,101020+FAE6C8 out.png"},
    {"brightness", NULL,
     "bN adds N percentage points to each RGB channel and clamps the result.\n  im photo.jpg b+10 out.png"},
    {"contrast", NULL,
     "kN scales the distance of RGB channels from the midpoint by 1 + N/100.\n  im photo.jpg k-20 out.png"},
    {"gamma", NULL,
     "gN adjusts RGB gamma. N must be positive. Values above 1 brighten midtones.\n  im photo.jpg g2.2 out.png"},
    {"quality", "--quality q",
     "qN, --quality=N, --quality N\nSet encoder quality from 0 to 100. Fractions are truncated.\n"
     "The default and effect depend on the encoder.\n  im photo.jpg q80 out.webp"},
    {"effort", "--effort e",
     "eN, --effort=N, --effort N\nSet encoder effort from 0 to 9. Speed and file size depend on the codec.\n"
     "PNG still compresses at e0.\n  im shot.png e9 compressed.png"},
    {"lossless", "--lossless",
     "ll, --lossless\nRequest lossless encoding where supported. JPEG has no lossless mode.\n"
     "See im help metadata for decoding limits.\n  im photo.png ll out.webp"},
    {"formats", "format codecs --formats", NULL},
    {"output", "--output -o targets",
     "-o FILE, --output=FILE, --output FILE\nWrite one input to FILE. Its extension selects the format.\n"
     "Use .FORMAT for outputs beside their inputs, DIR/ for a directory, = for in-place edits,\n"
     "or - for stdout. An explicit format must match a recognized output extension.\n"
     "With several paths and no explicit target, the final path is the output.\n  im photo.jpg -o out.webp"},
    {"streams", "stdin stdout -",
     "Use - for stdin or stdout. Stdout uses the input format unless you specify .FORMAT.\n"
     "  im photo.jpg .png - > out.png\n  im - .png < photo.webp > out.png"},
    {"batch", "directory",
     "Use .FORMAT beside inputs, or add DIR/ for one output directory.\n"
     "Outputs must be distinct and cannot overwrite another job's input.\n  im *.jpg 800x .png thumbs/"},
    {"inplace", "=",
     "Add = to allow replacing each input. Successful writes replace files atomically.\n  im *.png e9 ="},
    {"threads", "--threads -j",
     "-j N, -jN, --threads=N, --threads N\nSet workers from 1 to 64 (default: available cores, up to 64).\n"
     "  im -j4 *.jpg .webp out/"},
    {"verbose", "--verbose -v",
     "-v, --verbose\nShow detailed information for a bare file. During conversion, report sizes,\n"
     "elapsed time and codecs on stderr.\n  im -v photo.jpg out.webp"},
    {"version", "--version -V", "im --version, im -V\nPrint the version. Pass the flag as the first argument."},
    {"metadata", "precision alpha",
     "im edits 8-bit RGBA pixels. It applies JPEG and TIFF orientation. Conversion keeps one image.\n"
     "Decoding reduces higher precision. Conversion drops metadata. Output alpha support varies by format."},
    {"handoff", "--handoff",
     "im v --handoff [--] FILE...\nWrite R to stdout and close it when the graphical viewer is ready.\n"
     "Exit with an error if the graphical viewer cannot open."},
    {"filenames", "-- literal",
     "Use -- to treat subsequent operands as literal paths, or prefix unusual filenames with ./.\n"
     "A final path can still be the implicit conversion output.\n  im i -- --help"},
    {"options", "flags",
     "-h --help, -V --version and --formats work as the first argument.\n"
     "im formats --read lists input extensions. im formats --write lists output extensions.\n"
     "-j --threads, -v --verbose, -o --output, --quality, --effort, --lossless\n"
     "-- ends option and operation parsing. Use im help FLAG for details."},
    {"config", "IMTOOLS_CONFIG",
     "im config\nPrint the shared settings file path. Set IMTOOLS_CONFIG to choose another file.\n"
     "im config init\nInitialize the file if missing and print its path. Existing shared settings are carried over.\n"
     "Use one key=value per line, for example:\n"
     "  im.quality=85\n  im.threads=4\n  im.brush_color=#FF3333FF\n  im.brush_size=12\n  im.brush_type=fluid\n"
     "  im.appearance=system\n"
     "  im.blur_radius=12\n  im.blur_method=box\n  im.redact_color=#000000\n"
     "  im.palette=Studio\n  im.palette.Studio=#18202B,#FFFFD0,#E0908055\n"
     "Define any number of custom palettes with comma-separated RGB or RGBA swatches.\n"
     "Built-ins are System (default), Classic, Ink, Earth, Pastel, Ocean, Arcade, Forest and Sunset.\n"
     "Custom names are case sensitive and take precedence over newer built-ins with the same name.\n"
     "Classic, Ink, Earth and Pastel keep their built-in definitions. Palette mapping uses RGB values.\n"
     "Click + to add a color from the picker or image. Click a swatch to use it, double-click to edit it,\n"
     "or drag to reorder. Right-click a swatch to pick an image pixel with its alpha or delete the swatch.\n"
     "Esc cancels picking. Editing a built-in palette creates a custom copy.\n"
     "Colors > Paint Palette also manages custom palettes and Favorites.\n"
     "The viewer saves starred colors as im.favorite.RRGGBBAA=1. Use im.palette=Favorites\n"
     "to start with the Favorites palette when it contains colors. If a custom palette has that name,\n"
     "use im.palette=Favorites (starred) for the starred colors.\n"
     "The viewer saves Settings > Color Mapping choices. They also apply to CLI Dither strokes.\n"
     "The whole-image CLI quantize and dither operations take their own arguments.\n"
     "  im.color_source=adaptive    adaptive or paint (active paint palette)\n"
     "  im.color_count=16           adaptive color count, 2..256\n"
     "  im.quantizer=median-cut     adaptive quantizer\n"
     "  im.dither=floyd-steinberg   dither method\n"
     "  im.dither_strength=100      dither strength, 0..100\n"
     "Settings > Blur saves im.blur_method and im.blur_radius. CLI blur uses these defaults when omitted.\n"
     "Quality accepts integers 0..100 and threads 1..64. Explicit CLI options override file defaults.\n"
     "See man im for default paths and migration details."},
    {"environment", "env IM_SKIP NO_COLOR TERM IM_VIEW_EXPORT",
     "IM_SKIP         Comma-separated codec backends to disable.\n"
     "IMTOOLS_CONFIG   Override the settings file path (see im help config).\n"
     "IM_TERM         Terminal image protocol (see im help terminal).\n"
     "NO_COLOR and TERM=dumb disable automatic color and terminal image protocols.\n"
     "IM_VIEW_EXPORT  New path for a Linux viewer export. Match its format extension."},
    {"examples", NULL,
     "im photo.jpg\nim photo.jpg 1600x q80 out.webp\nim *.jpg 800x .png thumbs/\n"
     "im *.png ll e9 =\nim d before.png after.webp\nim sheet --columns 3 -o contact.png *.jpg\n"
     "im v ~/Pictures/\nim tui ~/Pictures/\nim shot.png redact:20,30,180,40 out.png"},
};

static int im_help_topic(const char *name) {
  size_t count = sizeof im_topics / sizeof *im_topics;
  if (!strcmp(name, "topics")) {
    help_list(im_topics, count);
    for (int i = 0; i < NFMT; i++)
      puts(fmt_names[i]);
    puts("topics");
    return 1;
  }
  const help_topic *topic = help_find(im_topics, count, name);
  if (topic) {
    if (topic->body) {
      puts(topic->body);
      if (!strcmp(topic->name, "view"))
        puts(view_help());
      if (!strcmp(topic->name, "stroke")) {
        fputs("Brushes", stdout);
        for (int i = 0; i < IM_BRUSH_COUNT; i++)
          printf(" %s", im_brush_name(i));
        putchar('\n');
      }
      if (!strcmp(topic->name, "quantize")) {
        fputs("Quantizers", stdout);
        for (int i = 0; i < IM_QUANT_COUNT; i++)
          printf(" %s", im_quantizer_names[i]);
        putchar('\n');
      }
      if (!strcmp(topic->name, "quantize") || !strcmp(topic->name, "dither")) {
        fputs("Dither methods", stdout);
        for (int i = 0; i < IM_DITHER_COUNT; i++)
          printf(" %s", im_dither_names[i]);
        putchar('\n');
      }
    } else {
      puts("im --formats lists codecs in order of preference. A dash means unavailable.\n"
           "im formats --read and im formats --write list available input or output extensions.\n"
           "Use im help FORMAT for details.");
      print_ladder(stdout);
    }
    return 1;
  }
  int fmt = fmt_from_name(name);
  if (fmt < 0)
    return 0;
  print_format(stdout, fmt);
  if (im_can_read(fmt))
    printf("  im i input.%s\n", fmt_names[fmt]);
  if (im_can_write(fmt))
    printf("  im INPUT %soutput.%s\n", fmt == ICO || fmt == ICNS ? "'128x128^' " : "", fmt_names[fmt]);
  static const char *const details[NFMT] = {
      [PNG] = "Lossless. e0 through e9 select compression effort.",
      [JPG] = "JPEG orientation is applied on input. Use q0 through q100 for lossy output.",
      [GIF] = "Reads the first frame. GIF output has up to 256 palette entries and binary transparency.",
      [JXL] = "Reads the first frame. Use ll for lossless JPEG XL output.",
      [TIFF] = "Reads the first image. libtiff applies its orientation.",
      [ICO] = "Writes one PNG icon up to 256 by 256.",
      [ICNS] = "Reads the largest supported icon. Output requires a square icon of a standard size.",
      [SVG] = "Rasterizes SVG at its intrinsic size or viewBox dimensions. External resources are disabled.",
      [PSD] = "Reads the merged grayscale or RGB image. Output uses 8-bit samples.",
      [HDR] = "Linear RGB is converted to 8-bit sRGB. RGBE output drops alpha.",
      [EXR] = "Reads a single scanline part with full-resolution RGB and optional alpha, converted to 8-bit sRGB.",
      [PBM] = "Reads plain or raw bitmaps. Output is packed black and white.",
      [JP2] = "Boxed JPEG 2000. Use ll for lossless OpenJPEG output and JP2 when sharing transparent images.",
      [J2K] = "Raw JPEG 2000 codestream (.j2c, .jpc). Raw codestreams lack alpha and color-space metadata.",
      [RAW] = "Develops supported camera files, including DNG, CR2 and NEF. Some TIFF-based camera files need their "
              "original extension.",
      [PDF] = "Renders the first PDF page on a white background at 96 DPI.",
  };
  if (details[fmt])
    puts(details[fmt]);
  return 1;
}

#endif
