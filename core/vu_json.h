/* vu_json.h - a small bounded JSON reader (no heap, no libc).
 * The caller gives one node pool and one string arena. Documents are read
 * once, copied into those arenas, and freed together with the caller's
 * buffers. That keeps parsing predictable on the car's shared RAM. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { VU_NULL, VU_BOOL, VU_NUM, VU_STR, VU_ARR, VU_OBJ } vu_jtype;

typedef struct vu_jval {
  vu_jtype type;
  int b;                  /* VU_BOOL */
  int is_int;             /* VU_NUM: inum is valid */
  int64_t inum;
  double num;
  const char *str;        /* VU_STR: NUL terminated, UTF-8 */
  int slen;
  const char *key;        /* member name when inside an object */
  int klen;
  struct vu_jval *child;  /* first child of array/object */
  struct vu_jval *next;   /* next sibling */
} vu_jval;

typedef struct {
  vu_jval *nodes;
  int node_cap, node_used;
  char *strs;
  int str_cap, str_used;
  int err;                /* 0 ok, 1 syntax, 2 pool full */
} vu_json;

void vu_json_init(vu_json *j, vu_jval *nodes, int node_cap, char *strs, int str_cap);
int vu_json_parse(vu_json *j, const char *text, int len);
const vu_jval *vu_json_root(const vu_json *j);   /* valid after a successful parse */

const vu_jval *vu_obj_get(const vu_jval *obj, const char *key);
const vu_jval *vu_arr_at(const vu_jval *arr, int index);
int vu_arr_count(const vu_jval *arr);
const char *vu_str_val(const vu_jval *v, const char *otherwise);
int64_t vu_int_val(const vu_jval *v, int64_t otherwise);
double vu_num_val(const vu_jval *v, double otherwise);
int vu_bool_val(const vu_jval *v, int otherwise);

#ifdef __cplusplus
}
#endif
