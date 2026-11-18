#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#endif
#include "im.h"
#include "../../../common/terminal.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

typedef struct {
  char **path;
  int count, capacity;
  unsigned checked, readable;
} file_list;

static char *join_path(const char *dir, const char *name) {
  size_t d = strlen(dir), n = strlen(name);
  if (d > SIZE_MAX - n - 2)
    return NULL;
  char *out = malloc(d + n + 2);
  if (out) {
    memcpy(out, dir, d);
    if (d && !im_path_separator(dir[d - 1]))
      out[d++] = '/';
    memcpy(out + d, name, n + 1);
  }
  return out;
}

enum entry_kind { EXPLICIT, REGULAR, CHECK_TYPE };

static int add_file(file_list *list, const char *dir, const char *name, enum entry_kind kind) {
  if (kind != EXPLICIT) {
    int fmt = fmt_from_ext(name);
    if (name[0] == '.' || fmt < 0)
      return 0;
    unsigned bit = BIT(fmt);
    if (!(list->checked & bit)) {
      list->checked |= bit;
      if (im_can_read(fmt))
        list->readable |= bit;
    }
    if (!(list->readable & bit))
      return 0;
  }
  char *path = join_path(dir, name);
  if (!path)
    return -1;
  struct stat st;
  if (kind == CHECK_TYPE && (stat(path, &st) || !S_ISREG(st.st_mode))) {
    free(path);
    return 0;
  }
  if (list->count == list->capacity) {
    int cap = list->capacity > INT_MAX / 2 ? INT_MAX : list->capacity ? list->capacity * 2 : 32;
    char **p = NULL;
    if (cap > list->count && (size_t)cap <= SIZE_MAX / sizeof *p)
      p = realloc(list->path, (size_t)cap * sizeof *p);
    if (!p) {
      free(path);
      return -1;
    }
    list->path = p, list->capacity = cap;
  }
  list->path[list->count++] = path;
  return 0;
}

static int by_name(const void *a, const void *b) {
  const char *x = im_basename(*(char *const *)a), *y = im_basename(*(char *const *)b);
  while (*x && *y) {
    if (*x >= '0' && *x <= '9' && *y >= '0' && *y <= '9') {
      size_t xn = strspn(x, "0123456789"), yn = strspn(y, "0123456789");
      size_t xz = strspn(x, "0"), yz = strspn(y, "0");
      if (xn - xz != yn - yz)
        return xn - xz < yn - yz ? -1 : 1;
      int cmp = memcmp(x + xz, y + yz, xn - xz);
      if (cmp || xn != yn)
        return cmp ? cmp : xn < yn ? -1 : 1;
      x += xn;
      y += yn;
    } else if (*x == *y) {
      x++;
      y++;
    } else
      break;
  }
  return (unsigned char)*x - (unsigned char)*y;
}

static int add_directory(file_list *list, const char *dir, const char *selected) {
  int first = list->count, err = 0;
#ifdef _WIN32
  char *pattern = join_path(dir, "*");
  if (!pattern)
    return -1;
  int count = MultiByteToWideChar(CP_ACP, 0, pattern, -1, NULL, 0);
  wchar_t *wide = count > 0 ? malloc((size_t)count * sizeof *wide) : NULL;
  if (!wide) {
    free(pattern);
    return -1;
  }
  MultiByteToWideChar(CP_ACP, 0, pattern, -1, wide, count);
  WIN32_FIND_DATAW data;
  HANDLE h = FindFirstFileW(wide, &data);
  DWORD open_error = GetLastError();
  free(wide);
  free(pattern);
  if (h == INVALID_HANDLE_VALUE) {
    err = open_error != ERROR_FILE_NOT_FOUND;
  } else {
    do {
      if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        continue;
      char name[4 * MAX_PATH];
      BOOL lossy = FALSE;
      if (!WideCharToMultiByte(CP_ACP, 0, data.cFileName, -1, name, sizeof name, NULL,
                               GetACP() == CP_UTF8 ? NULL : &lossy) ||
          lossy)
        continue;
      if (selected && !strcmp(selected, name))
        err = add_file(list, dir, name, EXPLICIT);
      else if (!(data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
        err = add_file(list, dir, name, data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ? CHECK_TYPE : REGULAR);
    } while (!err && FindNextFileW(h, &data));
    if (!err)
      err = GetLastError() != ERROR_NO_MORE_FILES;
    FindClose(h);
  }
#else
  DIR *d = opendir(dir);
  if (!d)
    err = 1;
  else {
    while (!err) {
      errno = 0;
      struct dirent *e = readdir(d);
      if (!e) {
        err = errno != 0;
        break;
      }
      enum entry_kind kind = CHECK_TYPE;
#ifdef DT_REG
      if (e->d_type == DT_REG)
        kind = REGULAR;
      else if (e->d_type != DT_LNK && e->d_type != DT_UNKNOWN)
        continue;
#endif
      err = add_file(list, dir, e->d_name, selected && !strcmp(selected, e->d_name) ? EXPLICIT : kind);
    }
    closedir(d);
  }
#endif
  if (err || first == list->count) {
    if (!selected) {
      fputs(err ? "im: cannot read directory: " : "im: no supported images in ", stderr);
      im_terminal_path(stderr, dir);
      fputc('\n', stderr);
    }
    return err ? -1 : 0;
  }
  qsort(list->path + first, (size_t)(list->count - first), sizeof *list->path, by_name);
  return 0;
}

static int add_siblings(file_list *list, const char *path) {
  const char *base = im_basename(path);
  size_t dirlen = (size_t)(base - path);
  char *dir = dirlen ? malloc(dirlen + 1) : NULL;
  if (dirlen && !dir)
    return -1;
  if (dir)
    memcpy(dir, path, dirlen), dir[dirlen] = 0;
  int read = add_directory(list, dir ? dir : ".", base);
  free(dir);
  if (!read) {
    for (int i = 0; i < list->count; i++)
      if (!strcmp(im_basename(list->path[i]), base))
        return i;
#ifndef _WIN32
    // A case-insensitive or normalization-insensitive volume may report another spelling.
    struct stat wanted, entry;
    if (!stat(path, &wanted))
      for (int i = 0; i < list->count; i++)
        if (!stat(list->path[i], &entry) && wanted.st_dev == entry.st_dev && wanted.st_ino == entry.st_ino)
          return i;
#else
    for (int i = 0; i < list->count; i++)
      if (!_stricmp(im_basename(list->path[i]), base))
        return i;
#endif
  }
  while (list->count)
    free(list->path[--list->count]);
  return -1;
}

int view_paths(char **paths, int n, int terminal, int siblings) {
  file_list list = {0};
  int failed = 0, first = -1;
  for (int i = 0; i < n && !failed; i++) {
    struct stat st;
    int exists = strcmp(paths[i], "-") && !stat(paths[i], &st);
    if (exists && S_ISDIR(st.st_mode))
      failed = add_directory(&list, paths[i], NULL);
    else if (siblings && n == 1 && exists && S_ISREG(st.st_mode) && (first = add_siblings(&list, paths[i])) >= 0)
      break;
    else if (add_file(&list, "", paths[i], EXPLICIT)) {
      fputs("im: cannot allocate file list\n", stderr);
      failed = 1;
    }
  }
  int status = failed || !list.count ? 1 : view(list.path, list.count, terminal, first);
  for (int i = 0; i < list.count; i++)
    free(list.path[i]);
  free(list.path);
  return status;
}
