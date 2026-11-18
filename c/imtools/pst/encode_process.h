#ifndef PST_ENCODE_PROCESS_H
#define PST_ENCODE_PROCESS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The caller owns the returned buffer and its size excludes the trailing terminator.
bool pst_im_encode(const char *ext, int quality, int w, int h, const uint8_t *rgb, uint8_t **bytes, size_t *size);
bool pst_im_formats(uint8_t **bytes, size_t *size);

#endif
