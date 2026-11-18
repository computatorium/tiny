#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "im.h"
#include "view.h"
#include "theme.h"
#include "../../../common/terminal.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#endif

#ifdef _WIN32
static HANDLE term_output_handle(void) {
  int fd = _fileno(stdout);
  return fd < 0 ? INVALID_HANDLE_VALUE : (HANDLE)_get_osfhandle(fd);
}
#endif

static void term_size(int *cols, int *rows, int *xpix, int *ypix) {
  *cols = 80, *rows = 24, *xpix = *ypix = 0;
#ifdef _WIN32
  CONSOLE_SCREEN_BUFFER_INFO ci;
  if (GetConsoleScreenBufferInfo(term_output_handle(), &ci))
    *cols = ci.srWindow.Right - ci.srWindow.Left + 1, *rows = ci.srWindow.Bottom - ci.srWindow.Top + 1;
#else
  struct winsize ws;
  if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col)
    *cols = ws.ws_col, *rows = ws.ws_row, *xpix = ws.ws_xpixel, *ypix = ws.ws_ypixel;
  else if (getenv("COLUMNS")) {
    char *end;
    long n = strtol(getenv("COLUMNS"), &end, 10);
    if (!*end && n > 0 && n <= 4096)
      *cols = (int)n;
  }
#endif
  if (*cols < 1 || *cols > 4096)
    *cols = 80;
  if (*rows < 1 || *rows > 4096)
    *rows = 24;
}
static void base64(buf *o, const uint8_t *s, size_t n) {
  static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  char *d = (char *)buf_room(o, (n + 2) / 3 * 4);
  for (size_t i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
    *d++ = t[v >> 18], *d++ = t[v >> 12 & 63], *d++ = i + 1 < n ? t[v >> 6 & 63] : '=',
    *d++ = i + 2 < n ? t[v & 63] : '=';
  }
  o->n += (n + 2) / 3 * 4;
}
static void puts_buf(buf *o, const char *s) { buf_put(o, s, strlen(s)); }
static int term_mode(void) {
  const char *m = getenv("IM_TERM"), *t = getenv("TERM"), *p = getenv("TERM_PROGRAM");
  if (m && *m)
    return strchr("kis", *m) ? *m : 'b';
#ifdef _WIN32
  DWORD mode;
  if (!imtools_terminal_color_allowed() || !GetConsoleMode(term_output_handle(), &mode))
#else
  if (!imtools_terminal_color(stdout))
#endif
    return 'p';
  if (getenv("KITTY_WINDOW_ID") || (t && (strstr(t, "kitty") || strstr(t, "ghostty"))) || (p && !strcmp(p, "ghostty")))
    return 'k';
  if (p && (!strcmp(p, "iTerm.app") || !strcmp(p, "WezTerm")))
    return 'i';
  if (t && (strstr(t, "foot") || strstr(t, "mlterm") || strstr(t, "contour")))
    return 's';
  return 'b';
}

static int term_write(const buf *output, size_t header) {
  size_t bytes = output->n;
#ifdef _WIN32
  HANDLE console = term_output_handle();
  DWORD original_mode;
  UINT original_cp = 0;
  bool changed_mode = false, changed_cp = false;
  if (GetConsoleMode(console, &original_mode)) {
    original_cp = GetConsoleOutputCP();
    if (original_cp && original_cp != CP_UTF8)
      changed_cp = SetConsoleOutputCP(CP_UTF8) != 0;
    if (original_cp != CP_UTF8 && !changed_cp)
      bytes = header;
    if (bytes > header) {
      DWORD vt = original_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
      if (vt != original_mode) {
        changed_mode = SetConsoleMode(console, vt) != 0;
        if (!changed_mode)
          bytes = header;
      }
    }
  }
#else
  (void)header;
#endif
  int failed = fwrite(output->p, 1, bytes, stdout) != bytes;
  failed |= fflush(stdout) != 0;
#ifdef _WIN32
  if (changed_mode)
    failed |= !SetConsoleMode(console, original_mode);
  if (changed_cp)
    failed |= !SetConsoleOutputCP(original_cp);
#endif
  return failed;
}

