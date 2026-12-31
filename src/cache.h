#pragma once
#include "unit.h"
#ifdef __cplusplus
extern "C" {
#endif
int cache_total(void);
void cache_clear(void);
int cache_has(const char *url);
int cache_store(const char *url, const char *data, int len);
/* Fills out with the full cache file path (UTF-16) if present; returns 1. */
int cache_file(const char *url, wchar_t *out, int cap);
#ifdef __cplusplus
}
#endif
