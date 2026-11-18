#ifndef IMTOOLS_FILTER_PROCESS_H
#define IMTOOLS_FILTER_PROCESS_H
#include "sibling.h"
#include <stdint.h>

#include <stdlib.h>

enum { CHUNK = 65536 };

typedef struct {
  const void *data;
  size_t size;
} FilterInput;

typedef struct {
  uint8_t *bytes;
  size_t size, capacity, limit;
} FilterOutput;

static bool append(FilterOutput *out, const uint8_t *chunk, size_t size) {
  if (size > out->limit - out->size)
    return false;
  size_t needed = out->size + size + 1;
  if (needed > out->capacity) {
    size_t capacity = out->capacity ? out->capacity * 2 : CHUNK;
    if (capacity < needed)
      capacity = needed;
    if (capacity > out->limit + 1)
      capacity = out->limit + 1;
    uint8_t *bytes = realloc(out->bytes, capacity);
    if (!bytes)
      return false;
    out->bytes = bytes;
    out->capacity = capacity;
  }
  memcpy(out->bytes + out->size, chunk, size);
  out->size += size;
  out->bytes[out->size] = 0;
  return true;
}

#ifdef _WIN32
#include "windows_argv.h"

static HANDLE windows_input(const FilterInput input[2], SECURITY_ATTRIBUTES *security) {
  if (!input[0].size)
    return CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, security, OPEN_EXISTING, 0, NULL);
  char dir[MAX_PATH], path[MAX_PATH];
  DWORD len = GetTempPathA(sizeof dir, dir);
  if (!len || len >= sizeof dir)
    return INVALID_HANDLE_VALUE;
  HANDLE file = INVALID_HANDLE_VALUE;
  for (unsigned i = 0; i < 100; i++) {
    int n = snprintf(path, sizeof path, "%simtools-encode-%lu-%llu-%u.tmp", dir, (unsigned long)GetCurrentProcessId(),
                     (unsigned long long)GetTickCount64(), i);
    if (n < 0 || (size_t)n >= sizeof path)
      return INVALID_HANDLE_VALUE;
    file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, security, CREATE_NEW,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS)
      break;
  }
  if (file == INVALID_HANDLE_VALUE)
    return file;
  bool ok = true;
  for (int i = 0; ok && i < 2; i++) {
    const uint8_t *p = input[i].data;
    size_t left = input[i].size;
    while (ok && left) {
      DWORD n, chunk = left > 1048576 ? 1048576 : (DWORD)left;
      ok = WriteFile(file, p, chunk, &n, NULL) && n;
      if (ok)
        p += n, left -= n;
    }
  }
  if (!ok || !SetFilePointerEx(file, (LARGE_INTEGER){.QuadPart = 0}, NULL, FILE_BEGIN))
    return CloseHandle(file), INVALID_HANDLE_VALUE;
  return file;
}

static bool run_filter(char *argv[], const FilterInput input[2], FilterOutput *out, int timeout, bool manage_signals) {
  (void)manage_signals;
  char line[8192];
  if (!imtools_windows_command(line, sizeof line, argv))
    return false;
  SECURITY_ATTRIBUTES security = {sizeof security, NULL, TRUE};
  HANDLE in = windows_input(input, &security);
  if (in == INVALID_HANDLE_VALUE)
    return false;
  HANDLE quiet =
      CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, NULL);
  HANDLE read_end = NULL, write_end = NULL;
  bool ok = false;
  PROCESS_INFORMATION child;
  if (quiet != INVALID_HANDLE_VALUE && CreatePipe(&read_end, &write_end, &security, 0) &&
      SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0) &&
      imtools_windows_spawn(argv[0], line, in, write_end, quiet, &child)) {
    CloseHandle(child.hThread);
    CloseHandle(write_end);
    write_end = NULL;
    CloseHandle(in);
    in = INVALID_HANDLE_VALUE;
    ULONGLONG start = GetTickCount64();
    uint8_t buffer[CHUNK];
    while (GetTickCount64() - start < (ULONGLONG)timeout) {
      DWORD available = 0;
      if (!PeekNamedPipe(read_end, NULL, 0, NULL, &available, NULL) && GetLastError() != ERROR_BROKEN_PIPE)
        break;
      if (available) {
        DWORD n;
        if (!ReadFile(read_end, buffer, available < sizeof buffer ? available : sizeof buffer, &n, NULL) || !n ||
            !append(out, buffer, n))
          break;
        continue;
      }
      DWORD status = WaitForSingleObject(child.hProcess, 10);
      if (status == WAIT_TIMEOUT)
        continue;
      if (status == WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess, &status) && status == 0) {
        if (PeekNamedPipe(read_end, NULL, 0, NULL, &available, NULL) && available)
          continue;
        ok = out->size != 0;
      }
      break;
    }
    if (!ok && TerminateProcess(child.hProcess, 1))
      WaitForSingleObject(child.hProcess, 1000);
    CloseHandle(child.hProcess);
  }
  if (read_end)
    CloseHandle(read_end);
  if (write_end)
    CloseHandle(write_end);
  if (quiet != INVALID_HANDLE_VALUE)
    CloseHandle(quiet);
  if (in != INVALID_HANDLE_VALUE)
    CloseHandle(in);
  return ok;
}
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>

extern char **environ;

