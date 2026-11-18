#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif
#include "capture.h"
#include "view.h"
#include "job.h"
#include "../edit.h"
#include "../../../common/sibling.h"
#ifdef _WIN32
#include <io.h>
#include "../../../common/windows_argv.h"
#else
#include <fcntl.h>
#include <spawn.h>
#include "../../../common/process.h"
extern char **environ;
#endif

struct capture {
  int command, ok;
  uint32_t color;
  char message[160];
};

static ViewTask *pending;

static int run_picker(char **args, FILE *output) {
#ifdef _WIN32
  char line[8192];
  SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
  HANDLE input = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
  HANDLE reply = NULL;
  PROCESS_INFORMATION pi;
  DWORD code = 1;
  if (input != INVALID_HANDLE_VALUE &&
      DuplicateHandle(GetCurrentProcess(), (HANDLE)_get_osfhandle(_fileno(output)), GetCurrentProcess(), &reply, 0,
                      TRUE, DUPLICATE_SAME_ACCESS) &&
      imtools_windows_command(line, sizeof line, args) &&
      imtools_windows_spawn(args[0], line, input, reply, reply, &pi)) {
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
  if (reply)
    CloseHandle(reply);
  if (input != INVALID_HANDLE_VALUE)
    CloseHandle(input);
  return code == 0;
#else
  int fd = fcntl(fileno(output), F_DUPFD_CLOEXEC, 3);
  if (fd < 0)
    return 0;
  posix_spawn_file_actions_t actions;
  if (posix_spawn_file_actions_init(&actions)) {
    close(fd);
    return 0;
  }
  pid_t child;
  int err = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0) ||
            posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO) ||
            posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO) ||
            posix_spawn(&child, args[0], &actions, NULL, args, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(fd);
  return !err && imtools_wait_status(child) == 0;
#endif
}

static void capture_work(void *argument) {
  struct capture *request = argument;
  char exe[8192];
  imtools_find_tool(exe, sizeof exe, "pst");
  if (!*exe) {
    snprintf(request->message, sizeof request->message, "Install pst beside im to capture the screen");
    return;
  }
  int color = request->command == K_CAPTURE_COLOR;
  char *args[] = {exe,
                  color                                  ? "-p"
                  : request->command == K_CAPTURE_REGION ? "@"
                                                         : ":",
                  color ? "--no-copy" : "im", NULL};
  FILE *out = tmpfile();
  if (!out) {
    snprintf(request->message, sizeof request->message, "Could not start screen capture");
    return;
  }
  int ok = run_picker(args, out);
  rewind(out);
  char line[256];
  while (fgets(line, sizeof line, out)) {
    line[strcspn(line, "\r\n")] = 0;
    if (color && ok)
      line[strcspn(line, " \t")] = 0;
    if (color && ok && line[0] == '#' && strlen(line) == 7 && !im_edit_color(line, &request->color))
      request->ok = 1;
    else if (!ok && !strncmp(line, "pst: ", 5))
      snprintf(request->message, sizeof request->message, "%.150s", line + 5);
  }
  fclose(out);
  if (!color)
    request->ok = ok;
}

int view_capture_start(int command, char *status, size_t size) {
  if (pending) {
    snprintf(status, size, "Screen capture is already open");
    return 1;
  }
  struct capture *request = calloc(1, sizeof *request);
  if (request) {
    request->command = command;
    pending = view_task_start(request, capture_work, free);
  }
  if (!pending) {
    free(request);
    snprintf(status, size, "Could not start screen capture");
  } else
    *status = 0;
  return 1;
}

int view_capture_pending(void) { return pending != NULL; }

int view_capture_changed(char *status, size_t size) {
  struct capture *request = view_task_take(&pending);
  if (!request)
    return 0;
  if (request->ok && request->command == K_CAPTURE_COLOR) {
    view_set_brush_color(request->color);
    if (view_tool() != VIEW_TOOL_BRUSH)
      view_key('d');
    snprintf(status, size, "Brush color #%06X", (unsigned)(request->color >> 8));
  } else
    snprintf(status, size, "%s",
             *request->message ? request->message
             : request->ok     ? "Screenshot opened in a new window"
                               : "Screen capture canceled");
  free(request);
  return 1;
}

void view_capture_close(void) { view_task_discard(&pending); }
