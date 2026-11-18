#ifndef IMTOOLS_VIEWER_H
#define IMTOOLS_VIEWER_H
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p6.h"
#include "sibling.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "windows_argv.h"

static bool imtools_open_viewer_parts(const void *prefix, size_t prefix_size, const void *data, size_t size,
                                      char *error, size_t cap) {
  char exe[4096], line[8192], dir[MAX_PATH], path[MAX_PATH];
  imtools_find_im(exe, sizeof exe);
  if (!*exe)
    return snprintf(error, cap, "cannot start im: executable not found"), false;
  char *argv[] = {exe, "v", "--handoff", "-", NULL};
  if (!imtools_windows_command(line, sizeof line, argv))
    return snprintf(error, cap, "cannot start im: command too long"), false;
  SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
  HANDLE input = INVALID_HANDLE_VALUE, output = INVALID_HANDLE_VALUE, ready[2] = {NULL, NULL};
  bool ok = false;
  DWORD err = ERROR_GEN_FAILURE, n;
  DWORD len = GetTempPathA(sizeof dir, dir);
  if (!len || len >= sizeof dir)
    goto done;
  for (unsigned i = 0; i < 100; i++) {
    int k = snprintf(path, sizeof path, "%simtools-%lu-%llu-%u.tmp", dir, (unsigned long)GetCurrentProcessId(),
                     (unsigned long long)GetTickCount64(), i);
    if (k < 0 || (size_t)k >= sizeof path)
      goto done;
    input = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, &sa, CREATE_NEW,
                        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (input != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS)
      break;
  }
  if (input == INVALID_HANDLE_VALUE)
    goto done;
  for (int i = 0; i < 2; i++) {
    const unsigned char *p = i ? data : prefix;
    size_t left = i ? size : prefix_size;
    while (left) {
      DWORD chunk = left > 1048576 ? 1048576 : (DWORD)left;
      if (!WriteFile(input, p, chunk, &n, NULL) || !n)
        goto done;
      p += n, left -= n;
    }
  }
  if (!SetFilePointerEx(input, (LARGE_INTEGER){.QuadPart = 0}, NULL, FILE_BEGIN))
    goto done;
  output = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
  if (output == INVALID_HANDLE_VALUE || !CreatePipe(&ready[0], &ready[1], &sa, 0) ||
      !SetHandleInformation(ready[0], HANDLE_FLAG_INHERIT, 0))
    goto done;
  PROCESS_INFORMATION pi;
  ok = imtools_windows_spawn(exe, line, input, ready[1], output, &pi);
  if (ok) {
    CloseHandle(ready[1]);
    ready[1] = NULL;
    ok = false;
    for (ULONGLONG start = GetTickCount64(); GetTickCount64() - start < 10000;) {
      DWORD available = 0;
      char ack;
      if (!PeekNamedPipe(ready[0], NULL, 0, NULL, &available, NULL))
        break;
      if (available) {
        ok = ReadFile(ready[0], &ack, 1, &n, NULL) && n == 1 && ack == 'R';
        break;
      }
      if (WaitForSingleObject(pi.hProcess, 10) == WAIT_OBJECT_0)
        break;
    }
    if (!ok)
      TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!ok)
      SetLastError(ERROR_NOT_READY);
  }
done:
  err = GetLastError();
  if (input != INVALID_HANDLE_VALUE)
    CloseHandle(input);
  if (output != INVALID_HANDLE_VALUE)
    CloseHandle(output);
  if (ready[0])
    CloseHandle(ready[0]);
  if (ready[1])
    CloseHandle(ready[1]);
  if (!ok)
    snprintf(error, cap, "cannot start im (Windows error %lu)", (unsigned long)err);
  return ok;
}
#else
#include <fcntl.h>
#include <spawn.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;

