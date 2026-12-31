/* vu_util.c - see vu_util.h */
#include "vu_util.h"
#include <string.h>

/* Small base division without a 64-bit divide instruction or helper (the
 * Sensus ARM runtime does not bring one in). */
uint64_t vu_div_small(uint64_t v, uint64_t base, uint64_t *rem)
{
  uint64_t q = 0, r = 0;
  int i;
  for (i = 63; i >= 0; i--) {
    r = (r << 1) | ((v >> i) & 1ULL);
    if (r >= base) { r -= base; q |= 1ULL << i; }
  }
  if (rem) *rem = r;
  return q;
}

void vu_buf_init(vu_buf *b, char *p, int cap)
{
  b->p = p; b->cap = cap; b->n = 0; b->over = 0;
  if (cap > 0) p[0] = 0;
}

void vu_putc(vu_buf *b, char c)
{
  if (b->n < b->cap - 1) { b->p[b->n] = c; b->p[b->n + 1] = 0; }
  else b->over = 1;
  b->n++;
}

void vu_putn(vu_buf *b, const char *s, int n)
{
  int i;
  if (!s) return;
  for (i = 0; i < n; i++) vu_putc(b, s[i]);
}

void vu_puts(vu_buf *b, const char *s)
{
  if (!s) s = "";
  while (*s) vu_putc(b, *s++);
}

void vu_put_uint(vu_buf *b, uint64_t v)
{
  char t[24]; int n = 0;
  do { uint64_t rem; v = vu_div_small(v, 10, &rem); t[n++] = (char)('0' + rem); } while (v && n < (int)sizeof t);
  while (n) vu_putc(b, t[--n]);
}

void vu_put_int(vu_buf *b, int64_t v)
{
  uint64_t u;
  if (v < 0) { vu_putc(b, '-'); u = (uint64_t)(-(v + 1)) + 1u; }
  else u = (uint64_t)v;
  vu_put_uint(b, u);
}

void vu_put_json_string(vu_buf *b, const char *s)
{
  static const char hex[] = "0123456789abcdef";
  vu_putc(b, '"');
  if (s) {
    for (; *s; s++) {
      unsigned char c = (unsigned char)*s;
      if (c == '"') vu_puts(b, "\\\"");
      else if (c == '\\') vu_puts(b, "\\\\");
      else if (c == '\n') vu_puts(b, "\\n");
      else if (c == '\r') vu_puts(b, "\\r");
      else if (c == '\t') vu_puts(b, "\\t");
      else if (c < 0x20) { vu_puts(b, "\\u00"); vu_putc(b, hex[c >> 4]); vu_putc(b, hex[c & 15]); }
      else vu_putc(b, (char)c);
    }
  }
  vu_putc(b, '"');
}

int vu_fmtv(char *out, int cap, const char *fmt, va_list ap)
{
  int o = 0;
#define PUT(c) do { if (o < cap - 1) out[o] = (char)(c); o++; } while (0)
  for (; *fmt; fmt++) {
    int zero = 0, width = 0;
    if (*fmt != '%') { PUT(*fmt); continue; }
    fmt++;
    if (*fmt == '0') zero = 1;
    while (*fmt >= '0' && *fmt <= '9') width = width * 10 + *fmt++ - '0';
    if (!*fmt) break;
    if (*fmt == 's') {
      const char *s = va_arg(ap, const char *);
      if (!s) s = "(null)";
      while (*s) { PUT(*s); s++; }
    } else if (*fmt == 'c') { PUT(va_arg(ap, int)); }
    else if (*fmt == 'l' && fmt[1] == 'l' && (fmt[2] == 'd' || fmt[2] == 'u' || fmt[2] == 'x')) {
      int64_t sv; uint64_t v; uint64_t base;
      char t[24]; int n = 0;
      fmt += 2;
      if (*fmt == 'd') {
        sv = va_arg(ap, int64_t);
        v = sv < 0 ? (uint64_t)(-(sv + 1)) + 1u : (uint64_t)sv;
        if (sv < 0) PUT('-');
      } else v = va_arg(ap, uint64_t);
      base = *fmt == 'x' ? 16 : 10;
      do { uint64_t rem; v = vu_div_small(v, base, &rem); t[n++] = (char)(rem < 10 ? (int)'0' + (int)rem : (int)'a' + (int)rem - 10); } while (v && n < (int)sizeof t);
      for (int k = n; k < width; k++) PUT(zero ? '0' : ' ');
      while (n) PUT(t[--n]);
    }
    else if (*fmt == 'd' || *fmt == 'u' || *fmt == 'x') {
      int64_t sv; uint64_t v; uint64_t base; char t[24]; int n = 0;
      if (*fmt == 'd') {
        sv = (int64_t)va_arg(ap, int);
        v = sv < 0 ? (uint64_t)(-(sv + 1)) + 1u : (uint64_t)sv;
        if (sv < 0) PUT('-');
      } else v = (uint64_t)va_arg(ap, unsigned int);
      base = *fmt == 'x' ? 16 : 10;
      do { uint64_t rem; v = vu_div_small(v, base, &rem); t[n++] = (char)(rem < 10 ? (int)'0' + (int)rem : (int)'a' + (int)rem - 10); } while (v && n < (int)sizeof t);
      for (int k = n; k < width; k++) PUT(zero ? '0' : ' ');
      while (n) PUT(t[--n]);
    }
    else if (*fmt == '%') { PUT('%'); }
    else { PUT('%'); PUT(*fmt); }
  }
#undef PUT
  if (o > cap - 1) o = cap - 1;
  if (cap > 0) out[o] = 0;
  return o;
}