static void sixel_run(buf *out, int count, int bits) {
  char ch = (char)(63 + bits);
  if (count > 3) {
    char repeat[24];
    int n = snprintf(repeat, sizeof repeat, "!%d%c", count, ch);
    buf_put(out, repeat, (size_t)n);
  } else if (count) {
    memset(buf_room(out, (size_t)count), ch, (size_t)count);
    out->n += (size_t)count;
  }
}

static int sixel_level(int channel, int steps, int threshold) {
  return (channel * steps * 32 + threshold) / (255 * 32);
}

static int sixel(buf *out, const img *im) {
  static const uint8_t bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  int rows = im->h < 6 ? im->h : 6;
  int *next = malloc((size_t)im->w * rows * sizeof *next);
  if (!next)
    return -1;
  char s[64];
  snprintf(s, sizeof s, "\033Pq\"1;1;%d;%d", im->w, im->h);
  puts_buf(out, s);
  for (int c = 0; c < 252; c++) {
    snprintf(s, sizeof s, "#%d;2;%d;%d;%d", c, c / 42 * 20, c / 6 % 7 * 100 / 6, c % 6 * 20);
    puts_buf(out, s);
  }
  for (int y = 0; y < im->h; y += 6) {
    int head[252];
    for (int c = 0; c < 252; c++)
      head[c] = -1;
    rows = im->h - y < 6 ? im->h - y : 6;
    // Group the six-row band's pixels by color, ordered left to right within each list.
    for (int x = im->w - 1; x >= 0; x--) {
      for (int k = 0; k < rows; k++) {
        const uint8_t *p = im->p + ((size_t)(y + k) * im->w + x) * 4;
        int t = (2 * bayer[((y + k) & 3) * 4 + (x & 3)] + 1) * 255;
        int r = sixel_level(p[0], 5, t), g = sixel_level(p[1], 6, t), b = sixel_level(p[2], 5, t);
        int color = (r * 7 + g) * 6 + b, index = x * rows + k;
        next[index] = head[color];
        head[color] = index;
      }
    }
    for (int c = 0; c < 252; c++) {
      int i = head[c];
      if (i < 0)
        continue;
      snprintf(s, sizeof s, "$#%d", c);
      puts_buf(out, s);
      int end = 0, run = 0, previous = 0;
      while (i >= 0) {
        int x = i / rows, bits = 0;
        do {
          bits |= 1 << (i - x * rows);
          i = next[i];
        } while (i >= x * rows && i < (x + 1) * rows);
        if (x > end || bits != previous) {
          sixel_run(out, run, previous);
          sixel_run(out, x - end, 0);
          run = 0;
        }
        previous = bits;
        end = x + 1;
        run++;
      }
      sixel_run(out, run, previous);
    }
    puts_buf(out, "-");
  }
  puts_buf(out, "\033\\\n");
  free(next);
  return 0;
}
static int term_show(const char *path, int mode, img im) {
  buf o = {0};
  int cols, rows, xp, yp, result = 1;
  if (!im.p && im_load_file(path, &im, NULL, NULL) < 0)
    return 1;
  term_size(&cols, &rows, &xp, &yp);
  char line[600];
  while (*path) {
    const char *printable;
    size_t n = imtools_terminal_char(&path, &printable);
    buf_put(&o, printable, n);
  }
  snprintf(line, sizeof line, "  %dx%d\n", im.w, im.h);
  puts_buf(&o, line);
  size_t header = o.n;
  if (mode == 'p')
    goto output;
  int cw = xp && cols ? xp / cols : 8, ch = yp && rows ? yp / rows : 16, maxw = mode == 'b' ? cols : cols * cw,
      maxh = mode == 'b' ? (rows - 2) * 2 : (rows - 2) * ch;
  double s = fmin(1, fmin((double)maxw / im.w, (double)(maxh > 2 ? maxh : 2) / im.h));
  if (im_resize(&im, (int)fmax(1, im.w * s), (int)fmax(1, im.h * s)))
    goto done;
  if (mode == 'k') {
    buf b = {0};
    base64(&b, im.p, (size_t)im.w * im.h * 4);
    // The Kitty graphics protocol sends base64-encoded RGBA in chunks.
    for (size_t i = 0; i < b.n; i += 4096) {
      int more = i + 4096 < b.n;
      if (i)
        snprintf(line, sizeof line, "\033_Gm=%d;", more);
      else
        snprintf(line, sizeof line, "\033_Ga=T,f=32,s=%d,v=%d,m=%d;", im.w, im.h, more);
      puts_buf(&o, line), buf_put(&o, b.p + i, b.n - i < 4096 ? b.n - i : 4096), puts_buf(&o, "\033\\");
    }
    puts_buf(&o, "\n");
    free(b.p);
  } else if (mode == 'i') {
    buf png = {0};
    if (png_enc(&im, 1, &png)) {
      free(png.p);
      goto done;
    }
    snprintf(line, sizeof line, "\033]1337;File=inline=1;size=%zu;preserveAspectRatio=1:", png.n);
    puts_buf(&o, line), base64(&o, png.p, png.n), puts_buf(&o, "\a\n");
    free(png.p);
  } else if (mode == 's') {
    // Composite over the terminal background before producing opaque Sixel color registers.
    for (size_t i = 0; i < (size_t)im.w * im.h * 4; i += 4)
      for (int c = 0; c < 3; c++)
        im.p[i + c] = (uint8_t)((im.p[i + c] * im.p[i + 3] + 0x20 * (255u - im.p[i + 3]) + 127) / 255);
    if (sixel(&o, &im)) {
      fputs("im: out of memory rendering sixel\n", stderr);
      goto done;
    }
  } else {
    for (int y = 0; y < im.h; y += 2) {
      for (int x = 0; x < im.w; x++) {
        unsigned c[6];
        for (int k = 0; k < 2; k++) {
          const uint8_t *p = y + k < im.h ? im.p + ((size_t)(y + k) * im.w + x) * 4 : (const uint8_t *)"\0\0\0\0";
          for (int i = 0; i < 3; i++)
            c[3 * k + i] = (p[i] * p[3] + 0x20 * (255u - p[3]) + 127) / 255;
        }
        snprintf(line, sizeof line, "\033[38;2;%u;%u;%um\033[48;2;%u;%u;%um\xe2\x96\x80", c[0], c[1], c[2], c[3], c[4],
                 c[5]);
        puts_buf(&o, line);
      }
      puts_buf(&o, "\033[0m\n");
    }
  }
output:
  result = term_write(&o, header);
done:
  free(o.p), free(im.p);
  return result;
}

