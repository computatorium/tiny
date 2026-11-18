#ifndef IMTOOLS_SETTINGS_WRITE_H
#define IMTOOLS_SETTINGS_WRITE_H
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#define _DEFAULT_SOURCE
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#endif
#include <stdbool.h>
#include "config.h"
#ifdef _WIN32
#include <windows.h>
#else
#include "publish.h"
#include <limits.h>
#include <sys/file.h>
#endif

static const char settings_write_error[] = "Cannot save imtools settings";
static const char settings_link_error[] = "Cannot update this settings link. Set IMTOOLS_CONFIG to its target.";
static const char settings_binary_error[] = "Settings file contains binary or UTF-16 data";

static const char *settings_separator(const char *path) {
  const char *slash = strrchr(path, '/');
#ifdef _WIN32
  const char *back = strrchr(path, '\\');
  if (back && (!slash || back > slash))
    slash = back;
#endif
  return slash;
}

static bool settings_make_dir(char *path) {
#ifdef _WIN32
  wchar_t wide[4096];
  if (!imtools_wide_path(path, wide))
    return false;
  if (CreateDirectoryW(wide, NULL))
    return true;
  DWORD error = GetLastError();
  if (error == ERROR_ALREADY_EXISTS) {
    DWORD attr = GetFileAttributesW(wide);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
  }
  if (error != ERROR_PATH_NOT_FOUND)
    return false;
#else
  struct stat st;
  if (!mkdir(path, 0755))
    return true;
  if (errno == EEXIST)
    return !stat(path, &st) && S_ISDIR(st.st_mode);
  if (errno != ENOENT)
    return false;
#endif
  const char *slash = settings_separator(path);
  if (!slash || slash == path)
    return false;
#ifdef _WIN32
  if (slash == path + 2 && path[1] == ':')
    return false;
#endif
  char *cut = path + (slash - path);
  char separator = *cut;
  *cut = 0;
  bool ready = settings_make_dir(path);
  *cut = separator;
  if (!ready)
    return false;
#ifdef _WIN32
  DWORD attr = CreateDirectoryW(wide, NULL) ? FILE_ATTRIBUTE_DIRECTORY : GetFileAttributesW(wide);
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
  return !mkdir(path, 0755) || (errno == EEXIST && !stat(path, &st) && S_ISDIR(st.st_mode));
#endif
}

static inline bool imtools_make_dirs(const char *path) {
  char dir[4096];
  size_t n = strlen(path);
  if (!n || n >= sizeof dir)
    return false;
  strcpy(dir, path);
  return settings_make_dir(dir);
}

static const char *settings_copy(FILE *in, FILE *out, const char *key, const char *value) {
  char *line = NULL;
  size_t capacity = 0, n, key_len = key ? strlen(key) : 0;
  bool newline = true, first = true, written = false;
  const char *ending = NULL, *error = NULL;
  int result = 0;
  while (in && (result = imtools_config_line(in, &line, &capacity, &n)) > 0) {
    if (first && n >= 2 && (!memcmp(line, "\xff\xfe", 2) || !memcmp(line, "\xfe\xff", 2))) {
      error = settings_binary_error;
      break;
    }
    if (!ending && line[n - 1] == '\n')
      ending = n > 1 && line[n - 2] == '\r' ? "\r\n" : "\n";
    const char *begin = first ? imtools_config_skip_bom(line, n) : line;
    first = false;
    char *equal = strchr(begin, '=');
    bool matched = false;
    if (key && equal) {
      while (begin < equal && isspace((unsigned char)*begin))
        begin++;
      const char *end = equal;
      while (end > begin && isspace((unsigned char)end[-1]))
        end--;
      matched = (size_t)(end - begin) == key_len && !memcmp(begin, key, key_len);
      if (matched && !written) {
        char *suffix = line + n;
        while (suffix > equal + 1 && isspace((unsigned char)suffix[-1]))
          suffix--;
        const char *prefix = equal + 1;
        while (prefix < suffix && isspace((unsigned char)*prefix))
          prefix++;
        if (suffix == equal + 1) {
          while (*suffix == ' ' || *suffix == '\t')
            suffix++;
          prefix = suffix;
        }
        size_t prefix_len = (size_t)(prefix - line);
        if (fwrite(line, 1, prefix_len, out) != prefix_len || fputs(value, out) == EOF || fputs(suffix, out) == EOF) {
          error = settings_write_error;
          break;
        }
        written = true;
      }
    }
    if (!matched && fwrite(line, 1, n, out) != n) {
      error = settings_write_error;
      break;
    }
    newline = line[n - 1] == '\n';
  }
  free(line);
  if (error || result < 0)
    return error ? error : errno == EILSEQ ? settings_binary_error : settings_write_error;
  if (!ending)
    ending = "\n";
  return key && !written && fprintf(out, "%s%s=%s%s", newline ? "" : ending, key, value, ending) < 0
             ? settings_write_error
             : NULL;
}

