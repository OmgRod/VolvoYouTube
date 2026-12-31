/* vu_util.h - small bounded string helpers shared by every platform.
 * No heap, no libc formatting: works on Windows CE, Windows and Android. */
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded writer. Once the buffer is full it keeps counting, so callers can
 * compare buf.n with buf.cap to detect truncation. Always NUL terminated. */
typedef struct { char *p; int cap; int n; int over; } vu_buf;
void vu_buf_init(vu_buf *b, char *p, int cap);
void vu_putc(vu_buf *b, char c);
void vu_puts(vu_buf *b, const char *s);
void vu_putn(vu_buf *b, const char *s, int n);
void vu_put_int(vu_buf *b, int64_t v);
void vu_put_uint(vu_buf *b, uint64_t v);
void vu_put_json_string(vu_buf *b, const char *s);   /* quoted, escaped */

int vu_fmt(char *out, int cap, const char *fmt, ...);
int vu_fmtv(char *out, int cap, const char *fmt, va_list ap);

int vu_str_len(const char *s);
int vu_str_eq(const char *a, const char *b);
int vu_str_ieq(const char *a, const char *b);
int vu_str_starts(const char *s, const char *prefix);
int vu_str_ends(const char *s, const char *suffix);
int vu_str_contains(const char *s, const char *needle);
int vu_str_copy(char *out, int cap, const char *s);       /* returns length copied */
int vu_trim_slash_copy(char *out, int cap, const char *s);

/* Percent-encode one query value (RFC 3986 unreserved kept). Returns length. */
int vu_url_encode(char *out, int cap, const char *s);
int vu_hex_val(char c);
uint64_t vu_fnv1a64(const void *data, size_t n);
int vu_parse_i64(const char *s, int64_t *out);
uint64_t vu_div_small(uint64_t v, uint64_t base, uint64_t *rem);

#ifdef __cplusplus
}
#endif