int view_terminal(char **paths, int n, int current, img loaded) {
  int mode = term_mode(), result = 0;
  for (int i = 0; i < n; i++)
    result |= term_show(paths[i], mode, i == current ? loaded : (img){0});
  return result;
}

enum {
  TUI_IDLE = -2,
  TUI_EOF = -1,
  TUI_PAN_LEFT = -3,
  TUI_PAN_RIGHT = -4,
  TUI_PAN_UP = -5,
  TUI_PAN_DOWN = -6,
};

#ifdef _WIN32
static const char tui_start[] = "\033[?1049h\033[?25l";
static const char tui_end[] = "\033[0m\033[?25h\033[?1049l";
#else
static const char tui_start[] = "\033[?1049h\033[?25l\033[?2004h";
static const char tui_end[] = "\033[?2004l\033[0m\033[?25h\033[?1049l";
#endif
static int tui_active;

#ifdef _WIN32
static HANDLE tui_in, tui_out;
static DWORD tui_input_mode, tui_output_mode;
static UINT tui_code_page;
static volatile LONG tui_interrupt;
static int tui_owns_input;

static BOOL WINAPI tui_control(DWORD event) {
  if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT)
    return FALSE;
  InterlockedExchange(&tui_interrupt, 130);
  return TRUE;
}
static int tui_stopped(void) { return (int)InterlockedCompareExchange(&tui_interrupt, 0, 0); }
static int tui_write(const char *s, size_t len, bool restoring) {
  DWORD written;
  while (len) {
    if (!restoring && tui_stopped())
      return -1;
    DWORD chunk = len > 65536 ? 65536 : (DWORD)len;
    if (chunk < len)
      while (((unsigned char)s[chunk] & 0xc0) == 0x80)
        chunk--;
    if (!WriteFile(tui_out, s, chunk, &written, NULL) || !written)
      return -1;
    s += written, len -= written;
  }
  return 0;
}
static int tui_open(void) {
  tui_out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!GetConsoleMode(tui_out, &tui_output_mode))
    return -1;
  tui_in = GetStdHandle(STD_INPUT_HANDLE);
  if (!GetConsoleMode(tui_in, &tui_input_mode)) {
    tui_in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (tui_in == INVALID_HANDLE_VALUE)
      return -1;
    tui_owns_input = 1;
    if (!GetConsoleMode(tui_in, &tui_input_mode)) {
      CloseHandle(tui_in);
      return -1;
    }
  }
  tui_code_page = GetConsoleOutputCP();
  if (!tui_code_page || !SetConsoleCtrlHandler(tui_control, TRUE)) {
    if (tui_owns_input)
      CloseHandle(tui_in);
    return -1;
  }
  return 0;
}
static void tui_close(void) {
  SetConsoleCtrlHandler(tui_control, FALSE);
  if (tui_owns_input)
    CloseHandle(tui_in);
}
static int tui_enable(void) {
  return !SetConsoleMode(tui_out, tui_output_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING) ||
         !SetConsoleMode(tui_in, ENABLE_PROCESSED_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS) ||
         !SetConsoleOutputCP(CP_UTF8);
}
static void tui_disable(void) {
  SetConsoleMode(tui_in, tui_input_mode);
  SetConsoleMode(tui_out, tui_output_mode);
  SetConsoleOutputCP(tui_code_page);
}
static int tui_key(void) {
  DWORD ready = WaitForSingleObject(tui_in, 100);
  if (ready == WAIT_TIMEOUT)
    return TUI_IDLE;
  INPUT_RECORD event;
  DWORD n;
  if (ready != WAIT_OBJECT_0 || !ReadConsoleInputW(tui_in, &event, 1, &n) || !n)
    return TUI_EOF;
  if (event.EventType != KEY_EVENT || !event.Event.KeyEvent.bKeyDown)
    return TUI_IDLE;
  const KEY_EVENT_RECORD *k = &event.Event.KeyEvent;
  int shift = (k->dwControlKeyState & SHIFT_PRESSED) != 0;
  switch (k->wVirtualKeyCode) {
  case VK_LEFT:
    return shift ? TUI_PAN_LEFT : K_LEFT;
  case VK_RIGHT:
    return shift ? TUI_PAN_RIGHT : K_RIGHT;
  case VK_UP:
    return shift ? TUI_PAN_UP : K_UP;
  case VK_DOWN:
    return shift ? TUI_PAN_DOWN : K_DOWN;
  case VK_HOME:
    return K_HOME;
  case VK_END:
    return K_END;
  }
  return k->uChar.UnicodeChar;
}
#else
static int tui_in;
static struct termios tui_saved, tui_raw;
static const int tui_signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE, SIGTSTP};
static struct sigaction tui_actions[sizeof tui_signals / sizeof tui_signals[0]];
static size_t tui_action_count;
static volatile sig_atomic_t tui_interrupt, tui_suspend;
static int tui_pasting;

