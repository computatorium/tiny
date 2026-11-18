#include <jxl/version.h>
#if JPEGXL_NUMERIC_VERSION < JPEGXL_COMPUTE_NUMERIC_VERSION(0, 9, 0)
static float JxlEncoderDistanceFromQuality(float q) {
  return q >= 100 ? 0 : q >= 30 ? .1f + (100 - q) * .09f : 53 / 3000.f * q * q - 23 / 20.f * q + 25;
}
#endif
