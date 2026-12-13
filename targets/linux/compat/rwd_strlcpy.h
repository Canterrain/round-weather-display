#pragma once
/* strlcpy/strlcat for C libraries without them (glibc before 2.38, e.g.
 * Raspberry Pi OS Bookworm). Force-included by CMake only when missing. */
#include <stddef.h>
size_t strlcpy(char *dst, const char *src, size_t size);
size_t strlcat(char *dst, const char *src, size_t size);
