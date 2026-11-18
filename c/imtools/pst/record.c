#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#elif defined(__linux__)
#define _GNU_SOURCE
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "record.h"
#include "../common/config.h"
#include "../common/publish.h"
#include <math.h>
#include <signal.h>
#include <time.h>
#ifdef _WIN32
#include <conio.h>
#include <direct.h>
#include <io.h>
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#endif

static bool control_input, terminal_input;
static double duration, started = -1;
#ifdef _WIN32
static volatile LONG stopped;
static BOOL WINAPI interrupt(DWORD reason) {
  if (reason != CTRL_C_EVENT && reason != CTRL_BREAK_EVENT)
    return FALSE;
  InterlockedExchange(&stopped, 1);
  return TRUE;
}
static double now(void) { return GetTickCount64() / 1000.; }
#else
static volatile sig_atomic_t stopped;
static void interrupt(int signal) {
  (void)signal;
  stopped = 1;
}
static double now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}
#endif

static void record_started(void) {
  started = now();
  if (terminal_input)
    fputs("Recording. Press Enter or Ctrl-C to save.\n", stderr);
}

static bool stop_requested(void) {
  if (stopped || (duration && started >= 0 && now() - started >= duration))
    return true;
#ifdef _WIN32
  if (terminal_input && _kbhit()) {
    int key = _getch();
    if (key == '\r' || key == '\n')
      InterlockedExchange(&stopped, 1);
  } else if (control_input && !terminal_input) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD available = 0;
    if (!PeekNamedPipe(input, NULL, 0, NULL, &available, NULL) || available)
      InterlockedExchange(&stopped, 1);
  }
#else
  if (terminal_input || control_input) {
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};
    if (poll(&input, 1, 0) > 0 && input.revents) {
      char buf[128];
      ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
      if ((n >= 0 && control_input) || (n > 0 && memchr(buf, '\n', (size_t)n)) ||
          (n < 0 && errno != EINTR && errno != EAGAIN))
        stopped = 1;
      if (!n)
        terminal_input = false;
    }
  }
#endif
  return stopped != 0;
}

static const char *basename_part(const char *path) {
  const char *slash = strrchr(path, '/');
#ifdef _WIN32
  const char *backslash = strrchr(path, '\\');
  if (backslash && (!slash || backslash > slash))
    slash = backslash;
#endif
  return slash ? slash + 1 : path;
}

static bool movie_name(const char *path) {
  size_t n = strlen(path);
  return n >= 4 && path[n - 4] == '.' && (path[n - 3] == 'm' || path[n - 3] == 'M') &&
         (path[n - 2] == 'p' || path[n - 2] == 'P') && path[n - 1] == '4';
}

static int record_error(const char *message, const char *detail) {
  fprintf(stderr, "pst record: %s%s%s\n", message, detail ? ": " : "", detail ? detail : "");
  return 1;
}

static int output_error(const char *message, const char *path) {
  fprintf(stderr, "pst record: %s '%s': %s\n", message, *path ? path : ".", strerror(errno));
  return 1;
}

static int bad_argument(const char *message, const char *arg) {
  record_error(message, arg);
  fputs("Try 'pst help record'.\n", stderr);
  return 2;
}

static void fps_setting(const char *key, const char *value, void *data) {
  RecordOptions *opts = data;
  if (!strcmp(key, "pst.record_fps")) {
    int fps = imtools_config_int(value, 1, 120, 0);
    if (fps)
      opts->fps = fps;
  }
}

