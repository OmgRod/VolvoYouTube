/* unit.h - shared declarations for the Sensus build (C side). */
#pragma once
#include <ihu/ihu.h>
#include "vu.h"
#ifdef __cplusplus
extern "C" {
#endif

/* ---- log.c ---- */
void log_start(void);
void log_flush(void);
int  log_tail(char *out, int cap);
void log_text(const char *line);
void log_line_f(const char *fmt, ...);
#define LOG(...)  log_line_f(__VA_ARGS__)
#define LOGE(...) log_line_f(__VA_ARGS__)
HANDLE dll_load(const char *name);
void *dll_function(HANDLE dll, const char *name);
typedef struct { int cs[8]; } lock;
#define lock_init(l) InitializeCriticalSection(l)
#define lock_in(l) EnterCriticalSection(l)
#define lock_out(l) LeaveCriticalSection(l)

extern const wchar_t *g_data;   /* "...\data\" */
extern const wchar_t *g_app;    /* "...\app\" */
extern wchar_t g_base[260];     /* package folder */

/* ---- settings.c ---- */
typedef struct {
  char lang[8];
  char country[8];
  char visitor[1024];
} settings_t;
extern settings_t g_set;
void settings_load(void);
void settings_save(void);

/* ---- sensus_net.c ---- */
/* Main-thread helpers for QVICIFStreamCore host registration (called from shell.cpp). */
void net_init_main(void);
void net_main_poll(void);
/* Returns body length, or -1 on error (err has a short reason). Plain HTTP and
 * HTTPS with BearSSL (real certificate and hostname check). */
int net_request(const char *method, const char *url, const char *headers, const char *body,
                char *resp, int respcap, int *status, char *err, int errcap);

#ifdef __cplusplus
}
#endif
