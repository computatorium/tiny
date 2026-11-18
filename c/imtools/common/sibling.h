#ifndef IMTOOLS_SIBLING_H
#define IMTOOLS_SIBLING_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

static inline bool imtools_executable(const char *path) {
#ifdef _WIN32
  DWORD attr = GetFileAttributesA(path);
  return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
#else
  struct stat st;
  return !access(path, X_OK) && !stat(path, &st) && S_ISREG(st.st_mode);
#endif
}

static inline bool imtools_sibling(char *out, size_t cap, const char *name) {
  char exe[4096];
#ifdef _WIN32
  DWORD k = GetModuleFileNameA(NULL, exe, sizeof exe);
  if (!k || k >= sizeof exe)
    return false;
  const char *slash = strrchr(exe, '\\'), *ext = ".exe";
  const char *source_layout = "..\\%s\\%s%s";
#else
#ifdef __APPLE__
  char raw[sizeof exe];
  uint32_t size = sizeof raw;
  if (_NSGetExecutablePath(raw, &size) || !realpath(raw, exe))
    return false;
#else
  ssize_t k = readlink("/proc/self/exe", exe, sizeof exe);
  if (k <= 0 || (size_t)k >= sizeof exe)
    return false;
  exe[k] = 0;
#endif
  const char *slash = strrchr(exe, '/'), *ext = "";
  const char *source_layout = "../%s/%s%s";
#endif
  if (!slash)
    return false;
  size_t dir = (size_t)(slash - exe) + 1;
  if (dir >= cap)
    return false;
  memcpy(out, exe, dir);
  int n = snprintf(out + dir, cap - dir, "%s%s", name, ext);
  if (n >= 0 && (size_t)n < cap - dir && imtools_executable(out))
    return true;
#ifdef __APPLE__
  static const char bundle_dir[] = ".app/Contents/MacOS/";
  if (dir >= sizeof bundle_dir - 1 && !memcmp(exe + dir - (sizeof bundle_dir - 1), bundle_dir, sizeof bundle_dir - 1)) {
    n = snprintf(out + dir, cap - dir, "../../../%s.app/Contents/MacOS/%s", name, name);
    if (n >= 0 && (size_t)n < cap - dir && imtools_executable(out))
      return true;
  }
#endif
  n = snprintf(out + dir, cap - dir, source_layout, name, name, ext);
  return n >= 0 && (size_t)n < cap - dir && imtools_executable(out);
}

static inline void imtools_find_tool(char *out, size_t cap, const char *name) {
  if (imtools_sibling(out, cap, name))
    return;
  const char *path = getenv("PATH");
#ifdef _WIN32
  // Explicit PATH keeps the current directory out of CreateProcess's search.
  DWORD k = path && *path ? SearchPathA(path, name, ".exe", (DWORD)cap, out, NULL) : 0;
  if (!k || k >= cap)
    *out = 0;
#else
  // Resolve PATH ourselves so ENOEXEC never falls back to a shell.
  if (!path)
    path = "/usr/bin:/bin";
  for (const char *p = path;;) {
    size_t len = strcspn(p, ":");
    if (len + strlen(name) + 3 <= cap) {
      if (len)
        snprintf(out, cap, "%.*s/%s", (int)len, p, name);
      else
        snprintf(out, cap, "./%s", name);
      if (imtools_executable(out))
        return;
    }
    if (!p[len])
      break;
    p += len + 1;
  }
  *out = 0;
#endif
}

static inline void imtools_find_im(char *out, size_t cap) { imtools_find_tool(out, cap, "im"); }

#endif
