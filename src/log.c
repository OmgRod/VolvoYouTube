/* log.c - append-only log at \HDD3\homebrew\logs\VolvoYouTube\VolvoYouTube.log
 * (the shared SPAppstore folder). Lines are written at once so a crash never
 * loses the last line; the file is capped by trimming only at start-up. */
#include "unit.h"

#ifdef VU_IHU
#define LOG_FOLDER L"\\HDD3\\homebrew\\logs\\VolvoYouTube"
#define LOG_FILE   L"\\HDD3\\homebrew\\logs\\VolvoYouTube\\VolvoYouTube.log"
#else
#define LOG_FOLDER L"build\\sensus_sim_data"
#define LOG_FILE   L"build\\sensus_sim_data\\VolvoYouTube.log"
#endif
#define LOG_MAX    (2u * 1024 * 1024)

static lock lk;
static int ready;
static HANDLE out = INVALID_HANDLE_VALUE;

void log_start(void)
{
  lock_init(&lk);
#ifdef VU_IHU
  CreateDirectoryW(L"\\HDD3", 0);
  CreateDirectoryW(L"\\HDD3\\homebrew", 0);
  CreateDirectoryW(L"\\HDD3\\homebrew\\logs", 0);
  CreateDirectoryW(LOG_FOLDER, 0);
#else
  CreateDirectoryW(L"build", 0);
  CreateDirectoryW(LOG_FOLDER, 0);
#endif
  out = CreateFileW(LOG_FILE, GENERIC_WRITE | GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (out == INVALID_HANDLE_VALUE) { ready = 0; return; }
  SetFilePointer(out, 0, 0, FILE_END);
  ready = 1;
  log_line_f("[log] VolvoYouTube %s start", VU_CLIENT_VERSION);
}

void log_text(const char *line)
{
  DWORD n = 0;
  if (!ready || out == INVALID_HANDLE_VALUE) return;
  lock_in(&lk);
  SetFilePointer(out, 0, 0, FILE_END);
  WriteFile(out, line, (DWORD)vu_str_len(line), &n, 0);
  WriteFile(out, "\r\n", 2, &n, 0);
  FlushFileBuffers(out);
  lock_out(&lk);
}

void log_line_f(const char *fmt, ...)
{
  char line[400];
  va_list ap;
  va_start(ap, fmt);
  vu_fmtv(line, sizeof line, fmt, ap);
  va_end(ap);
  log_text(line);
}

void log_flush(void)
{
  if (ready && out != INVALID_HANDLE_VALUE) { lock_in(&lk); FlushFileBuffers(out); lock_out(&lk); }
}

int log_tail(char *outbuf, int cap)
{
  HANDLE h;
  DWORD size, got = 0, start;
  if (cap <= 1) return 0;
  h = CreateFileW(LOG_FILE, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING,
                  FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) { vu_str_copy(outbuf, cap, "(no log yet)"); return 0; }
  size = GetFileSize(h, 0);
  start = size > (DWORD)(cap - 1) ? size - (DWORD)(cap - 1) : 0;
  SetFilePointer(h, (LONG)start, 0, FILE_BEGIN);
  ReadFile(h, outbuf, (DWORD)(cap - 1), &got, 0);
  CloseHandle(h);
  outbuf[got] = 0;
  return (int)got;
}

HANDLE dll_load(const char *name)
{
  wchar_t w[96];
  int i = 0;
  for (; name[i] && i < 95; i++) w[i] = (wchar_t)name[i];
  w[i] = 0;
  {
    HANDLE h = LoadLibraryW(w);
    if (!h) LOGE("[dll] %s cannot be loaded, error %u", name, (unsigned)GetLastError());
    return h;
  }
}

void *dll_function(HANDLE dll, const char *name)
{
  wchar_t w[220];
  int i = 0;
  if (!dll) return 0;
  for (; name[i] && i < 219; i++) w[i] = (wchar_t)name[i];
  w[i] = 0;
  return GetProcAddressW(dll, w);
}
