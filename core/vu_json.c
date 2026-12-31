/* vu_json.c - see vu_json.h */
#include "vu_json.h"
#include "vu_util.h"
#include <string.h>

void vu_json_init(vu_json *j, vu_jval *nodes, int node_cap, char *strs, int str_cap)
{
  j->nodes = nodes; j->node_cap = node_cap; j->node_used = 0;
  j->strs = strs; j->str_cap = str_cap; j->str_used = 0; j->err = 0;
}

typedef struct { vu_json *j; const char *p, *end; int depth; } parser;

static vu_jval *node_new(parser *ps)
{
  vu_jval *v;
  if (ps->j->node_used >= ps->j->node_cap) { ps->j->err = 2; return 0; }
  v = &ps->j->nodes[ps->j->node_used++];
  memset(v, 0, sizeof *v);
  v->type = VU_NULL;
  return v;
}

static void skip_ws(parser *ps)
{
  while (ps->p < ps->end) {
    char c = *ps->p;
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ps->p++;
    else break;
  }
}

static int str_putc(parser *ps, char c)
{
  if (ps->j->str_used >= ps->j->str_cap - 1) { ps->j->err = 2; return 0; }
  ps->j->strs[ps->j->str_used++] = c;
  return 1;
}

static int put_utf8(parser *ps, uint32_t cp)
{
  if (cp < 0x80) return str_putc(ps, (char)cp);
  if (cp < 0x800) return str_putc(ps, (char)(0xC0 | (cp >> 6))) && str_putc(ps, (char)(0x80 | (cp & 0x3F)));
  if (cp < 0x10000) return str_putc(ps, (char)(0xE0 | (cp >> 12))) && str_putc(ps, (char)(0x80 | ((cp >> 6) & 0x3F))) &&
                          str_putc(ps, (char)(0x80 | (cp & 0x3F)));
  return str_putc(ps, (char)(0xF0 | (cp >> 18))) && str_putc(ps, (char)(0x80 | ((cp >> 12) & 0x3F))) &&
         str_putc(ps, (char)(0x80 | ((cp >> 6) & 0x3F))) && str_putc(ps, (char)(0x80 | (cp & 0x3F)));
}

static int hex4(parser *ps, uint32_t *out)
{
  uint32_t v = 0; int i;
  if (ps->end - ps->p < 4) return 0;
  for (i = 0; i < 4; i++) {
    int h = vu_hex_val(ps->p[i]);
    if (h < 0) return 0;
    v = (v << 4) | (uint32_t)h;
  }
  ps->p += 4;
  *out = v;
  return 1;
}

static int parse_string_raw(parser *ps, const char **out, int *outlen)
{
  int start;
  if (ps->p >= ps->end || *ps->p != '"') { ps->j->err = 1; return 0; }
  ps->p++;
  start = ps->j->str_used;
  while (ps->p < ps->end) {
    unsigned char c = (unsigned char)*ps->p++;
    if (c == '"') {
      if (!str_putc(ps, 0)) return 0;
      *out = ps->j->strs + start;
      *outlen = ps->j->str_used - start - 1;
      return 1;
    }
    if (c < 0x20) { ps->j->err = 1; return 0; }
    if (c != '\\') { if (!str_putc(ps, (char)c)) return 0; continue; }
    if (ps->p >= ps->end) { ps->j->err = 1; return 0; }
    c = (unsigned char)*ps->p++;
    switch (c) {
    case '"': if (!str_putc(ps, '"')) return 0; break;
    case '\\': if (!str_putc(ps, '\\')) return 0; break;
    case '/': if (!str_putc(ps, '/')) return 0; break;
    case 'b': if (!str_putc(ps, '\b')) return 0; break;
    case 'f': if (!str_putc(ps, '\f')) return 0; break;
    case 'n': if (!str_putc(ps, '\n')) return 0; break;
    case 'r': if (!str_putc(ps, '\r')) return 0; break;
    case 't': if (!str_putc(ps, '\t')) return 0; break;
    case 'u': {
      uint32_t cp;
      if (!hex4(ps, &cp)) { ps->j->err = 1; return 0; }
      if (cp >= 0xD800 && cp <= 0xDBFF) {
        uint32_t lo;
        if (ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u') {
          ps->p += 2;
          if (!hex4(ps, &lo)) { ps->j->err = 1; return 0; }
          if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        }
      }
      if (!put_utf8(ps, cp)) return 0;
      break;
    }
    default: ps->j->err = 1; return 0;
    }
  }
  ps->j->err = 1;
  return 0;
}

static vu_jval *parse_value(parser *ps);