static void tui_signal(int sig) {
  if (sig == SIGTSTP)
    tui_suspend = 1;
  else if (!tui_interrupt)
    tui_interrupt = sig;
}
static int tui_stopped(void) { return tui_interrupt ? 128 + tui_interrupt : 0; }
static int tui_write(const char *s, size_t len, bool restoring) {
  while (len) {
    if (!restoring && (tui_stopped() || tui_suspend))
      return -1;
    ssize_t n = write(STDOUT_FILENO, s, len);
    if (n < 0 && errno == EINTR && !tui_stopped() && !tui_suspend)
      continue;
    if (n <= 0)
      return -1;
    s += n, len -= (size_t)n;
  }
  return 0;
}
static void tui_close(void) {
  while (tui_action_count) {
    size_t i = --tui_action_count;
    sigaction(tui_signals[i], &tui_actions[i], NULL);
  }
  if (tui_in != STDIN_FILENO)
    close(tui_in);
}
static int tui_open(void) {
  if (!isatty(STDOUT_FILENO))
    return -1;
  tui_in = isatty(STDIN_FILENO) ? STDIN_FILENO : open("/dev/tty", O_RDONLY | O_CLOEXEC);
  if (tui_in < 0)
    return -1;
  if (tui_in >= FD_SETSIZE || tcgetattr(tui_in, &tui_saved)) {
    tui_close();
    return -1;
  }
  tui_raw = tui_saved;
  tui_raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
  tui_raw.c_iflag &= ~(IXON | ICRNL | INLCR | IGNCR);
  tui_raw.c_cc[VMIN] = 1;
  tui_raw.c_cc[VTIME] = 0;
  struct sigaction action = {0};
  action.sa_handler = tui_signal;
  sigemptyset(&action.sa_mask);
  for (size_t i = 0; i < sizeof tui_signals / sizeof tui_signals[0]; i++) {
    if (sigaction(tui_signals[i], &action, &tui_actions[i])) {
      tui_close();
      return -1;
    }
    tui_action_count++;
  }
  return 0;
}
static int tui_enable(void) { return tcsetattr(tui_in, TCSANOW, &tui_raw); }
static void tui_disable(void) {
  if (tui_stopped() || tui_suspend)
    tcflush(tui_in, TCOFLUSH);
  while (tcsetattr(tui_in, TCSAFLUSH, &tui_saved) && errno == EINTR) {
  }
}
static int tui_byte(int timeout) {
  fd_set input;
  FD_ZERO(&input);
  FD_SET(tui_in, &input);
  struct timeval wait = {.tv_usec = timeout * 1000};
  // Use select to support /dev/tty on macOS.
  int ready = select(tui_in + 1, &input, NULL, NULL, &wait);
  if (!ready || (ready < 0 && errno == EINTR))
    return TUI_IDLE;
  if (ready < 0)
    return TUI_EOF;
  unsigned char byte;
  ssize_t n = read(tui_in, &byte, 1);
  return n == 1 ? byte : n < 0 && errno == EINTR ? TUI_IDLE : TUI_EOF;
}
static int tui_key(void) {
  int key = tui_byte(100);
  if (key != 27)
    return tui_pasting && key >= 0 ? TUI_IDLE : key;
  int prefix = tui_byte(45);
  if (prefix == TUI_IDLE)
    return tui_pasting ? TUI_IDLE : 27;
  if (prefix != '[' && prefix != 'O')
    return prefix == TUI_EOF ? TUI_EOF : TUI_IDLE;

  char params[32];
  size_t count = 0;
  while ((key = tui_byte(45)) >= 0 && (key < 0x40 || key > 0x7e)) {
    if (count < sizeof params - 1)
      params[count++] = (char)key;
  }
  params[count] = 0;
  if (prefix == '[' && key == '~') {
    if (!strcmp(params, "200")) {
      tui_pasting = 1;
      return TUI_IDLE;
    }
    if (!strcmp(params, "201")) {
      tui_pasting = 0;
      return TUI_IDLE;
    }
  }
  if (tui_pasting)
    return key == TUI_EOF ? TUI_EOF : TUI_IDLE;
  if (key == '~') {
    if (!strcmp(params, "1") || !strcmp(params, "7"))
      return K_HOME;
    if (!strcmp(params, "4") || !strcmp(params, "8"))
      return K_END;
    return TUI_IDLE;
  }
  int shift = !strcmp(params, "1;2");
  if (count && !shift)
    return TUI_IDLE;
  switch (key) {
  case 'A':
    return shift ? TUI_PAN_UP : K_UP;
  case 'B':
    return shift ? TUI_PAN_DOWN : K_DOWN;
  case 'C':
    return shift ? TUI_PAN_RIGHT : K_RIGHT;
  case 'D':
    return shift ? TUI_PAN_LEFT : K_LEFT;
  case 'H':
    return K_HOME;
  case 'F':
    return K_END;
  }
  return key == TUI_EOF ? TUI_EOF : TUI_IDLE;
}
#endif