// The directory remains the same lock target across atomic file replacements.
#ifdef _WIN32
typedef HANDLE settings_lock;
static settings_lock settings_lock_dir(const char *dir) {
  wchar_t wide[4096];
  if (!imtools_wide_path(dir, wide))
    return NULL;
  HANDLE handle = CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                              FILE_FLAG_BACKUP_SEMANTICS, NULL);
  if (handle == INVALID_HANDLE_VALUE)
    return NULL;
  BY_HANDLE_FILE_INFORMATION info;
  int ok = GetFileInformationByHandle(handle, &info);
  CloseHandle(handle);
  if (!ok)
    return NULL;
  char name[96];
  snprintf(name, sizeof name, "Global\\org.imtools.settings.%08lx.%08lx%08lx", (unsigned long)info.dwVolumeSerialNumber,
           (unsigned long)info.nFileIndexHigh, (unsigned long)info.nFileIndexLow);
  HANDLE lock = CreateMutexA(NULL, FALSE, name);
  if (lock) {
    DWORD wait = WaitForSingleObject(lock, INFINITE);
    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
      return lock;
    CloseHandle(lock);
  }
  return NULL;
}
static void settings_unlock_dir(settings_lock lock) {
  ReleaseMutex(lock);
  CloseHandle(lock);
}
#else
typedef int settings_lock;
static settings_lock settings_lock_dir(const char *dir) {
  int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0)
    while (flock(fd, LOCK_EX))
      if (errno != EINTR) {
        close(fd);
        return -1;
      }
  return fd;
}
static void settings_unlock_dir(settings_lock lock) { close(lock); }
#endif

static const char *settings_replace(const char *path, const char *source, const char *key, const char *value) {
#ifdef _WIN32
  wchar_t wide[4096], temp[4096 + 32];
  if (!imtools_wide_path(path, wide))
    return settings_write_error;
  DWORD attr = GetFileAttributesW(wide);
  if (key && attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT))
    return settings_link_error;
#else
  char temp[4096 + 16];
  struct stat st;
  bool exists = lstat(path, &st) == 0;
  if (exists && S_ISLNK(st.st_mode))
    return settings_link_error;
  if ((exists && !S_ISREG(st.st_mode)) || (!exists && errno != ENOENT))
    return settings_write_error;
#endif
  FILE *in = imtools_config_open(source);
  if (!in && errno != ENOENT)
    return settings_write_error;
  if (!key && in && !strcmp(source, path)) {
    fclose(in);
    return NULL;
  }
  FILE *out = NULL;
  bool created = false;