static double parse_double_simple(const char *s, const char *end)
{
  double v = 0.0, scale = 0.1;
  int neg = 0, frac = 0, exp = 0, eneg = 0;
  if (s < end && *s == '-') { neg = 1; s++; }
  while (s < end && *s >= '0' && *s <= '9') { v = v * 10.0 + (*s - '0'); s++; }
  if (s < end && *s == '.') {
    s++; frac = 1;
    while (s < end && *s >= '0' && *s <= '9') { v += (*s - '0') * scale; scale *= 0.1; s++; }
  }
  (void)frac;
  if (s < end && (*s == 'e' || *s == 'E')) {
    s++;
    if (s < end && (*s == '+' || *s == '-')) { eneg = *s == '-'; s++; }
    while (s < end && *s >= '0' && *s <= '9') { if (exp < 10000) exp = exp * 10 + (*s - '0'); s++; }
    while (exp-- > 0) v = eneg ? v / 10.0 : v * 10.0;
  }
  return neg ? -v : v;
}

static vu_jval *parse_number(parser *ps)
{
  const char *start = ps->p, *q;
  int is_int = 1;
  vu_jval *v;
  if (ps->p < ps->end && *ps->p == '-') ps->p++;
  if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') { ps->j->err = 1; return 0; }
  if (*ps->p == '0') ps->p++;
  else while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
  if (ps->p < ps->end && *ps->p == '.') {
    is_int = 0; ps->p++;
    if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') { ps->j->err = 1; return 0; }
    while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
  }
  if (ps->p < ps->end && (*ps->p == 'e' || *ps->p == 'E')) {
    is_int = 0; ps->p++;
    if (ps->p < ps->end && (*ps->p == '+' || *ps->p == '-')) ps->p++;
    if (ps->p >= ps->end || *ps->p < '0' || *ps->p > '9') { ps->j->err = 1; return 0; }
    while (ps->p < ps->end && *ps->p >= '0' && *ps->p <= '9') ps->p++;
  }
  v = node_new(ps);
  if (!v) return 0;
  v->type = VU_NUM;
  v->is_int = is_int;
  v->num = parse_double_simple(start, ps->p);
  if (is_int) {
    /* parse exact int64 from the accepted token */
    int64_t acc = 0; int neg = 0;
    q = start;
    if (*q == '-') { neg = 1; q++; }
    for (; q < ps->p; q++) {
      int d = *q - '0';
      if (acc > 922337203685477580LL || (acc == 922337203685477580LL && d > 7)) { v->is_int = 0; break; }
      acc = acc * 10 + d;
    }
    if (v->is_int) v->inum = neg ? -acc : acc;
  }
  return v;
}

static vu_jval *parse_value(parser *ps)
{
  vu_jval *v;
  char c;
  skip_ws(ps);
  if (ps->p >= ps->end) { ps->j->err = 1; return 0; }
  c = *ps->p;
  if (c == '{') {
    vu_jval *first = 0, **tail = &first;
    ps->p++;
    if (++ps->depth > 48) { ps->j->err = 1; return 0; }
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == '}') { ps->p++; ps->depth--; v = node_new(ps); if (v) v->type = VU_OBJ; return v; }
    for (;;) {
      vu_jval *m;
      const char *key; int klen;
      skip_ws(ps);
      if (!parse_string_raw(ps, &key, &klen)) return 0;
      skip_ws(ps);
      if (ps->p >= ps->end || *ps->p != ':') { ps->j->err = 1; return 0; }
      ps->p++;
      m = parse_value(ps);
      if (!m) return 0;
      m->key = key; m->klen = klen;
      *tail = m; tail = &m->next;
      skip_ws(ps);
      if (ps->p < ps->end && *ps->p == ',') { ps->p++; continue; }
      if (ps->p < ps->end && *ps->p == '}') { ps->p++; break; }
      ps->j->err = 1; return 0;
    }
    ps->depth--;
    v = node_new(ps);
    if (!v) return 0;
    v->type = VU_OBJ; v->child = first;
    return v;
  }
  if (c == '[') {
    vu_jval *first = 0, **tail = &first;
    ps->p++;
    if (++ps->depth > 48) { ps->j->err = 1; return 0; }
    skip_ws(ps);
    if (ps->p < ps->end && *ps->p == ']') { ps->p++; ps->depth--; v = node_new(ps); if (v) v->type = VU_ARR; return v; }
    for (;;) {
      vu_jval *m = parse_value(ps);
      if (!m) return 0;
      *tail = m; tail = &m->next;
      skip_ws(ps);
      if (ps->p < ps->end && *ps->p == ',') { ps->p++; continue; }
      if (ps->p < ps->end && *ps->p == ']') { ps->p++; break; }
      ps->j->err = 1; return 0;
    }
    ps->depth--;
    v = node_new(ps);
    if (!v) return 0;
    v->type = VU_ARR; v->child = first;
    return v;
  }
  if (c == '"') {
    const char *s; int slen;
    if (!parse_string_raw(ps, &s, &slen)) return 0;
    v = node_new(ps);
    if (!v) return 0;
    v->type = VU_STR; v->str = s; v->slen = slen;
    return v;
  }
  if (c == 't' && ps->end - ps->p >= 4 && memcmp(ps->p, "true", 4) == 0) {
    ps->p += 4; v = node_new(ps); if (!v) return 0; v->type = VU_BOOL; v->b = 1; return v;
  }
  if (c == 'f' && ps->end - ps->p >= 5 && memcmp(ps->p, "false", 5) == 0) {
    ps->p += 5; v = node_new(ps); if (!v) return 0; v->type = VU_BOOL; v->b = 0; return v;
  }
  if (c == 'n' && ps->end - ps->p >= 4 && memcmp(ps->p, "null", 4) == 0) {
    ps->p += 4; v = node_new(ps); if (!v) return 0; v->type = VU_NULL; return v;
  }
  if (c == '-' || (c >= '0' && c <= '9')) return parse_number(ps);
  ps->j->err = 1;
  return 0;
}