static void tui_leave(void) {
  if (!tui_active)
    return;
  tui_active = 0;
#ifdef _WIN32
  tui_write(tui_end, sizeof tui_end - 1, true);
  tui_disable();
#else
  tui_disable();
  tui_write(tui_end, sizeof tui_end - 1, true);
#endif
}
static int tui_enter(void) {
  if (tui_enable()) {
    tui_disable();
    return -1;
  }
  tui_active = 1;
  return tui_write(tui_start, sizeof tui_start - 1, false);
}
static void tui_text(buf *o, const char *text, size_t width) {
  while (*text) {
    const char *printable;
    size_t n = imtools_terminal_char(&text, &printable);
    if (n > width)
      break;
    buf_put(o, printable, n);
    width -= n;
  }
}
static void tui_row(buf *o, int row) {
  char command[32];
  snprintf(command, sizeof command, "\033[%d;1H", row);
  puts_buf(o, command);
}
static int tui_luminance(uint32_t rgb) {
  return (54 * (int)(rgb >> 16) + 183 * (int)(rgb >> 8 & 255) + 19 * (int)(rgb & 255)) >> 8;
}
static void tui_sgr(buf *o, int channel, uint32_t rgb) {
  char command[32];
  snprintf(command, sizeof command, "\033[%d;2;%u;%u;%um", channel, rgb >> 16, rgb >> 8 & 255, rgb & 255);
  puts_buf(o, command);
}
static void tui_image(buf *o, const uint32_t *pixels, int cols, int rows, int color) {
  const uint32_t background = view_theme()->canvas;
  uint32_t fg = UINT32_MAX, bg = UINT32_MAX;
  for (int y = 0; y < rows; y++) {
    tui_row(o, y + 2);
    for (int x = 0; x < cols; x++) {
      uint32_t top = pixels[(size_t)(2 * y) * cols + x], bottom = pixels[(size_t)(2 * y + 1) * cols + x];
      if (!color) {
        static const char shades[] = ".:-=+*#%@";
        char shade = top == background && bottom == background
                         ? ' '
                         : shades[(tui_luminance(top) + tui_luminance(bottom)) * (sizeof shades - 1) / 512];
        buf_put(o, &shade, 1);
      } else {
        if (bg != bottom)
          tui_sgr(o, 48, bg = bottom);
        if (top != bottom && fg != top)
          tui_sgr(o, 38, fg = top);
        puts_buf(o, top == bottom ? " " : "\xe2\x96\x80");
      }
    }
  }
  if (color)
    puts_buf(o, "\033[0m");
}