static void close_fd(int *fd) {
  if (*fd >= 0)
    close(*fd);
  *fd = -1;
}

static bool make_pipe(int ends[2]) {
  int raw[2];
  if (pipe(raw))
    return false;
  for (int i = 0; i < 2; i++) {
    ends[i] = fcntl(raw[i], F_DUPFD_CLOEXEC, 3);
    close(raw[i]);
  }
  return ends[0] >= 0 && ends[1] >= 0;
}

static pid_t spawn_filter(char *argv[], const int in[2], const int out[2]) {
  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions))
    return -1;
  pid_t child = -1;
  if (!posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO) &&
      !posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO) &&
      !posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0)) {
    posix_spawnattr_t attr;
    if (!posix_spawnattr_init(&attr)) {
      if (posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) || posix_spawnattr_setpgroup(&attr, 0) ||
          posix_spawn(&child, argv[0], &actions, &attr, argv, environ))
        child = -1;
      posix_spawnattr_destroy(&attr);
    }
  }
  posix_spawn_file_actions_destroy(&actions);
  return child;
}

static int64_t milliseconds(void) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now))
    return -1;
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static bool run_filter(char *argv[], const FilterInput input[2], FilterOutput *out, int timeout, bool manage_signals) {
  int in[2] = {-1, -1}, stdout_pipe[2] = {-1, -1};
  struct sigaction original_pipe, original_child, ignore = {.sa_handler = SIG_IGN}, waitable = {.sa_handler = SIG_DFL};
  sigemptyset(&ignore.sa_mask);
  sigemptyset(&waitable.sa_mask);
  bool reset_pipe = false, reset_child = false, ok = false;
  pid_t child = -1;
  int64_t start = milliseconds();
  if (start < 0 || !make_pipe(in) || !make_pipe(stdout_pipe) || fcntl(in[1], F_SETFL, O_NONBLOCK) < 0 ||
      fcntl(stdout_pipe[0], F_SETFL, O_NONBLOCK) < 0 ||
      (manage_signals && sigaction(SIGCHLD, &waitable, &original_child)))
    goto done;
  reset_child = manage_signals;
  child = spawn_filter(argv, in, stdout_pipe);
  if (child < 0 || (manage_signals && input[0].size && sigaction(SIGPIPE, &ignore, &original_pipe)))
    goto done;
  reset_pipe = manage_signals && input[0].size;
  close_fd(&in[0]);
  close_fd(&stdout_pipe[1]);
  size_t sent = 0;
  int part = input[0].size ? 0 : 2;
  uint8_t buffer[CHUNK];
  for (;;) {
    int64_t now = milliseconds();
    if (now < 0 || now - start >= timeout)
      break;
    int left = timeout - (int)(now - start);
    if (part == 2)
      close_fd(&in[1]);
    if (stdout_pipe[0] < 0 && in[1] < 0) {
      int status;
      pid_t got = waitpid(child, &status, WNOHANG);
      if (got == child) {
        child = -1;
        ok = WIFEXITED(status) && WEXITSTATUS(status) == 0 && out->size;
        break;
      }
      if (got < 0 && errno != EINTR) {
        child = -1;
        break;
      }
      poll(NULL, 0, left < 5 ? left : 5);
      continue;
    }
    struct pollfd fds[] = {{in[1], POLLOUT, 0}, {stdout_pipe[0], POLLIN, 0}};
    if (poll(fds, 2, left) < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (fds[1].revents) {
      ssize_t n = read(stdout_pipe[0], buffer, sizeof buffer);
      if (n > 0 && !append(out, buffer, (size_t)n))
        break;
      if (!n)
        close_fd(&stdout_pipe[0]);
      if (n < 0 && errno != EINTR && errno != EAGAIN)
        break;
    }
    if (fds[0].revents) {
      size_t todo = input[part].size - sent;
      ssize_t n = write(in[1], (const uint8_t *)input[part].data + sent, todo < CHUNK ? todo : CHUNK);
      if (n > 0 && (sent += (size_t)n) == input[part].size) {
        sent = 0;
        part++;
      }
      if (n < 0 && errno != EINTR && errno != EAGAIN)
        break;
    }
  }
done:
  close_fd(&in[0]);
  close_fd(&in[1]);
  close_fd(&stdout_pipe[0]);
  close_fd(&stdout_pipe[1]);
  if (child > 0) {
    kill(-child, SIGKILL);
    kill(child, SIGKILL);
    while (waitpid(child, NULL, 0) < 0 && errno == EINTR) {
    }
  }
  if (reset_pipe)
    sigaction(SIGPIPE, &original_pipe, NULL);
  if (reset_child)
    sigaction(SIGCHLD, &original_child, NULL);
  return ok;
}
#endif

static bool imtools_filter(FilterInput input[2], char *argv[], uint8_t **bytes, size_t *size, size_t limit, int timeout,
                           bool manage_signals) {
  *bytes = NULL;
  *size = 0;
  char exe[4096];
  imtools_find_tool(exe, sizeof exe, argv[0]);
  if (!*exe)
    return false;
  argv[0] = exe;
  FilterOutput out = {.limit = limit};
  if (!run_filter(argv, input, &out, timeout, manage_signals)) {
    free(out.bytes);
    return false;
  }
  *bytes = out.bytes;
  *size = out.size;
  return true;
}
#endif
