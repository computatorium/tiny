#ifndef IMTOOLS_PROCESS_H
#define IMTOOLS_PROCESS_H
#ifndef _WIN32
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

static inline void imtools_waitable_children(void) {
  struct sigaction sa = {.sa_handler = SIG_DFL};
  sigemptyset(&sa.sa_mask);
  sigaction(SIGCHLD, &sa, NULL);
}

static inline int imtools_wait_status(pid_t child) {
  int status;
  pid_t got;
  do
    got = waitpid(child, &status, 0);
  while (got < 0 && errno == EINTR);
  return got == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif
#endif