static const struct {
  const char *action, *keys;
} tui_help[] = {
    {"Next image", "Right, Down, Space, N"},
    {"Previous image", "Left, Up, Backspace, P"},
    {"First / last image", "Home / End"},
    {"Pan", "WASD or Shift+arrows"},
    {"Zoom", "+, =, -"},
    {"Fit", "0 or F"},
    {"Actual pixels", "1"},
    {"Quit", "Q or Esc from the image"},
};
static int tui_help_rows(buf *o, int cols, int rows, int scroll) {
  int header = rows > 1;
  if (o && header) {
    const char *banner = "Help | ? / Esc closes | Up / Down scrolls";
    if (strlen(banner) > (size_t)cols)
      banner = cols >= 17 ? "? Close | Up/Down" : "? Close";
    tui_text(o, banner, (size_t)cols);
  }
  int action_width = 0, keys_width = 0;
  for (size_t i = 0; i < sizeof tui_help / sizeof tui_help[0]; i++) {
    int action = (int)strlen(tui_help[i].action), keys = (int)strlen(tui_help[i].keys);
    if (action > action_width)
      action_width = action;
    if (keys > keys_width)
      keys_width = keys;
  }
  int columns = cols >= action_width + 2 + keys_width;
  int line = 0;
  for (size_t i = 0; i < sizeof tui_help / sizeof tui_help[0]; i++) {
    char entry[128];
    snprintf(entry, sizeof entry, "%-*s%s%s", columns ? action_width : 0, tui_help[i].action, columns ? "  " : " - ",
             tui_help[i].keys);
    const char *text = entry;
    while (*text) {
      size_t width = strlen(text);
      if (width > (size_t)cols) {
        width = (size_t)cols;
        if (text[width] != ' ') {
          size_t split = width;
          while (split && text[split] != ' ')
            split--;
          if (split)
            width = split;
        }
      }
      if (o && line >= scroll && line - scroll < rows - header) {
        tui_row(o, line - scroll + header + 1);
        buf_put(o, text, width);
      }
      line++;
      text += width;
      while (*text == ' ')
        text++;
    }
  }
  return line > rows - header ? line - (rows - header) : 0;
}
static void tui_title(buf *o, int cols) {
  const char *title = view_title();
  if (strlen(title) > (size_t)cols || *view_status()) {
    const char *hint = cols >= 24 ? "? Help | " : "? ";
    tui_text(o, hint, (size_t)cols);
    cols -= (int)strlen(hint);
  }
  if (cols > 0)
    tui_text(o, title, (size_t)cols);
}
static int tui_dispatch(int key) {
  switch (key) {
  case 'a':
  case 'A':
  case TUI_PAN_LEFT:
    view_drag(-6, 0);
    return 1;
  case 'd':
  case 'D':
  case TUI_PAN_RIGHT:
    view_drag(6, 0);
    return 1;
  case 'w':
  case 'W':
  case TUI_PAN_UP:
    view_drag(0, -12);
    return 1;
  case 's':
  case 'S':
  case TUI_PAN_DOWN:
    view_drag(0, 12);
    return 1;
  case K_LEFT:
  case K_RIGHT:
  case K_UP:
  case K_DOWN:
  case K_HOME:
  case K_END:
  case 'n':
  case 'N':
  case 'p':
  case 'P':
  case ' ':
  case 8:
  case 127:
    view_key(key);
    return 1; // Redraw because a skipped file can leave a diagnostic on the active screen.
  case '+':
  case '=':
  case '-':
  case '0':
  case '1':
  case 'f':
  case 'F':
    return view_key(key);
  }
  return 0;
}

