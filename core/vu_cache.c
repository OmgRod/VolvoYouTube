/* vu_cache.c - see vu_cache.h */
#include "vu_cache.h"
#include "vu_util.h"
#include <string.h>

int64_t vu_cache_total_bytes(const vu_cache_entry *entries, int count)
{
  int64_t t = 0;
  int i;
  for (i = 0; i < count; i++) if (entries[i].bytes > 0) t += entries[i].bytes;
  return t;
}

int vu_cache_plan_eviction(const vu_cache_entry *entries, int count, int64_t capacity_bytes,
                           int64_t needed_bytes, int *remove_idx, int max_remove)
{
  int chosen[256];
  int nchosen = 0, i;
  int64_t total;
  if (!entries || !remove_idx || capacity_bytes < 0 || needed_bytes < 0 || max_remove < 0) return 0;
  if (needed_bytes > capacity_bytes) return -1;
  total = vu_cache_total_bytes(entries, count);
  while (total + needed_bytes > capacity_bytes) {
    int best = -1, i, j, skip;
    if (nchosen >= max_remove || nchosen >= 256) return -1;
    for (i = 0; i < count; i++) {
      if (entries[i].pinned || entries[i].bytes <= 0) continue;
      skip = 0;
      for (j = 0; j < nchosen; j++) if (chosen[j] == i) { skip = 1; break; }
      if (skip) continue;
      if (best < 0 || entries[i].last_used < entries[best].last_used) best = i;
    }
    if (best < 0) return -1;
    chosen[nchosen++] = best;
    total -= entries[best].bytes;
  }
  for (i = 0; i < nchosen; i++) remove_idx[i] = chosen[i];
  return nchosen;
}

uint64_t vu_cache_key(const char *url)
{
  if (!url) return 0;
  return vu_fnv1a64(url, (size_t)vu_str_len(url));
}

int vu_cache_filename(char *out, int cap, const char *url)
{
  static const char hex[] = "0123456789abcdef";
  uint64_t k = vu_cache_key(url);
  int i; vu_buf b;
  vu_buf_init(&b, out, cap);
  for (i = 15; i >= 0; i--) { vu_putc(&b, hex[(k >> (i * 4)) & 15]); }
  vu_puts(&b, ".bin");
  return !b.over;
}

static int key_match(const char *line, int len, const char *key)
{
  int kl = vu_str_len(key), i;
  if (len < kl + 1) return 0;
  if (memcmp(line, key, (size_t)kl) != 0) return 0;
  for (i = kl; i < len; i++) if (line[i] != ' ' && line[i] != '\t') return line[i] == '=';
  return 0;
}

int vu_kv_get(const char *text, const char *key, char *out, int cap)
{
  const char *p = text;
  int kl = vu_str_len(key);
  if (out && cap > 0) out[0] = 0;
  if (!text || !key || !out || cap <= 0) return 0;
  while (*p) {
    const char *e = p;
    while (*e && *e != '\n' && *e != '\r') e++;
    if (key_match(p, (int)(e - p), key)) {
      const char *v = p + kl;
      int n = 0;
      while (v < e && (*v == ' ' || *v == '\t')) v++;
      if (v < e && *v == '=') v++;
      while (v < e && (*v == ' ' || *v == '\t')) v++;
      while (v < e && *v && n < cap - 1) out[n++] = *v++;
      while (n > 0 && (out[n - 1] == '\r' || out[n - 1] == '\n')) n--;
      out[n] = 0;
      return 1;
    }
    if (!*e) break;
    p = e;
    while (*p == '\n' || *p == '\r') p++;
  }
  return 0;
}

int vu_kv_set(char *text, int cap, const char *key, const char *value)
{
  /* Keeps other lines, replaces the matching one or appends it. */
  char tmp[2048];
  int n = 0;
  const char *p = text ? text : "";
  int done = 0;
  if (!text || cap <= 0 || !key) return 0;
  while (*p) {
    const char *e = p;
    while (*e && *e != '\n' && *e != '\r') e++;
    if (!done && key_match(p, (int)(e - p), key)) {
      n += vu_fmt(tmp + n, (int)sizeof tmp - n, "%s=%s\n", key, value ? value : "");
      done = 1;
    } else {
      int len = (int)(e - p);
      if (n + len + 2 < (int)sizeof tmp) {
        memcpy(tmp + n, p, (size_t)len); n += len;
        tmp[n++] = '\n';
      }
    }
    p = e;
    while (*p == '\n' || *p == '\r') p++;
  }
  if (!done) n += vu_fmt(tmp + n, (int)sizeof tmp - n, "%s=%s\n", key, value ? value : "");
  if (n >= cap) n = cap - 1;
  memcpy(text, tmp, (size_t)n);
  text[n] = 0;
  return 1;
}