int vu_fmt(char *out, int cap, const char *fmt, ...)
{
  va_list ap; int n;
  va_start(ap, fmt);
  n = vu_fmtv(out, cap, fmt, ap);
  va_end(ap);
  return n;
}

int vu_str_len(const char *s) { return s ? (int)strlen(s) : 0; }

int vu_str_eq(const char *a, const char *b)
{
  if (!a || !b) return a == b;
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

int vu_str_ieq(const char *a, const char *b)
{
  if (!a || !b) return a == b;
  for (;; a++, b++) {
    int x = (unsigned char)*a, y = (unsigned char)*b;
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return 0;
    if (!x) return 1;
  }
}

int vu_str_starts(const char *s, const char *prefix)
{
  if (!s || !prefix) return 0;
  while (*prefix) if (*s++ != *prefix++) return 0;
  return 1;
}

int vu_str_contains(const char *s, const char *needle)
{
  int nl, i;
  if (!s || !needle) return 0;
  nl = vu_str_len(needle);
  if (nl == 0) return 1;
  for (; *s; s++) {
    for (i = 0; i < nl; i++) if (s[i] != needle[i]) break;
    if (i == nl) return 1;
  }
  return 0;
}

int vu_str_ends(const char *s, const char *suffix)
{
  int ls, lf;
  if (!s || !suffix) return 0;
  ls = vu_str_len(s); lf = vu_str_len(suffix);
  if (lf > ls) return 0;
  return memcmp(s + ls - lf, suffix, (size_t)lf) == 0;
}

int vu_str_copy(char *out, int cap, const char *s)
{
  int n = 0;
  if (!out || cap <= 0) return 0;
  if (!s) s = "";
  while (s[n] && n < cap - 1) { out[n] = s[n]; n++; }
  out[n] = 0;
  return n;
}

int vu_trim_slash_copy(char *out, int cap, const char *s)
{
  int n;
  if (!out || cap <= 0) return 0;
  n = vu_str_copy(out, cap, s);
  while (n > 0 && out[n - 1] == '/') out[--n] = 0;
  return n;
}

int vu_url_encode(char *out, int cap, const char *s)
{
  static const char hex[] = "0123456789ABCDEF";
  int n = 0, over = 0;
  if (cap <= 0) return 0;
  if (!s) s = "";
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    int plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~';
    if (plain) {
      if (n < cap - 1) out[n] = (char)c; else over = 1;
      n++;
    } else {
      if (n < cap - 1) out[n] = '%'; else over = 1;
      n++;
      if (n < cap - 1) out[n] = hex[c >> 4]; else over = 1;
      n++;
      if (n < cap - 1) out[n] = hex[c & 15]; else over = 1;
      n++;
    }
  }
  out[n < cap - 1 ? n : cap - 1] = 0;
  return over ? cap - 1 : n;
}

int vu_hex_val(char c)
{
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

uint64_t vu_fnv1a64(const void *data, size_t n)
{
  const unsigned char *p = (const unsigned char *)data;
  uint64_t h = 1469598103934665603ULL;
  size_t i;
  for (i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; }
  return h;
}

int vu_parse_i64(const char *s, int64_t *out)
{
  int64_t v = 0; int neg = 0, any = 0;
  if (!s) return 0;
  if (*s == '-') { neg = 1; s++; }
  while (*s >= '0' && *s <= '9') {
    int d = *s - '0';
    if (v > 922337203685477580LL || (v == 922337203685477580LL && d > 7)) return 0;
    v = v * 10 + d; s++; any = 1;
  }
  if (!any || *s) return 0;
  *out = neg ? -v : v;
  return 1;
}
