#ifndef IMTOOLS_CLIPBOARD_PROCESS_H
#define IMTOOLS_CLIPBOARD_PROCESS_H

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static int clipboard_retains(int fd, const int *retained, size_t count) {
  for (size_t i = 0; i < count; i++)
    if (retained[i] == fd)
      return 1;
  return 0;
}

static void clipboard_close_inherited(int keep, const int *retained, size_t count) {
  DIR *directory = opendir("/proc/self/fd");
  if (!directory)
    directory = opendir("/dev/fd");
  if (directory) {
    int listing = dirfd(directory);
    struct dirent *item;
    while ((item = readdir(directory))) {
      char *end;
      long fd = strtol(item->d_name, &end, 10);
      if (!*end && fd >= 3 && fd != listing && fd != keep && !clipboard_retains((int)fd, retained, count))
        close((int)fd);
    }
    closedir(directory);
  } else {
    long limit = sysconf(_SC_OPEN_MAX);
    for (int fd = 3; fd < (limit < 0 ? 1024 : limit); fd++)
      if (fd != keep && !clipboard_retains(fd, retained, count))
        close(fd);
  }
}

struct clipboard_payload {
  const unsigned char *data;
  size_t size;
  const char *const *types;
};

static void clipboard_started(int ready) {
  if (chdir("/"))
    _exit(1);
  char ok = 1;
  ssize_t n;
  do {
    n = write(ready, &ok, 1);
  } while (n < 0 && errno == EINTR);
  close(ready);
  alarm(0);
  if (n != 1)
    _exit(1);
}

static int clipboard_start_retaining(void (*serve)(int, const struct clipboard_payload *),
                                     const struct clipboard_payload *payload, const int *retained, size_t count) {
  int ack[2];
  if (pipe(ack))
    return 0;
  // Keep the handshake outside stdin/stdout/stderr even when the caller closed those.
  for (int i = 0; i < 2; i++)
    if (ack[i] < 3) {
      int fd = fcntl(ack[i], F_DUPFD, 3);
      if (fd < 0) {
        close(ack[0]);
        close(ack[1]);
        return 0;
      }
      close(ack[i]);
      ack[i] = fd;
    }
  pid_t worker = fork();
  if (worker == 0) {
    close(ack[0]);
    if (setsid() < 0)
      _exit(1);
    pid_t owner = fork();
    if (owner != 0)
      _exit(owner < 0);
    signal(SIGPIPE, SIG_IGN);
    // Stop an abandoned compositor handshake even when no protocol events arrive.
    signal(SIGALRM, SIG_DFL);
    sigset_t timeout;
    sigemptyset(&timeout);
    sigaddset(&timeout, SIGALRM);
    sigprocmask(SIG_UNBLOCK, &timeout, NULL);
    alarm(5);
    clipboard_close_inherited(ack[1], retained, count);
    int null = open("/dev/null", O_RDWR);
    if (null < 0)
      _exit(1);
    for (int fd = 0; fd < 3; fd++)
      if (null != fd && !clipboard_retains(fd, retained, count) && dup2(null, fd) < 0)
        _exit(1);
    if (null >= 3)
      close(null);
    serve(ack[1], payload);
    _exit(0);
  }
  close(ack[1]);
  char ok = 0;
  if (worker > 0) {
    while (waitpid(worker, NULL, 0) < 0 && errno == EINTR) {
    }
    struct pollfd fd = {ack[0], POLLIN, 0};
    int ready;
    do {
      ready = poll(&fd, 1, 5000);
    } while (ready < 0 && errno == EINTR);
    if (ready > 0)
      while (read(ack[0], &ok, 1) < 0 && errno == EINTR) {
      }
  }
  close(ack[0]);
  return ok == 1;
}

static inline int clipboard_start(void (*serve)(int, const struct clipboard_payload *),
                                  const struct clipboard_payload *payload) {
  return clipboard_start_retaining(serve, payload, NULL, 0);
}
#endif
