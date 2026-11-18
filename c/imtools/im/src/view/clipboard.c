#if defined(HAVE_X11) || defined(HAVE_WAYLAND)
#define _GNU_SOURCE
#include "view.h"
#include <stdio.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef HAVE_X11
#include "../../../common/x11_clipboard.h"
#endif
#ifdef HAVE_WAYLAND
#include "../../../common/wayland_clipboard.h"
#endif

typedef void (*clipboard_server)(int, const struct clipboard_payload *);

static clipboard_server server_for(const char *protocol) {
#ifdef HAVE_X11
  if (!strcmp(protocol, "x11"))
    return clipboard_x11_serve;
#endif
#ifdef HAVE_WAYLAND
  if (!strcmp(protocol, "wayland"))
    return clipboard_wl_serve;
#endif
  return NULL;
}

#ifdef __linux__
static int payload_file(void) {
#ifdef MFD_CLOEXEC
  int mem = memfd_create("im-clipboard", MFD_CLOEXEC);
  if (mem >= 0)
    return mem;
#endif
  FILE *file = tmpfile();
  if (!file)
    return -1;
  int fd = dup(fileno(file));
  fclose(file);
  return fd;
}

static int payload_stdin(const struct clipboard_payload *p) {
  int fd = payload_file();
  if (fd < 0)
    return -1;
  size_t pos = 0;
  while (pos < p->size) {
    size_t left = p->size - pos;
    ssize_t n = write(fd, p->data + pos, left < 1048576 ? left : 1048576);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    pos += (size_t)n;
  }
  int ok = pos == p->size && !lseek(fd, 0, SEEK_SET) && dup2(fd, STDIN_FILENO) >= 0;
  close(fd);
  return ok ? 0 : -1;
}
#endif

// On Linux, re-exec releases the inherited viewer memory while keeping the encoded PNG.
static void launch_owner(int ready, const struct clipboard_payload *payload) {
  const char *protocol = payload->types[0];
#ifdef __linux__
  if (!payload_stdin(payload) && dup2(ready, STDOUT_FILENO) >= 0) {
    fcntl(ready, F_SETFD, FD_CLOEXEC);
    execl("/proc/self/exe", "im", "--clipboard-owner", protocol, (char *)NULL);
    close(STDOUT_FILENO);
  }
#endif
  const char *types[] = {"image/png", NULL};
  struct clipboard_payload png = {payload->data, payload->size, types};
  clipboard_server serve = server_for(protocol);
  if (serve)
    serve(ready, &png);
}

int view_clipboard_owner_start(const uint8_t *data, size_t size, const char *protocol) {
  const char *transport[] = {protocol, NULL};
  struct clipboard_payload png = {data, size, transport};
  return server_for(protocol) && clipboard_start(launch_owner, &png);
}

int view_clipboard_owner_run(const char *protocol) {
  struct stat file, ready;
  clipboard_server serve = server_for(protocol);
  if (!serve || fstat(STDIN_FILENO, &file) || !S_ISREG(file.st_mode) || file.st_size < 8 ||
      (uintmax_t)file.st_size > SIZE_MAX || fstat(STDOUT_FILENO, &ready) || !S_ISFIFO(ready.st_mode))
    return 1;
  size_t size = (size_t)file.st_size;
  void *png = mmap(NULL, size, PROT_READ, MAP_PRIVATE, STDIN_FILENO, 0);
  if (png == MAP_FAILED)
    return 1;
  close(STDIN_FILENO);
  if (memcmp(png, "\211PNG\r\n\032\n", 8)) {
    munmap(png, size);
    return 1;
  }
  const char *types[] = {"image/png", NULL};
  struct clipboard_payload payload = {png, size, types};
  serve(STDOUT_FILENO, &payload);
  munmap(png, size);
  return 0;
}
#endif