#ifdef _WIN32
  for (unsigned i = 0; i < 64; i++) {
    swprintf(temp, sizeof temp / sizeof *temp, L"%ls.tmp-%08lx-%08lx", wide, GetCurrentProcessId(), GetTickCount() + i);
    HANDLE handle = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE) {
      if (GetLastError() == ERROR_FILE_EXISTS)
        continue;
      break;
    }
    created = true;
    int fd = _open_osfhandle((intptr_t)handle, _O_WRONLY | _O_BINARY);
    if (fd < 0)
      CloseHandle(handle);
    else if (!(out = _fdopen(fd, "wb")))
      _close(fd);
    break;
  }
#else
  if (!exists && in)
    exists = fstat(fileno(in), &st) == 0;
  int n = snprintf(temp, sizeof temp, "%s.tmpXXXXXX", path);
  if (n > 0 && (size_t)n < sizeof temp) {
    int fd = mkstemp(temp);
    if ((created = fd >= 0) && !(out = fdopen(fd, "wb")))
      close(fd);
  }
#endif
  const char *error = out ? settings_copy(in, out, key, value) : settings_write_error;
  if (in)
    fclose(in);
  if (out) {
#ifndef _WIN32
    if (!error && (fflush(out) || (exists && fchmod(fileno(out), st.st_mode & 0777)) || fsync(fileno(out))))
      error = settings_write_error;
#endif
    if (fclose(out))
      error = settings_write_error;
  }
  if (!error) {
#ifdef _WIN32
    if (!MoveFileExW(temp, wide, (key ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) {
      DWORD reason = GetLastError();
      FILE *existing =
          !key && (reason == ERROR_ALREADY_EXISTS || reason == ERROR_FILE_EXISTS) ? imtools_config_open(path) : NULL;
      if (existing)
        fclose(existing);
      else
        error = settings_write_error;
    }
#else
    if (key) {
      if (rename(temp, path))
        error = settings_write_error;
    } else if (!imtools_publish_new(temp, path) && (errno != EEXIST || stat(path, &st) || !S_ISREG(st.st_mode)))
      error = settings_write_error;
#endif
  }
  if (created && (error || !key)) {
#ifdef _WIN32
    DeleteFileW(temp);
#else
    remove(temp);
#endif
  }
  return error;
}

static inline const char *
imtools_update_setting(const char *path, const char *key, const char *value,
                       const char *(*check)(const char *, const char **, const char **, void *), void *context) {
#ifndef _WIN32
  char resolved[PATH_MAX];
  struct stat st;
  if (!lstat(path, &st) && S_ISLNK(st.st_mode)) {
    if (!realpath(path, resolved))
      return settings_link_error;
    path = resolved;
  }
#endif
  const char *slash = settings_separator(path);
  char parent[4096] = ".";
  if (slash) {
    size_t n = (size_t)(slash - path);
#ifdef _WIN32
    if (n == 2 && path[1] == ':')
      n++;
#endif
    if (!n)
      n = 1;
    if (n >= sizeof parent)
      return settings_write_error;
    memcpy(parent, path, n);
    parent[n] = 0;
  }
  if (!imtools_make_dirs(parent))
    return settings_write_error;
  settings_lock lock = settings_lock_dir(parent);
#ifdef _WIN32
  if (!lock)
#else
  if (lock < 0)
#endif
    return settings_write_error;
  char legacy[4096];
  const char *source = imtools_config_input(path, legacy);
  const char *error = check ? check(source, &key, &value, context) : NULL;
  if (!error)
    error = settings_replace(path, source, key, value);
  settings_unlock_dir(lock);
  return error;
}

static inline const char *imtools_save_setting(const char *path, const char *key, const char *value) {
  return imtools_update_setting(path, key, value, NULL, NULL);
}

static inline const char *imtools_save_preference(const char *key, const char *value) {
  char path[4096];
  return imtools_config_path(path, sizeof path) ? imtools_save_setting(path, key, value)
                                                : "Cannot locate the settings file";
}

static inline int imtools_init_config(void) {
  const char *error = imtools_save_preference(NULL, NULL);
  if (error) {
    fprintf(stderr, "im: %s\n", error);
    return 1;
  }
  return imtools_print_config_path();
}

#endif
