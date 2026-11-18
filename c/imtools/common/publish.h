#ifndef IMTOOLS_PUBLISH_H
#define IMTOOLS_PUBLISH_H

#include <errno.h>
#include <stdbool.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

// Publish a new name atomically and leave any remaining temporary link for the caller to remove.
static inline bool imtools_publish_new(const char *temp, const char *dest) {
#ifdef _WIN32
  if (MoveFileA(temp, dest))
    return true;
  DWORD error = GetLastError();
  errno = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS ? EEXIST : EIO;
  return false;
#else
#if defined(__APPLE__) || (defined(__linux__) && defined(SYS_renameat2))
#ifdef __APPLE__
  int renamed = renamex_np(temp, dest, RENAME_EXCL);
#else
  int renamed = syscall(SYS_renameat2, AT_FDCWD, temp, AT_FDCWD, dest, RENAME_NOREPLACE);
#endif
  if (!renamed || (errno != ENOSYS && errno != ENOTSUP && errno != EINVAL))
    return !renamed;
#endif
  return link(temp, dest) == 0;
#endif
}

#endif
