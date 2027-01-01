/* cache.c - bounded artwork cache in <package>\data\cache.
 * Uses vu_cache_plan_eviction (LRU) from the shared core; 16 MB cap. */
#include "unit.h"
#include "cache.h"

#define CACHE_CAP (16LL * 1024 * 1024)
#define CACHE_MOST 64

static void cache_path(wchar_t *out, int cap, const wchar_t *name)
{
  int n = 0;
  const wchar_t *p = g_data;
  const wchar_t *suffix = L"cache\\";
  while (*p && n < cap - 32) out[n++] = *p++;
  while (*suffix && n < cap - 1) out[n++] = *suffix++;
  while (name && *name && n < cap - 1) out[n++] = *name++;
  out[n] = 0;
}

static void ascii_to_wide(const char *s, wchar_t *out, int cap)
{
  int n = 0;
  while (*s && n < cap - 1) out[n++] = (wchar_t)(unsigned char)*s++;
  out[n] = 0;
}

typedef struct {
  vu_cache_entry e;
  wchar_t name[80];
} scan_item;

static int scan(scan_item *items, int most)
{
  WIN32_FIND_DATAW fd;
  wchar_t pat[340];
  HANDLE h;
  int n = 0;
  cache_path(pat, 340, L"*");
  h = FindFirstFileW(pat, &fd);
  if (h == INVALID_HANDLE_VALUE) return 0;
  do {
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
    if (n >= most) break;
    memset(&items[n], 0, sizeof items[n]);
    items[n].e.bytes = ((int64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
#ifdef VU_IHU
    items[n].e.last_used = ((int64_t)fd.ftLastWriteTime.hi << 32) | fd.ftLastWriteTime.lo;
#else
    items[n].e.last_used = ((int64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
#endif
    {
      int i = 0;
      while (fd.cFileName[i] && i < 79) { items[n].name[i] = fd.cFileName[i]; i++; }
      items[n].name[i] = 0;
    }
    n++;
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  return n;
}

int cache_total(void)
{
  static scan_item items[CACHE_MOST];
  int n = scan(items, CACHE_MOST), i;
  int64_t t = 0;
  for (i = 0; i < n; i++) t += items[i].e.bytes;
  return (int)t;
}

int cache_file(const char *url, wchar_t *out, int cap)
{
  char name[40];
  wchar_t wname[40];
  cache_path(out, cap, L"");
  vu_cache_filename(name, sizeof name, url);
  ascii_to_wide(name, wname, 40);
  {
    int n = 0;
    while (out[n]) n++;
    {
      int i = 0;
      while (wname[i] && n < cap - 1) out[n++] = wname[i++];
      out[n] = 0;
    }
  }
  return GetFileAttributesW(out) != INVALID_FILE_ATTRIBUTES;
}

void cache_clear(void)
{
  static scan_item items[CACHE_MOST];
  int n = scan(items, CACHE_MOST), i;
  for (i = 0; i < n; i++) {
    wchar_t full[340];
    cache_path(full, 340, items[i].name);
    DeleteFileW(full);
  }
  LOG("[cache] cleared %d files", n);
}

int cache_has(const char *url)
{
  wchar_t full[340];
  return cache_file(url, full, 340);
}

int cache_store(const char *url, const char *data, int len)
{
  static scan_item items[CACHE_MOST];
  wchar_t full[340], wname[40];
  char name[40];
  int n, rm[CACHE_MOST];
  HANDLE h; DWORD put = 0;
  if (len <= 0 || len > (int)CACHE_CAP) return 0;
  n = scan(items, CACHE_MOST);
  {
    vu_cache_entry compact[CACHE_MOST];
    int k, i;
    for (i = 0; i < n; i++) compact[i] = items[i].e;
    k = vu_cache_plan_eviction(compact, n, CACHE_CAP, len, rm, CACHE_MOST);
    if (k < 0) return 0;
    for (i = 0; i < k; i++) {
      wchar_t old[340];
      cache_path(old, 340, items[rm[i]].name);
      DeleteFileW(old);
    }
  }
  vu_cache_filename(name, sizeof name, url);
  ascii_to_wide(name, wname, 40);
  cache_path(full, 340, wname);
  h = CreateFileW(full, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) return 0;
  WriteFile(h, data, (DWORD)len, &put, 0);
  CloseHandle(h);
  return 1;
}
