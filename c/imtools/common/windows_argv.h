#ifndef IMTOOLS_WINDOWS_ARGV_H
#define IMTOOLS_WINDOWS_ARGV_H
#include <stdbool.h>
#include <stddef.h>

// Quote each argument for the Microsoft C runtime, doubling backslashes immediately before a quote.
static bool imtools_windows_command(char *out, size_t cap, char *const argv[]) {
  size_t at = 0;
#define APPEND(c)                                                                                                      \
  do {                                                                                                                 \
    if (at + 1 >= cap)                                                                                                 \
      return false;                                                                                                    \
    out[at++] = (c);                                                                                                   \
  } while (0)
  for (size_t i = 0; argv[i]; i++) {
    if (i)
      APPEND(' ');
    APPEND('"');
    const char *p = argv[i];
    for (;;) {
      size_t slashes = 0;
      while (*p == '\\')
        slashes++, p++;
      size_t count = (*p == '"' || !*p) ? 2 * slashes : slashes;
      while (count--)
        APPEND('\\');
      if (!*p)
        break;
      if (*p == '"')
        APPEND('\\');
      APPEND(*p++);
    }
    APPEND('"');
  }
  if (!cap)
    return false;
  out[at] = 0;
#undef APPEND
  return true;
}

#ifdef _WIN32
#include <windows.h>
#include <stdlib.h>
// Limit handle inheritance so concurrent captures cannot retain each other's pipes.
static bool imtools_windows_spawn(const char *exe, char *line, HANDLE input, HANDLE output, HANDLE error,
                                  PROCESS_INFORMATION *pi) {
  SIZE_T bytes = 0;
  InitializeProcThreadAttributeList(NULL, 1, 0, &bytes);
  LPPROC_THREAD_ATTRIBUTE_LIST attrs = malloc(bytes);
  if (!attrs) {
    SetLastError(ERROR_NOT_ENOUGH_MEMORY);
    return false;
  }
  if (!InitializeProcThreadAttributeList(attrs, 1, 0, &bytes)) {
    free(attrs);
    return false;
  }
  HANDLE handles[] = {input, output, error};
  size_t count = error == output ? 2 : 3;
  STARTUPINFOEXA si = {.StartupInfo = {.cb = sizeof si,
                                       .dwFlags = STARTF_USESTDHANDLES,
                                       .hStdInput = input,
                                       .hStdOutput = output,
                                       .hStdError = error},
                       .lpAttributeList = attrs};
  bool ok = UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, count * sizeof *handles,
                                      NULL, NULL) &&
            CreateProcessA(exe, line, NULL, NULL, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, NULL, NULL,
                           &si.StartupInfo, pi);
  DWORD code = GetLastError();
  DeleteProcThreadAttributeList(attrs);
  free(attrs);
  SetLastError(code);
  return ok;
}
#endif
#endif
