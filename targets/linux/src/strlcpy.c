/* Fallback strlcpy/strlcat, built only when the C library lacks them. */
#include <string.h>

size_t strlcpy(char *dst, const char *src, size_t size)
{
  size_t len = strlen(src);
  if (size > 0) {
    size_t n = len < size - 1 ? len : size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
  }
  return len;
}

size_t strlcat(char *dst, const char *src, size_t size)
{
  size_t dst_len = strnlen(dst, size);
  if (dst_len == size) {
    return size + strlen(src);
  }
  return dst_len + strlcpy(dst + dst_len, src, size - dst_len);
}
