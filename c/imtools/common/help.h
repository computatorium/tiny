#ifndef IMTOOLS_HELP_H
#define IMTOOLS_HELP_H

#include <stdio.h>
#include <string.h>

typedef struct {
  const char *name, *aliases, *body;
} help_topic;

static inline int help_flag(const char *s) { return !strcmp(s, "-h") || !strcmp(s, "--help"); }

static inline const help_topic *help_find(const help_topic *topics, size_t count, const char *name) {
  size_t len = strlen(name);
  for (size_t i = 0; i < count; i++) {
    if (!strcmp(topics[i].name, name))
      return &topics[i];
    for (const char *p = topics[i].aliases; p && *p;) {
      size_t n = strcspn(p, " ");
      if (n == len && !memcmp(p, name, n))
        return &topics[i];
      p += n + (p[n] != '\0');
    }
  }
  return NULL;
}

static inline void help_list(const help_topic *topics, size_t count) {
  for (size_t i = 0; i < count; i++)
    puts(topics[i].name);
}

#endif
