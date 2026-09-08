#include "async_cmd_core.h"
#include <string.h>

bool asyncParamCopy(char* dst, size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return false;
  dst[0] = '\0';
  if (!src) return true;

  size_t n = strlen(src);
  if (n >= dstSize) return false;

  memcpy(dst, src, n + 1);
  return true;
}
