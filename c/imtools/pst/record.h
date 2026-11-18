#ifndef PST_RECORD_H
#define PST_RECORD_H

#include "geometry.h"

typedef struct {
  const char *path;
  Box region, fallback_region;
  int display, fps;
  double duration;
  bool cursor;
  bool (*stopped)(void);
  void (*started)(void);
  bool (*grab)(Box region, Image *out);
} RecordOptions;

int pst_record_command(int argc, char **argv);
int pst_record_source(const char *source, RecordOptions *opts);
int pst_record_backend(const RecordOptions *opts);

#endif