int vu_json_parse(vu_json *j, const char *text, int len)
{
  parser ps;
  vu_jval *root;
  if (j->node_cap < 2) { j->err = 2; return 0; }
  j->node_used = 1;                 /* slot 0 is reserved for the document root */
  ps.j = j; ps.p = text; ps.end = text + len; ps.depth = 0;
  j->err = 0;
  if (len <= 0 || !text) { j->err = 1; return 0; }
  root = parse_value(&ps);
  if (!root) { if (!j->err) j->err = 1; return 0; }
  skip_ws(&ps);
  if (ps.p != ps.end) { j->err = 1; return 0; }
  j->nodes[0] = *root;
  return 1;
}

const vu_jval *vu_json_root(const vu_json *j)
{
  return j->node_used > 0 ? &j->nodes[0] : 0;
}

const vu_jval *vu_obj_get(const vu_jval *obj, const char *key)
{
  const vu_jval *m;
  int kl;
  if (!obj || obj->type != VU_OBJ || !key) return 0;
  kl = vu_str_len(key);
  for (m = obj->child; m; m = m->next)
    if (m->klen == kl && memcmp(m->key, key, (size_t)kl) == 0) return m;
  return 0;
}

const vu_jval *vu_arr_at(const vu_jval *arr, int index)
{
  const vu_jval *m;
  int i = 0;
  if (!arr || arr->type != VU_ARR || index < 0) return 0;
  for (m = arr->child; m; m = m->next, i++) if (i == index) return m;
  return 0;
}

int vu_arr_count(const vu_jval *arr)
{
  const vu_jval *m; int n = 0;
  if (!arr || arr->type != VU_ARR) return 0;
  for (m = arr->child; m; m = m->next) n++;
  return n;
}

const char *vu_str_val(const vu_jval *v, const char *otherwise)
{
  return (v && v->type == VU_STR && v->str) ? v->str : otherwise;
}

int64_t vu_int_val(const vu_jval *v, int64_t otherwise)
{
  if (!v) return otherwise;
  if (v->type == VU_NUM) {
#ifdef VU_IHU
    return v->is_int ? v->inum : 0;
#else
    return v->is_int ? v->inum : (int64_t)v->num;
#endif
  }
  if (v->type == VU_STR) { int64_t x; if (vu_parse_i64(v->str, &x)) return x; }
  if (v->type == VU_BOOL) return v->b ? 1 : 0;
  return otherwise;
}

double vu_num_val(const vu_jval *v, double otherwise)
{
  if (!v || v->type != VU_NUM) return otherwise;
#ifdef VU_IHU
  return v->is_int ? otherwise : v->num;
#else
  return v->is_int ? (double)v->inum : v->num;
#endif
}

int vu_bool_val(const vu_jval *v, int otherwise)
{
  if (!v) return otherwise;
  if (v->type == VU_BOOL) return v->b;
  if (v->type == VU_NUM) return v->is_int ? v->inum != 0 : v->num != 0.0;
  if (v->type == VU_STR) return vu_str_ieq(v->str, "true") || vu_str_eq(v->str, "1");
  return otherwise;
}
