/* vu_cache.h - bounded artwork/metadata cache policy.
 * The policy is pure: platforms list files, ask for an eviction plan, and
 * delete the files named in it. Least-recently-used, never an entry in use. */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint64_t key;         /* stable id, e.g. vu_cache_key(url) */
  int64_t bytes;
  int64_t last_used;    /* monotonic tick or epoch seconds; larger is newer */
  int pinned;           /* 1: do not evict now (open image, current stream) */
} vu_cache_entry;

/* Fill remove_idx with up to max_remove entry indices so that the total after
 * removal plus needed_bytes is <= capacity_bytes. Returns how many indices
 * were written. Returns -1 when even evicting everything unpinned is not
 * enough (caller should reject the new entry). Deterministic: oldest first,
 * ties broken by lowest index. */
int vu_cache_plan_eviction(const vu_cache_entry *entries, int count, int64_t capacity_bytes,
                           int64_t needed_bytes, int *remove_idx, int max_remove);

int64_t vu_cache_total_bytes(const vu_cache_entry *entries, int count);

/* Cache file name: 16 hex digits of FNV-1a plus ".bin". */
uint64_t vu_cache_key(const char *url);
int vu_cache_filename(char *out, int cap, const char *url);

/* Small fixed-size config text helper used by the hosts: key=value lines. */
int vu_kv_get(const char *text, const char *key, char *out, int cap);
int vu_kv_set(char *text, int cap, const char *key, const char *value);

#ifdef __cplusplus
}
#endif