int view_tui(void) {
  const char *term = getenv("TERM");
  if ((term && !strcmp(term, "dumb")) || tui_open()) {
    fputs("im: interactive viewing requires a terminal\n", stderr);
    return 1;
  }
  if (atexit(tui_leave)) {
    tui_close();
    return 1;
  }
  int status = tui_enter() != 0;
  if (status)
    fputs("im: cannot initialize interactive terminal\n", stderr);
  int cols = 0, rows = 0, helping = 0, scroll = 0, help_limit = 0, redraw = 1;
  int color = imtools_terminal_color_allowed();
  uint32_t *pixels = NULL;
  size_t capacity = 0;
  buf output = {0};
  while (!status && !tui_stopped()) {
#ifndef _WIN32
    if (tui_suspend) {
      tui_leave();
      tui_suspend = 0;
      if (tui_stopped())
        break;
      raise(SIGSTOP);
      if (tui_stopped())
        break;
      if (tui_enter()) {
        status = 1;
        break;
      }
      tui_pasting = 0;
      redraw = 1;
    }
#endif
    int w, h, xp, yp;
    term_size(&w, &h, &xp, &yp);
    if (w > 512)
      w = 512;
    if (h > 256)
      h = 256;
    if (redraw || cols != w || rows != h) {
      cols = w, rows = h, redraw = 0, output.n = 0;
      puts_buf(&output, "\033[H\033[J");
      if (helping) {
        help_limit = tui_help_rows(NULL, cols, rows, 0);
        if (scroll > help_limit)
          scroll = help_limit;
        tui_help_rows(&output, cols, rows, scroll);
      } else {
        if (rows > 1) {
          int height = 2 * (rows - 1);
          if (view_framebuffer(&pixels, &capacity, cols, height)) {
            status = 1;
            break;
          }
          view_render(pixels, cols, height);
        }
        tui_title(&output, cols);
        if (rows > 1)
          tui_image(&output, pixels, cols, rows - 1, color);
      }
      if (tui_write((const char *)output.p, output.n, false)) {
#ifndef _WIN32
        if (tui_suspend)
          continue;
#endif
        status = 1;
        break;
      }
    }
    int key = tui_key();
#ifndef _WIN32
    if (tui_suspend)
      continue;
#endif
    if (key == TUI_EOF) {
      status = 1;
      break;
    }
    if (key == 3) {
      status = 130;
      break;
    }
    if (key == 'q' || key == 'Q' || (!helping && key == 27))
      break;
    if (key == '?' || (helping && key == 27)) {
      helping = !helping;
      scroll = 0;
      redraw = 1;
    } else if (helping) {
      if (key == K_UP && scroll > 0)
        scroll--, redraw = 1;
      if (key == K_DOWN && scroll < help_limit)
        scroll++, redraw = 1;
    } else {
      redraw = tui_dispatch(key);
    }
  }
  tui_leave();
  tui_close();
  free(output.p);
  free(pixels);
  int interrupted = tui_stopped();
#ifndef _WIN32
  if (interrupted)
    raise(interrupted - 128);
#endif
  return interrupted ? interrupted : status;
}
