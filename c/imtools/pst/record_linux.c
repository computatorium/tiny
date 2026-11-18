#ifdef __linux__
#define _GNU_SOURCE
#include "record.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../common/process.h"

extern char **environ;

#if defined(HAVE_DBUS) && defined(HAVE_GSTREAMER)
#include "record_portal.h"
#endif

enum { ENCODER_MISSING = -1 };

static int record_error(const char *message) {
  fprintf(stderr, "pst: %s\n", message);
  return 1;
}

static int64_t monotonic_ns(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

// Search PATH without invoking a shell for files with an unrecognized executable format.
static int exec_encoder(char *const argv[], const char *search) {
  int error = ENOENT;
  size_t name = strlen(argv[0]);
  for (const char *dir = search;;) {
    size_t len = strcspn(dir, ":");
    char path[PATH_MAX];
    if (len + name + 2 <= sizeof path) {
      memcpy(path, dir, len);
      size_t prefix = len;
      if (len)
        path[prefix++] = '/';
      memcpy(path + prefix, argv[0], name + 1);
      execve(path, argv, environ);
      if (errno == EACCES)
        error = EACCES;
      else if (errno != ENOENT && errno != ENOTDIR)
        return errno;
    }
    if (!dir[len])
      return error;
    dir += len + 1;
  }
}

static int start_encoder(pid_t *pid, int *input, char *const argv[], bool progress) {
  int pair[2], report[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0)
    return record_error("cannot open recording pipe");
  if (pipe2(report, O_CLOEXEC) < 0) {
    close(pair[0]);
    close(pair[1]);
    return record_error("cannot open encoder startup pipe");
  }
  imtools_waitable_children();
  const char *search = getenv("PATH");
  pid_t owner = getpid(), child = fork();
  int error = errno;
  if (!child) {
    close(report[0]);
    close(pair[0]);
    struct sigaction def = {.sa_handler = SIG_DFL};
    sigset_t mask;
    sigemptyset(&def.sa_mask);
    sigemptyset(&mask);
    // Check the parent after registering the death signal to cover a death during setup.
    if (prctl(PR_SET_PDEATHSIG, SIGKILL) < 0) {
      error = errno;
    } else if (getppid() != owner) {
      _exit(1);
    } else if (setpgid(0, 0) < 0 || sigaction(SIGINT, &def, NULL) || sigaction(SIGTERM, &def, NULL) ||
               sigaction(SIGHUP, &def, NULL) || sigaction(SIGPIPE, &def, NULL) ||
               sigprocmask(SIG_SETMASK, &mask, NULL) || dup2(pair[1], STDIN_FILENO) < 0 ||
               (progress && (dup2(pair[1], STDOUT_FILENO) < 0 ||
                             (pair[1] == STDOUT_FILENO && fcntl(STDOUT_FILENO, F_SETFD, 0) < 0)))) {
      error = errno;
    } else {
      if (pair[1] != STDIN_FILENO && (!progress || pair[1] != STDOUT_FILENO))
        close(pair[1]);
      error = exec_encoder(argv, search ? search : "/bin:/usr/bin");
    }
    while (write(report[1], &error, sizeof error) < 0 && errno == EINTR) {
    }
    _exit(1);
  }
  close(report[1]);
  close(pair[1]);
  if (child > 0) {
    // A successful exec closes the pipe, while a setup failure writes errno.
    ssize_t got;
    do
      got = read(report[0], &error, sizeof error);
    while (got < 0 && errno == EINTR);
    if (!got) {
      close(report[0]);
      *pid = child;
      *input = pair[0];
      return 0;
    }
    if (got != sizeof error) {
      error = got < 0 ? errno : EIO;
      kill(child, SIGKILL);
    }
    imtools_wait_status(child);
  }
  close(report[0]);
  close(pair[0]);
  if (error == ENOENT)
    return ENCODER_MISSING;
  fprintf(stderr, "pst: cannot start FFmpeg: %s\n", strerror(error));
  return 1;
}

static bool read_progress(int fd, char line[64], size_t *length) {
  char buf[4096];
  ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
  for (ssize_t i = 0; i < n; i++) {
    if (buf[i] == '\n') {
      line[*length] = 0;
      *length = 0;
      if (!strncmp(line, "frame=", 6) && strtoul(line + 6, NULL, 10) > 0)
        return true;
    } else if (*length < 63) {
      line[(*length)++] = buf[i];
    }
  }
  return false;
}

static int finish_encoder(const RecordOptions *opts, pid_t pid, int input, bool progress) {
  int64_t deadline = 0, startup = monotonic_ns() + 15000000000;
  char line[64];
  size_t length = 0;
  bool started = !progress;
  if (!progress) {
    close(input);
    deadline = monotonic_ns() + 10000000000;
  }
  for (;;) {
    int status;
    pid_t child = waitpid(pid, &status, WNOHANG);
    if (child < 0 && errno != EINTR) {
      if (progress)
        close(input);
      return record_error("cannot wait for FFmpeg");
    }
    if (progress && read_progress(input, line, &length) && !started) {
      started = true;
      opts->started();
    }
    if (child == pid) {
      if (progress)
        close(input);
      return started && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : record_error("FFmpeg recording failed");
    }
    if (!deadline && opts->stopped()) {
      send(input, "q\n", 2, MSG_NOSIGNAL | MSG_DONTWAIT);
      // Keep reading FFmpeg's progress while it finalizes the MP4.
      shutdown(input, SHUT_WR);
      deadline = monotonic_ns() + 10000000000;
    }
    int64_t now = monotonic_ns();
    if (deadline ? now >= deadline : !started && now >= startup) {
      kill(pid, SIGKILL);
      imtools_wait_status(pid);
      if (progress)
        close(input);
      return record_error(deadline ? "FFmpeg timed out while finalizing the recording"
                                   : "FFmpeg timed out while starting the recording");
    }
    poll(NULL, 0, 20);
  }
}

static int start_ffmpeg(const RecordOptions *opts, char *const *source, pid_t *pid, int *input, bool progress) {
  char *path = NULL;
  if (asprintf(&path, "file:%s", opts->path) < 0)
    return record_error("cannot allocate recording path");
  char frames[32];
  char *argv[52] = {"ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-abort_on", "empty_output_stream"};
  int n = 7;
  if (progress) {
    argv[n++] = "-stats_period", argv[n++] = "0.1";
    argv[n++] = "-progress", argv[n++] = "pipe:1";
  }
  for (; *source; source++)
    argv[n++] = *source;
  if (progress)
    argv[n++] = "-tune", argv[n++] = "zerolatency";
  // A duration shorter than one frame still needs one frame in the MP4.
  double limit = ceil(opts->duration * opts->fps);
  if (progress && limit > 0 && limit < (double)INT64_MAX) {
    snprintf(frames, sizeof frames, "%lld", (long long)limit);
    argv[n++] = "-frames:v", argv[n++] = frames;
  }
  char *const output[] = {"-an",       "-vf",     "pad=ceil(iw/2)*2:ceil(ih/2)*2",
                          "-c:v",      "libx264", "-preset",
                          "ultrafast", "-crf",    "23",
                          "-pix_fmt",  "yuv420p", "-f",
                          "mp4",       path,      NULL};
  for (int i = 0; output[i]; i++)
    argv[n++] = output[i];
  argv[n] = NULL;
  int result = start_encoder(pid, input, argv, progress);
  free(path);
  return result;
}

static int record_x11(const RecordOptions *opts, const char *display) {
  Box r = opts->region;
  if (!empty(r) && (r.x < 0 || r.y < 0))
    return record_error("X11 recording region lies outside the desktop");
  char rate[16], size[32], x[16], y[16];
  snprintf(rate, sizeof rate, "%d", opts->fps);
  snprintf(size, sizeof size, "%dx%d", r.w, r.h);
  snprintf(x, sizeof x, "%d", r.x), snprintf(y, sizeof y, "%d", r.y);
  char *source[24] = {"-stdin",     "-probesize", "32",          "-analyzeduration",      "1", "-f", "x11grab",
                      "-framerate", rate,         "-draw_mouse", opts->cursor ? "1" : "0"};
  int n = 11;
  if (!empty(r)) {
    source[n++] = "-video_size", source[n++] = size;
    source[n++] = "-grab_x", source[n++] = x;
    source[n++] = "-grab_y", source[n++] = y;
  }
  source[n++] = "-i", source[n++] = (char *)display;
  pid_t pid;
  int input;
  if (opts->stopped())
    return record_error("recording stopped before the first frame");
  int result = start_ffmpeg(opts, source, &pid, &input, true);
  if (result)
    return result == ENCODER_MISSING ? record_error("recording requires FFmpeg with libx264") : result;
  return finish_encoder(opts, pid, input, true);
}

static bool write_frame(const RecordOptions *opts, int input, const uint8_t *p, size_t bytes) {
  int64_t progress = monotonic_ns();
  while (bytes) {
    ssize_t n = send(input, p, bytes, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (n > 0) {
      p += n;
      bytes -= n;
      progress = monotonic_ns();
    } else if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
      if (opts->stopped() && monotonic_ns() - progress >= 2000000000)
        return false;
      struct pollfd out = {input, POLLOUT, 0};
      poll(&out, 1, 20);
    } else {
      return false;
    }
  }
  return true;
}

static int record_wayland_direct(const RecordOptions *opts, Box area) {
  if (opts->stopped())
    return record_error("recording stopped before the first frame");
  Image frame = {0};
  if (!opts->grab(area, &frame) || !frame.rgb || frame.w <= 0 || frame.h <= 0 ||
      (uint64_t)frame.w * frame.h * 3 > (512u << 20)) {
    free(frame.rgb);
    return record_error("cannot capture the first Wayland recording frame");
  }
  int w = frame.w, h = frame.h;
  char rate[16], size[32];
  snprintf(rate, sizeof rate, "%d", opts->fps), snprintf(size, sizeof size, "%dx%d", w, h);
  char *const source[] = {"-nostdin", "-use_wallclock_as_timestamps",
                          "1",        "-f",
                          "rawvideo", "-pixel_format",
                          "rgb24",    "-video_size",
                          size,       "-framerate",
                          rate,       "-i",
                          "pipe:0",   "-r",
                          rate,       NULL};
  int input;
  pid_t pid;
  int result = start_ffmpeg(opts, source, &pid, &input, false);
  if (result) {
    free(frame.rgb);
    return result;
  }
  opts->started();
  int64_t next = monotonic_ns(), period = 1000000000 / opts->fps;
  bool ok;
  for (;;) {
    ok = write_frame(opts, input, frame.rgb, (size_t)w * h * 3);
    free(frame.rgb);
    frame = (Image){0};
    if (!ok) {
      record_error("cannot send a Wayland recording frame to FFmpeg");
      break;
    }
    next += period;
    int64_t now = monotonic_ns();
    while (now < next && !opts->stopped()) {
      int64_t ms = (next - now + 999999) / 1000000;
      poll(NULL, 0, ms > 20 ? 20 : (int)ms);
      now = monotonic_ns();
    }
    if (opts->stopped())
      break;
    if (next < now - period)
      next = now;
    if (!opts->grab(area, &frame) || !frame.rgb || frame.w != w || frame.h != h) {
      free(frame.rgb);
      record_error("Wayland recording frame could not be captured at the original size");
      ok = false;
      break;
    }
  }
  result = finish_encoder(opts, pid, input, false);
  return !ok || result;
}

int pst_record_backend(const RecordOptions *opts) {
  const char *wayland = getenv("WAYLAND_DISPLAY"), *x11 = getenv("DISPLAY");
  if (wayland && *wayland) {
    bool direct_region = opts->grab && !empty(opts->region);
    if (direct_region) {
      int result = record_wayland_direct(opts, opts->region);
      if (result != ENCODER_MISSING)
        return result;
    }
#if defined(HAVE_DBUS) && defined(HAVE_GSTREAMER)
    int portal = pst_record_portal(opts);
    if (portal != PORTAL_UNAVAILABLE)
      return portal;
#endif
    if (!direct_region && opts->grab && !empty(opts->fallback_region)) {
      int result = record_wayland_direct(opts, opts->fallback_region);
      if (result != ENCODER_MISSING)
        return result;
    }
    return record_error("Wayland recording requires the ScreenCast portal and GStreamer PipeWire and H.264 plugins, "
                        "or a compositor with native screen capture support and FFmpeg");
  }
  if (x11 && *x11)
    return record_x11(opts, x11);
  return record_error("no Wayland or X11 display is available for recording");
}
#endif
