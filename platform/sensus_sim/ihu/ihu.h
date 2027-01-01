#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

typedef unsigned short ushort_t;
void *ihu_alloc(size_t n);
void ihu_free(void *p);
static inline size_t ihu_wcslen(const wchar_t *s) { return wcslen(s); }

#ifndef EVENT_SET
#define EVENT_SET 3
#endif
static inline BOOL EventModify(HANDLE h, DWORD func) {
    return func == EVENT_SET ? SetEvent(h) : ResetEvent(h);
}

/* SRWLOCK is 8 bytes, fitting inside unit.h's 20-byte lock struct on Win64. */
#define InitializeCriticalSection(l) InitializeSRWLock((PSRWLOCK)(l))
#define EnterCriticalSection(l) AcquireSRWLockExclusive((PSRWLOCK)(l))
#define LeaveCriticalSection(l) ReleaseSRWLockExclusive((PSRWLOCK)(l))

static inline void *GetProcAddressW(HMODULE m, const wchar_t *w) {
    char buf[128];
    int i = 0;
    while (w && w[i] && i < 127) { buf[i] = (char)w[i]; i++; }
    buf[i] = 0;
    return (void *)GetProcAddress(m, buf);
}
