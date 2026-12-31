/* settings.c - non-secret settings in the package's persistent data folder
 * (outside app\). Lines are name=value: lang, country, visitor. */
#include "unit.h"
#include "settings.h"

settings_t g_set;

static void cfg_path(wchar_t *out, int cap, const wchar_t *name)
{
  int n = 0;
  const wchar_t *p = g_data;
  while (*p && n < cap - 32) out[n++] = *p++;
  while (*name && n < cap - 1) out[n++] = *name++;
  out[n] = 0;
}

void settings_load(void)
{
  wchar_t path[340];
  HANDLE h;
  static char buf[2048];
  DWORD got = 0;
  memset(&g_set, 0, sizeof g_set);
  vu_str_copy(g_set.lang, sizeof g_set.lang, "en");
  vu_str_copy(g_set.country, sizeof g_set.country, "US");
  cfg_path(path, 340, L"settings.txt");
  h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) return;
  ReadFile(h, buf, sizeof buf - 1, &got, 0);
  CloseHandle(h);
  buf[got] = 0;
  vu_kv_get(buf, "lang", g_set.lang, sizeof g_set.lang);
  vu_kv_get(buf, "country", g_set.country, sizeof g_set.country);
  vu_kv_get(buf, "visitor", g_set.visitor, sizeof g_set.visitor);
  LOG("[settings] loaded from data\\settings.txt");
}

void settings_save(void)
{
  wchar_t path[340];
  HANDLE h;
  char buf[1024];
  DWORD put = 0;
  buf[0] = 0;
  vu_kv_set(buf, sizeof buf, "lang", g_set.lang[0] ? g_set.lang : "en");
  vu_kv_set(buf, sizeof buf, "country", g_set.country[0] ? g_set.country : "US");
  cfg_path(path, 340, L"settings.txt");
  h = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) { LOGE("[settings] cannot save, error %u", (unsigned)GetLastError()); return; }
  WriteFile(h, buf, (DWORD)vu_str_len(buf), &put, 0);
  CloseHandle(h);
}
