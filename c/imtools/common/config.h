#ifndef IMTOOLS_CONFIG_H
#define IMTOOLS_CONFIG_H
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <wchar.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef _WIN32
static inline int imtools_wide_path(const char *path, wchar_t wide[4096]) {
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, 4096))
    return 1;
  errno = EINVAL;
  return 0;
}

static inline int imtools_config_overridden(void) {
  const wchar_t *value = _wgetenv(L"IMTOOLS_CONFIG");
  return value && *value;
}
#else
static inline int imtools_config_overridden(void) {
  const char *value = getenv("IMTOOLS_CONFIG");
  return value && *value;
}
#endif

static inline int imtools_default_config_path(char *path, size_t cap, const char *legacy_name) {
#ifdef _WIN32
  const wchar_t *directory = _wgetenv(L"APPDATA");
  char base[4096];
  if (!directory || !*directory ||
      !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, directory, -1, base, sizeof base, NULL, NULL))
    return 0;
  int len = snprintf(path, cap, "%s\\%s", base, legacy_name ? legacy_name : "imtools\\config");
#else
  const char *base = getenv("XDG_CONFIG_HOME"), *subdir = "";
  if (!base || *base != '/') {
    base = getenv("HOME");
    if (!base || !*base)
      return 0;
#ifdef __APPLE__
    subdir = legacy_name ? "/.config" : "/Library/Application Support";
#else
    subdir = "/.config";
#endif
  }
  int len = snprintf(path, cap, "%s%s/%s", base, subdir, legacy_name ? legacy_name : "imtools/config");
#endif
  return len > 0 && (size_t)len < cap;
}

static inline int imtools_config_path(char *path, size_t cap) {
  if (!imtools_config_overridden())
    return imtools_default_config_path(path, cap, NULL);
#ifdef _WIN32
  return cap <= INT_MAX && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, _wgetenv(L"IMTOOLS_CONFIG"), -1, path,
                                               (int)cap, NULL, NULL) > 0;
#else
  int len = snprintf(path, cap, "%s", getenv("IMTOOLS_CONFIG"));
  return len > 0 && (size_t)len < cap;
#endif
}

static inline const char *imtools_config_input(const char *path, char legacy[4096]) {
  if (imtools_config_overridden())
    return path;
#ifdef _WIN32
  wchar_t wide[4096];
  if (!imtools_wide_path(path, wide) || GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES)
    return path;
  DWORD error = GetLastError();
  if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
    return path;
#else
  struct stat st;
  if (!lstat(path, &st) || errno != ENOENT)
    return path;
#endif
  // A missing grouped file can inherit the previous shared configuration.
  char current[4096];
  if (imtools_default_config_path(current, sizeof current, NULL) && !strcmp(current, path) &&
      imtools_default_config_path(legacy, 4096, "imtools.conf"))
    return legacy;
  return path;
}

static inline int imtools_print_config_path(void) {
  char path[4096];
  if (!imtools_config_path(path, sizeof path)) {
    fputs("Cannot determine the imtools configuration path\n", stderr);
    return 1;
  }
#ifdef _WIN32
  HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD mode, written;
  if (GetConsoleMode(output, &mode)) {
    wchar_t wide[4096];
    return !imtools_wide_path(path, wide) || !WriteConsoleW(output, wide, (DWORD)wcslen(wide), &written, NULL) ||
           !WriteConsoleW(output, L"\r\n", 2, &written, NULL);
  }
#endif
  return puts(path) == EOF;
}

static inline char *imtools_trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  char *end = s + strlen(s);
  while (end > s && isspace((unsigned char)end[-1]))
    end--;
  *end = 0;
  return s;
}

static inline char *imtools_config_skip_bom(char *line, size_t length) {
  return length >= 3 && !memcmp(line, "\xef\xbb\xbf", 3) ? line + 3 : line;
}

static inline int imtools_config_int(const char *s, int min, int max, int fallback) {
  char *end;
  errno = 0;
  long n = strtol(s, &end, 10);
  return end != s && !*end && !errno && n >= min && n <= max ? (int)n : fallback;
}

typedef void (*imtools_setting)(const char *key, const char *value, void *context);

static inline FILE *imtools_config_open(const char *path) {
#ifdef _WIN32
  wchar_t wide[4096];
  if (!imtools_wide_path(path, wide))
    return NULL;
  HANDLE handle = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  if (handle == INVALID_HANDLE_VALUE) {
    DWORD error = GetLastError();
    errno = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
    return NULL;
  }
  if (GetFileType(handle) != FILE_TYPE_DISK) {
    CloseHandle(handle);
    errno = EINVAL;
    return NULL;
  }
  int fd = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY);
  if (fd < 0) {
    CloseHandle(handle);
    return NULL;
  }
  FILE *file = _fdopen(fd, "rb");
  if (!file)
    _close(fd);
  return file;
#else
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return NULL;
  struct stat st;
  FILE *file = NULL;
  if (!fstat(fd, &st) && S_ISREG(st.st_mode))
    file = fdopen(fd, "rb");
  if (!file) {
    close(fd);
    errno = EINVAL;
  }
  return file;
#endif
}

static inline int imtools_config_line(FILE *file, char **line, size_t *capacity, size_t *length) {
  *length = 0;
  int ch;
  while ((ch = getc(file)) != EOF) {
    if (!ch) {
      errno = EILSEQ;
      return -1;
    }
    if (*length + 1 >= *capacity) {
      size_t next = *capacity ? *capacity * 2 : 256;
      char *buffer = next > *capacity ? realloc(*line, next) : NULL;
      if (!buffer) {
        errno = ENOMEM;
        return -1;
      }
      *line = buffer;
      *capacity = next;
    }
    (*line)[(*length)++] = (char)ch;
    if (ch == '\n')
      break;
  }
  if (ferror(file))
    return -1;
  if (*length)
    (*line)[*length] = 0;
  return *length != 0;
}

static inline int imtools_config_read(const char *path, imtools_setting set, void *context) {
  FILE *f = imtools_config_open(path);
  if (!f)
    return errno == ENOENT;
  char *line = NULL;
  size_t capacity = 0, length;
  int first = 1, result;
  while ((result = imtools_config_line(f, &line, &capacity, &length)) > 0) {
    char *start = first ? imtools_config_skip_bom(line, length) : line;
    first = 0;
    char *equal = strchr(start, '=');
    if (equal) {
      *equal = 0;
      char *key = imtools_trim(start);
      if (*key && *key != '#')
        set(key, imtools_trim(equal + 1), context);
    }
  }
  free(line);
  fclose(f);
  return result == 0;
}

static inline void imtools_config_load(imtools_setting set, void *context) {
  char path[4096], legacy[4096];
  if (imtools_config_path(path, sizeof path))
    imtools_config_read(imtools_config_input(path, legacy), set, context);
}
#endif