// Pass the captured pixels in an unlinked file so large images can outlive the capture process.
static bool imtools_open_viewer_parts(const void *prefix, size_t prefix_size, const void *data, size_t size,
                                      char *error, size_t cap) {
  FILE *input = tmpfile();
  int err = errno;
  if (!input)
    goto failed;
  if ((prefix_size && fwrite(prefix, 1, prefix_size, input) != prefix_size) || fwrite(data, 1, size, input) != size ||
      fflush(input) || fseek(input, 0, SEEK_SET)) {
    err = errno ? errno : EIO;
    fclose(input);
    goto failed;
  }
  // Keep the temporary descriptor away from stdio, even if the caller closed it.
  int fd = fcntl(fileno(input), F_DUPFD_CLOEXEC, 3);
  err = errno;
  fclose(input);
  if (fd < 0)
    goto failed;
  char exe[8192];
  imtools_find_im(exe, sizeof exe);
  if (!*exe) {
    close(fd);
    err = ENOENT;
    goto failed;
  }
  int raw[2], ready[2];
  if (pipe(raw)) {
    err = errno;
    close(fd);
    goto failed;
  }
  ready[0] = fcntl(raw[0], F_DUPFD_CLOEXEC, 3);
  ready[1] = fcntl(raw[1], F_DUPFD_CLOEXEC, 3);
  err = errno;
  close(raw[0]);
  close(raw[1]);
  if (ready[0] < 0 || ready[1] < 0) {
    if (ready[0] >= 0)
      close(ready[0]);
    if (ready[1] >= 0)
      close(ready[1]);
    close(fd);
    goto failed;
  }
  // Keep the child waitable during failure cleanup so its PID cannot be reused before signaling it.
  struct sigaction prior, waitable = {.sa_handler = SIG_DFL};
  sigemptyset(&waitable.sa_mask);
  if (sigaction(SIGCHLD, &waitable, &prior)) {
    err = errno;
    close(fd);
    close(ready[0]);
    close(ready[1]);
    goto failed;
  }
  char *argv[] = {exe, "v", "--handoff", "-", NULL};
  posix_spawn_file_actions_t actions;
  pid_t child = 0;
  err = posix_spawn_file_actions_init(&actions);
  if (!err) {
    posix_spawnattr_t attr;
    if (!(err = posix_spawn_file_actions_adddup2(&actions, fd, STDIN_FILENO)) &&
        !(err = posix_spawn_file_actions_addclose(&actions, fd)) &&
        !(err = posix_spawn_file_actions_adddup2(&actions, ready[1], STDOUT_FILENO)) &&
        !(err = posix_spawn_file_actions_addclose(&actions, ready[0])) &&
        !(err = posix_spawn_file_actions_addclose(&actions, ready[1])) &&
        !(err = posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)) &&
        !(err = posix_spawnattr_init(&attr))) {
      if (!(err = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP)) &&
          !(err = posix_spawnattr_setpgroup(&attr, 0)))
        err = posix_spawn(&child, exe, &actions, &attr, argv, environ);
      posix_spawnattr_destroy(&attr);
    }
    posix_spawn_file_actions_destroy(&actions);
  }
  close(fd);
  close(ready[1]);
  if (!err) {
    struct pollfd p = {ready[0], POLLIN, 0};
    char ack = 0;
    struct timespec t;
    int r = -1;
    if (!clock_gettime(CLOCK_MONOTONIC, &t)) {
      int64_t deadline = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000 + 10000;
      for (;;) {
        if (clock_gettime(CLOCK_MONOTONIC, &t))
          break;
        int64_t left = deadline - ((int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000);
        r = left > 0 ? poll(&p, 1, (int)left) : 0;
        if (r >= 0 || errno != EINTR)
          break;
      }
    }
    if (r <= 0 || read(ready[0], &ack, 1) != 1 || ack != 'R') {
      err = r == 0 ? ETIMEDOUT : EIO;
      kill(child, SIGKILL);
      while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
      }
    }
  }
  close(ready[0]);
  sigaction(SIGCHLD, &prior, NULL);
  if (!err)
    return true;
failed:
  snprintf(error, cap, "cannot start im: %s", strerror(err));
  return false;
}
#endif

static inline bool imtools_open_viewer_rgb(int w, int h, const uint8_t *rgb, char *error, size_t cap) {
  char header[64];
  size_t pixels = 0;
  size_t size = imtools_p6_header(header, w, h, &pixels);
  if (!size || !rgb)
    return snprintf(error, cap, "cannot start im: invalid screenshot"), false;
  return imtools_open_viewer_parts(header, size, rgb, pixels, error, cap);
}
#endif