static int record_file(const char *source, const char *dest, bool silent, RecordOptions *opts) {
  const char *base = basename_part(dest);
  bool automatic = !*base || !strcmp(base, ".mp4");
  if (!automatic && !movie_name(base))
    return bad_argument("expected a .mp4 filename or directory ending in /", dest);
  char path[4096], stage[4096], temp[4128], stamp[64] = "";
  size_t dirlen = (size_t)(base - dest);
  if (strlen(dest) >= sizeof path || dirlen + 80 >= sizeof stage)
    return record_error("output path too long", dest);
  if (!automatic) {
    struct stat st;
#ifdef _WIN32
    if (!stat(dest, &st))
#else
    if (!lstat(dest, &st))
#endif
      return record_error("output already exists", dest);
    if (errno != ENOENT)
      return output_error("cannot inspect output", dest);
  }
  memcpy(stage, dest, dirlen);
#ifdef _WIN32
  bool made = false;
  for (int i = 0; i < 100 && !made; i++) {
    snprintf(stage + dirlen, sizeof stage - dirlen, ".pst-record-%lu-%d", GetCurrentProcessId(), i);
    made = _mkdir(stage) == 0;
    if (!made && errno != EEXIST)
      break;
  }
  if (!made)
#else
  strcpy(stage + dirlen, ".pst-record-XXXXXX");
  if (!mkdtemp(stage))
#endif
    return output_error("cannot prepare output", dest);
  snprintf(temp, sizeof temp, "%s/recording.mp4", stage);
  opts->path = temp;
  FILE *out = fopen(temp, "wb");
  int result;
  if (!out || fclose(out))
    result = output_error("cannot prepare output", dest);
  else {
    result = stopped ? 1 : pst_record_source(source, opts);
    if (!result && stop_requested())
      result = 1;
  }
  if (!result && automatic) {
    time_t wall = time(NULL);
    struct tm *tm = localtime(&wall);
    if (!tm || !strftime(stamp, sizeof stamp, "pst-%Y%m%d-%H%M%S", tm))
      result = record_error("cannot generate recording name", NULL);
  }
  if (!result)
    result = pst_record_backend(opts);
  if (!result) {
#ifdef _WIN32
    struct _stat64 st;
    bool valid = !_stat64(temp, &st) && st.st_size > 0;
#else
    struct stat st;
    bool valid = !stat(temp, &st) && st.st_size > 0;
#endif
    if (!valid)
      result = record_error("recorder produced an empty file", NULL);
  }
  if (!result) {
    for (int i = 1;; i++) {
      if (!automatic)
        strcpy(path, dest);
      else {
        memcpy(path, dest, dirlen);
        if (i == 1)
          snprintf(path + dirlen, sizeof path - dirlen, "%s.mp4", stamp);
        else
          snprintf(path + dirlen, sizeof path - dirlen, "%s-%d.mp4", stamp, i);
      }
      if (imtools_publish_new(temp, path)) {
        if (!silent && (puts(path) == EOF || fflush(stdout)))
          result = record_error("cannot report saved path", path);
        break;
      }
      if (!automatic || errno != EEXIST || i >= 9999) {
        output_error("cannot save", path);
        return record_error("completed recording preserved at", temp);
      }
    }
  }
  remove(temp);
#ifdef _WIN32
  _rmdir(stage);
#else
  rmdir(stage);
#endif
  return result;
}

int pst_record_command(int argc, char **argv) {
  RecordOptions opts = {.fps = 30, .display = -1, .stopped = stop_requested, .started = record_started};
  imtools_config_load(fps_setting, &opts);
  const char *args[2] = {0};
  bool options = true, silent = false;
  int count = 0;
  for (int i = 0; i < argc; i++) {
    const char *a = argv[i];
    if (options && !strcmp(a, "--"))
      options = false;
    else if (options && (!strcmp(a, "-c") || !strcmp(a, "--cursor")))
      opts.cursor = true;
    else if (options && (!strcmp(a, "-s") || !strcmp(a, "--silent")))
      silent = true;
    else if (options && !strcmp(a, "--stop-stdin"))
      control_input = true;
    else if (options && (!strcmp(a, "--fps") || !strncmp(a, "--fps=", 6) || !strcmp(a, "--duration") ||
                         !strncmp(a, "--duration=", 11))) {
      bool fps = a[2] == 'f';
      const char *value = strchr(a, '=');
      if (value)
        value++;
      else if (i + 1 < argc)
        value = argv[++i];
      else
        return bad_argument("missing value", a);
      if (fps) {
        opts.fps = imtools_config_int(value, 1, 120, 0);
        if (!opts.fps)
          return bad_argument("fps must be an integer from 1 to 120", value);
      } else {
        char *end;
        duration = strtod(value, &end);
        if (end == value || *end || !isfinite(duration) || duration <= 0)
          return bad_argument("duration must be a finite positive number of seconds", value);
      }
    } else if (options && a[0] == '-')
      return bad_argument("unknown option", a);
    else if (count < 2)
      args[count++] = a;
    else
      return bad_argument("unexpected argument", a);
  }
  if (count == 1 && (movie_name(args[0]) || !*basename_part(args[0])))
    args[1] = args[0], args[0] = NULL;
#ifdef _WIN32
  terminal_input = _isatty(_fileno(stdin));
  if (!SetConsoleCtrlHandler(interrupt, TRUE))
    return record_error("cannot enable interrupt handling", NULL);
#else
  // Native encoders may recreate the staged file before publication.
  mode_t mask = umask(077);
  umask(mask | 077);
  terminal_input = isatty(STDIN_FILENO);
  struct sigaction action = {.sa_handler = interrupt};
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGINT, &action, NULL) || sigaction(SIGTERM, &action, NULL) || sigaction(SIGHUP, &action, NULL))
    return record_error("cannot enable interrupt handling", strerror(errno));
#endif
  opts.duration = duration;
  return record_file(args[0], args[1] ? args[1] : "", silent, &opts);
}

#if !defined(__APPLE__) && !defined(_WIN32) && !defined(__linux__)
int pst_record_backend(const RecordOptions *opts) {
  (void)opts;
  return record_error("screen recording is unavailable on this platform", NULL);
}
#endif
