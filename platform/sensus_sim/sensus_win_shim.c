/* sensus_win_shim.c - Win32/Winsock2 runtime shim + pure-C local stream proxy
 * so src/app.c + core/*.c + BearSSL run natively on Windows x64 with real
 * HLS/MP4 media playback through Qt Multimedia (no Python app logic). */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wincrypt.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>

#include "bearssl.h"
#include "trust_anchors.h"
#include "vu_util.h"
#include "vu_youtube.h"
#include "unit.h"

static wchar_t g_data_buf[340] = L"build\\sensus_sim_data\\";
static wchar_t g_app_buf[340] = L".\\";
const wchar_t *g_data = g_data_buf;
const wchar_t *g_app = g_app_buf;

void *ihu_alloc(size_t n) { return calloc(1, n ? n : 1); }
void ihu_free(void *p) { free(p); }

void net_init_main(void) {
    WSADATA wsa;
    wchar_t cwd[300];
    DWORD len;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    CreateDirectoryW(L"build", NULL);
    CreateDirectoryW(L"build\\sensus_sim_data", NULL);
    CreateDirectoryW(L"build\\sensus_sim_data\\cache", NULL);
    len = GetCurrentDirectoryW(280, cwd);
    if (len > 0 && len < 280) {
        if (cwd[len - 1] != L'\\') { cwd[len++] = L'\\'; cwd[len] = 0; }
        _snwprintf(g_app_buf, 340, L"%s", cwd);
        _snwprintf(g_data_buf, 340, L"%sbuild\\sensus_sim_data\\", cwd);
    }
}

void net_main_poll(void) {}

void sim_open_url(const char *url) {
    if (url && url[0]) ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
}

static int wait_sock(SOCKET s, int write, int ms) {
    fd_set fds;
    struct timeval tv;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(0, write ? NULL : &fds, write ? &fds : NULL, NULL, &tv) > 0;
}

static int send_all(SOCKET s, const char *p, int len) {
    int off = 0;
    while (off < len) {
        int k;
        if (!wait_sock(s, 1, 10000)) return -1;
        k = send(s, p + off, len - off, 0);
        if (k <= 0) return -1;
        off += k;
    }
    return 0;
}

static int starts_ci(const char *s, const char *end, const char *prefix) {
    while (*prefix) {
        int a, b;
        if (s >= end) return 0;
        a = (unsigned char)*s++;
        b = (unsigned char)*prefix++;
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

static int has_ci(const char *s, const char *end, const char *needle) {
    const char *p;
    for (p = s; p < end; p++) if (starts_ci(p, end, needle)) return 1;
    return 0;
}

static uint32_t days_from_civil(int y, int m, int d) {
    int era, yoe, doy, doe;
    long days;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    days = (long)era * 146097L + doe - 719468L;
    if (days < 0) days = 0;
    if (days > 200000000L) days = 200000000L;
    return (uint32_t)days + 719528u;
}

typedef struct {
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    unsigned char ibuf[BR_SSL_BUFSIZE_INPUT];
    unsigned char obuf[BR_SSL_BUFSIZE_OUTPUT];
} tls_state;

static void tls_seed(unsigned char seed[32]) {
    HCRYPTPROV provider = 0;
    DWORD tick = GetTickCount();
    int i;
    if (CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        int ok = CryptGenRandom(provider, 32, seed) != 0;
        CryptReleaseContext(provider, 0);
        if (ok) return;
    }
    for (i = 0; i < 32; i++)
        seed[i] = (unsigned char)((tick >> ((i & 3) * 8)) ^ (i * 37) ^ (unsigned char)(size_t)&seed);
}

static int tls_handshake(tls_state *tls, SOCKET s, const char *host, char *err, int errcap) {
    size_t tn = 0;
    const br_x509_trust_anchor *ta = vu_trust_anchors(&tn);
    SYSTEMTIME st_sys;
    uint32_t days, secs;
    unsigned char seed[32];

    br_ssl_client_init_full(&tls->cc, &tls->xc, ta, tn);
    GetSystemTime(&st_sys);
    days = days_from_civil(st_sys.wYear, st_sys.wMonth, st_sys.wDay);
    secs = (uint32_t)st_sys.wHour * 3600u + (uint32_t)st_sys.wMinute * 60u + (uint32_t)st_sys.wSecond;
    br_x509_minimal_set_time(&tls->xc, days, secs);
    br_ssl_engine_set_buffers_bidi(&tls->cc.eng, tls->ibuf, sizeof tls->ibuf, tls->obuf, sizeof tls->obuf);
    tls_seed(seed);
    br_ssl_engine_inject_entropy(&tls->cc.eng, seed, sizeof seed);

    if (!br_ssl_client_reset(&tls->cc, host, 0)) {
        if (err && errcap > 0) vu_fmt(err, errcap, "TLS reset failed (%d)", br_ssl_engine_last_error(&tls->cc.eng));
        return -1;
    }
    for (;;) {
        unsigned st = br_ssl_engine_current_state(&tls->cc.eng);
        if (st & BR_SSL_CLOSED) {
            if (err && errcap > 0) vu_fmt(err, errcap, "TLS error %d", br_ssl_engine_last_error(&tls->cc.eng));
            return -1;
        }
        if (st & BR_SSL_SENDREC) {
            size_t n;
            unsigned char *b = br_ssl_engine_sendrec_buf(&tls->cc.eng, &n);
            if (send_all(s, (const char *)b, (int)n) != 0) { if (err) vu_str_copy(err, errcap, "TLS send failed"); return -1; }
            br_ssl_engine_sendrec_ack(&tls->cc.eng, n);
            continue;
        }
        if (st & BR_SSL_SENDAPP) return 0;
        if (st & BR_SSL_RECVREC) {
            size_t room;
            unsigned char *b = br_ssl_engine_recvrec_buf(&tls->cc.eng, &room);
            int got;
            if (!wait_sock(s, 0, 10000)) { if (err) vu_str_copy(err, errcap, "TLS handshake timeout"); return -1; }
            got = recv(s, (char *)b, (int)room, 0);
            if (got <= 0) { if (err) vu_str_copy(err, errcap, "TLS handshake closed"); return -1; }
            br_ssl_engine_recvrec_ack(&tls->cc.eng, (size_t)got);
            continue;
        }
        if (err) vu_str_copy(err, errcap, "TLS handshake stalled");
        return -1;
    }
}

static int tls_send_all(tls_state *tls, SOCKET s, const char *data, int len, char *err, int errcap) {
    int off = 0;
    while (off < len) {
        size_t room;
        unsigned char *b;
        while (br_ssl_engine_current_state(&tls->cc.eng) & BR_SSL_SENDREC) {
            size_t n;
            unsigned char *r = br_ssl_engine_sendrec_buf(&tls->cc.eng, &n);
            if (send_all(s, (const char *)r, (int)n) != 0) { if (err) vu_str_copy(err, errcap, "TLS send failed"); return -1; }
            br_ssl_engine_sendrec_ack(&tls->cc.eng, n);
        }
        if (!(br_ssl_engine_current_state(&tls->cc.eng) & BR_SSL_SENDAPP)) {
            if (err) vu_str_copy(err, errcap, "TLS not ready to send");
            return -1;
        }
        b = br_ssl_engine_sendapp_buf(&tls->cc.eng, &room);
        if (!b || room == 0) { if (err) vu_str_copy(err, errcap, "TLS send buffer full"); return -1; }
        if ((int)room > len - off) room = (size_t)(len - off);
        memcpy(b, data + off, room);
        br_ssl_engine_sendapp_ack(&tls->cc.eng, room);
        off += (int)room;
        br_ssl_engine_flush(&tls->cc.eng, 0);
        while (br_ssl_engine_current_state(&tls->cc.eng) & BR_SSL_SENDREC) {
            size_t n;
            unsigned char *r = br_ssl_engine_sendrec_buf(&tls->cc.eng, &n);
            if (send_all(s, (const char *)r, (int)n) != 0) { if (err) vu_str_copy(err, errcap, "TLS send failed"); return -1; }
            br_ssl_engine_sendrec_ack(&tls->cc.eng, n);
        }
    }
    return 0;
}

static int tls_recv_chunk(tls_state *tls, SOCKET s, char *out, int outcap) {
    for (;;) {
        unsigned st = br_ssl_engine_current_state(&tls->cc.eng);
        if (st & BR_SSL_RECVAPP) {
            size_t n;
            unsigned char *b = br_ssl_engine_recvapp_buf(&tls->cc.eng, &n);
            int k = (int)n;
            if (k > outcap) k = outcap;
            memcpy(out, b, (size_t)k);
            br_ssl_engine_recvapp_ack(&tls->cc.eng, (size_t)k);
            return k;
        }
        if (st & BR_SSL_SENDREC) {
            size_t n;
            unsigned char *b = br_ssl_engine_sendrec_buf(&tls->cc.eng, &n);
            if (send_all(s, (const char *)b, (int)n) != 0) return -1;
            br_ssl_engine_sendrec_ack(&tls->cc.eng, n);
            continue;
        }
        if (st & BR_SSL_RECVREC) {
            size_t room;
            unsigned char *b = br_ssl_engine_recvrec_buf(&tls->cc.eng, &room);
            int got;
            if (!wait_sock(s, 0, 15000)) return -1;
            got = recv(s, (char *)b, (int)room, 0);
            if (got <= 0) return 0;
            br_ssl_engine_recvrec_ack(&tls->cc.eng, (size_t)got);
            continue;
        }
        if (st & BR_SSL_CLOSED) return 0;
        return 0;
    }
}

static int tls_recv_all(tls_state *tls, SOCKET s, char *resp, int respcap, char *err, int errcap) {
    int total = 0;
    for (;;) {
        int room = respcap - 1 - total;
        int k;
        if (room <= 0) { if (err) vu_str_copy(err, errcap, "reply too large"); break; }
        k = tls_recv_chunk(tls, s, resp + total, room);
        if (k <= 0) {
            if (k < 0 && total == 0 && err) vu_str_copy(err, errcap, "network timeout");
            break;
        }
        total += k;
    }
    resp[total] = 0;
    return total;
}

static int parse_http_reply(char *resp, int total, int *status, int *body_off_out,
                            int *content_len_out, int *chunked_out) {
    int i, body_off = -1, content_len = -1, chunked = 0;
    char *hs = resp, *he2, *ln, *sp = NULL;
    for (i = 0; i + 3 < total; i++) {
        if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '\r' && resp[i + 3] == '\n') {
            body_off = i + 4;
            break;
        }
    }
    if (body_off < 0) return -1;
    he2 = resp + body_off;
    for (i = 0; hs + i < he2; i++) if (hs[i] == ' ') { sp = hs + i + 1; break; }
    if (sp) {
        int code = 0;
        while (sp < he2 && *sp >= '0' && *sp <= '9') code = code * 10 + (*sp++ - '0');
        if (status) *status = code;
    }
    ln = resp;
    while (ln < he2) {
        char *le = ln;
        while (le < he2 && *le != '\n' && *le != '\r') le++;
        if (starts_ci(ln, le, "Content-Length:")) {
            char *q = ln + 15;
            int v = 0;
            while (q < le && *q == ' ') q++;
            while (q < le && *q >= '0' && *q <= '9') v = v * 10 + (*q++ - '0');
            content_len = v;
        }
        if (starts_ci(ln, le, "Transfer-Encoding:") && has_ci(ln, le, "chunked")) chunked = 1;
        ln = le;
        while (ln < he2 && (*ln == '\r' || *ln == '\n')) ln++;
    }
    if (body_off_out) *body_off_out = body_off;
    if (content_len_out) *content_len_out = content_len;
    if (chunked_out) *chunked_out = chunked;
    return body_off;
}

static int finish_http_reply(char *resp, int total, int body_off, int content_len, int chunked) {
    int blen = total - body_off, i;
    if (content_len >= 0 && blen > content_len) blen = content_len;
    if (chunked) {
        int rp = body_off, wp = body_off, end = total;
        while (rp < end) {
            int sz = 0, d = 0, ext = 0;
            char c;
            while (rp < end && (c = resp[rp]) != '\r' && c != '\n') {
                if (c == ';') ext = 1;
                if (!ext) {
                    int h = vu_hex_val(c);
                    if (h >= 0) { sz = sz * 16 + h; d++; }
                }
                rp++;
            }
            while (rp < end && (resp[rp] == '\r' || resp[rp] == '\n')) rp++;
            if (!d || sz <= 0) break;
            if (rp + sz > end) sz = end - rp;
            for (i = 0; i < sz; i++) resp[wp++] = resp[rp + i];
            rp += sz;
            while (rp < end && (resp[rp] == '\r' || resp[rp] == '\n')) rp++;
        }
        blen = wp - body_off;
    }
    if (blen < 0) blen = 0;
    if (body_off > 0) memmove(resp, resp + body_off, (size_t)blen);
    resp[blen] = 0;
    return blen;
}

static int parse_url(const char *url, int *tls_out, char *host, int hostcap, int *port_out, char *path, int pathcap) {
    const char *p = url;
    int hi = 0, pi = 0;
    *tls_out = 0; *port_out = 80;
    if (vu_str_starts(url, "https://")) { *tls_out = 1; *port_out = 443; p = url + 8; }
    else if (vu_str_starts(url, "http://")) { p = url + 7; }
    else return -1;
    while (*p && *p != '/' && *p != ':' && *p != '?' && hi < hostcap - 1) host[hi++] = *p++;
    host[hi] = 0;
    if (*p == ':') {
        p++; *port_out = 0;
        while (*p >= '0' && *p <= '9') *port_out = *port_out * 10 + (*p++ - '0');
    }
    if (*p != '/') path[pi++] = '/';
    while (*p && pi < pathcap - 1) path[pi++] = *p++;
    path[pi] = 0;
    return host[0] != 0 ? 0 : -1;
}

static SOCKET tcp_open(const char *host, int port) {
    struct addrinfo hints, *res = NULL;
    char port_s[16];
    SOCKET s = INVALID_SOCKET;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    vu_fmt(port_s, sizeof port_s, "%d", port);
    if (getaddrinfo(host, port_s, &hints, &res) != 0 || !res) return INVALID_SOCKET;
    s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET || connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        if (s != INVALID_SOCKET) closesocket(s);
        return INVALID_SOCKET;
    }
    freeaddrinfo(res);
    {
        DWORD tv = 15000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof tv);
    }
    return s;
}

int net_request(const char *method, const char *url, const char *headers, const char *body,
                char *resp, int respcap, int *status, char *err, int errcap) {
    char host[256], path[2048];
    int tls_mode = 0, port = 80;
    SOCKET s = INVALID_SOCKET;
    char *req = NULL;
    int reqcap, reqlen = 0, nread = 0, body_len = body ? (int)strlen(body) : 0;
    int body_off = -1, content_len = -1, chunked = 0;

    if (status) *status = 0;
    if (resp && respcap > 0) resp[0] = 0;
    if (err && errcap > 0) err[0] = 0;
    if (!resp || respcap <= 1 || !method || !url) return -1;

    if (parse_url(url, &tls_mode, host, sizeof host, &port, path, sizeof path) != 0) {
        vu_str_copy(err, errcap, "bad url");
        return -1;
    }
    s = tcp_open(host, port);
    if (s == INVALID_SOCKET) {
        vu_str_copy(err, errcap, "YouTube unreachable");
        return -1;
    }

    reqcap = 2048 + (int)strlen(path) + (headers ? (int)strlen(headers) : 0) + body_len;
    req = (char *)malloc((size_t)reqcap);
    if (!req) { closesocket(s); vu_str_copy(err, errcap, "out of memory"); return -1; }
    {
        vu_buf b;
        vu_buf_init(&b, req, reqcap);
        vu_puts(&b, method); vu_putc(&b, ' '); vu_puts(&b, path); vu_puts(&b, " HTTP/1.1\r\nHost: ");
        vu_puts(&b, host);
        if ((port != 80 && !tls_mode) || (port != 443 && tls_mode)) { vu_putc(&b, ':'); vu_put_int(&b, port); }
        vu_puts(&b, "\r\nConnection: close\r\nAccept: application/json\r\nAccept-Encoding: identity\r\n");
        if (!headers || !vu_str_contains(headers, "User-Agent:"))
            vu_puts(&b, "User-Agent: Mozilla/5.0 (Linux; Android 12; Quest 3) AppleWebKit/537.36\r\n");
        if (headers && *headers) {
            vu_puts(&b, headers);
            if (!vu_str_ends(headers, "\n")) vu_puts(&b, "\r\n");
        }
        if (body_len > 0) {
            if (!headers || !vu_str_contains(headers, "Content-Type:"))
                vu_puts(&b, "Content-Type: application/json\r\n");
            vu_puts(&b, "Content-Length: ");
            vu_put_int(&b, body_len);
            vu_puts(&b, "\r\n");
        } else if (vu_str_eq(method, "POST")) {
            vu_puts(&b, "Content-Length: 0\r\n");
        }
        vu_puts(&b, "\r\n");
        if (body_len > 0) vu_puts(&b, body);
        reqlen = b.n;
    }

    if (tls_mode) {
        tls_state *tls = (tls_state *)calloc(1, sizeof(tls_state));
        if (!tls) { free(req); closesocket(s); return -1; }
        if (tls_handshake(tls, s, host, err, errcap) != 0) { free(tls); free(req); closesocket(s); return -1; }
        if (tls_send_all(tls, s, req, reqlen, err, errcap) != 0) { free(tls); free(req); closesocket(s); return -1; }
        free(req);
        nread = tls_recv_all(tls, s, resp, respcap, err, errcap);
        free(tls);
    } else {
        if (send_all(s, req, reqlen) != 0) { free(req); closesocket(s); return -1; }
        free(req);
        while (nread < respcap - 1) {
            int got;
            if (!wait_sock(s, 0, 12000)) break;
            got = recv(s, resp + nread, respcap - 1 - nread, 0);
            if (got <= 0) break;
            nread += got;
        }
        resp[nread] = 0;
    }
    closesocket(s);

    if (nread <= 0 || parse_http_reply(resp, nread, status, &body_off, &content_len, &chunked) < 0) {
        if (err && !*err) vu_str_copy(err, errcap, "no HTTP reply");
        return -1;
    }
    return finish_http_reply(resp, nread, body_off, content_len, chunked);
}

/* ------------------------------------------------------------------ */
/* Pure-C local HTTP proxy for Qt Multimedia HLS/MP4 playback         */
/* ------------------------------------------------------------------ */

static SRWLOCK g_proxy_lk = SRWLOCK_INIT;
#define PROXY_CACHE_MAX_ENTRIES 256
#define PROXY_CACHE_MAX_BYTES (32 * 1024 * 1024)
#define PROXY_CACHE_WINDOW_MS 120000
#define PROXY_SEGMENT_MAX_BYTES (16 * 1024 * 1024)

typedef struct {
    char *url;
    char *group;
    int duration_ms;
} proxy_url_entry;

typedef struct {
    char *url;
    char *group;
    unsigned char *data;
    int len;
    int duration_ms;
    unsigned long long used;
} segment_cache_entry;

static proxy_url_entry *g_proxy_urls = NULL;
static int g_proxy_count = 0;
static int g_proxy_cap = 0;
static int g_proxy_port = 0;
static SOCKET g_proxy_listen = INVALID_SOCKET;
static SRWLOCK g_segment_cache_lk = SRWLOCK_INIT;
static segment_cache_entry *g_segment_cache[PROXY_CACHE_MAX_ENTRIES];
static int g_segment_cache_count;
static int g_segment_cache_bytes;
static unsigned long long g_segment_cache_seq;

static void url_suffix(const char *url, char *ext, int cap) {
    const char *q = strchr(url, '?');
    const char *end = q ? q : url + strlen(url);
    const char *p = url;
    const char *slash = NULL, *dot = NULL;
    if (strstr(url, "/api/manifest/hls_")) { vu_str_copy(ext, cap, ".m3u8"); return; }
    for (p = url; p < end; p++) {
        if (*p == '/') { slash = p; dot = NULL; }
        else if (*p == '.') dot = p;
    }
    if (dot && (!slash || dot > slash) && (int)(end - dot) < cap) {
        int n = (int)(end - dot);
        char low[16];
        int i;
        if (n < 15) {
            for (i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)dot[i]);
            low[n] = 0;
            if (!strcmp(low, ".m3u8") || !strcmp(low, ".ts") || !strcmp(low, ".mp4") ||
                !strcmp(low, ".m4s") || !strcmp(low, ".aac") || !strcmp(low, ".webm") ||
                !strcmp(low, ".mp3") || !strcmp(low, ".vtt")) {
                vu_str_copy(ext, cap, low);
                return;
            }
        }
    }
    vu_str_copy(ext, cap, ".ts");
}

static void url_join(const char *base, const char *ref, char *out, int cap) {
    const char *scheme_end, *auth_end, *q, *last_slash;
    int pre;
    if (!ref || !ref[0]) { vu_str_copy(out, cap, base); return; }
    if (vu_str_starts(ref, "http://") || vu_str_starts(ref, "https://")) {
        vu_str_copy(out, cap, ref);
        return;
    }
    scheme_end = strstr(base, "://");
    if (!scheme_end) { vu_str_copy(out, cap, ref); return; }
    if (ref[0] == '/' && ref[1] == '/') {
        int slen = (int)(scheme_end - base);
        snprintf(out, (size_t)cap, "%.*s:%s", slen, base, ref);
        return;
    }
    auth_end = strchr(scheme_end + 3, '/');
    if (!auth_end) auth_end = base + strlen(base);
    if (ref[0] == '/') {
        pre = (int)(auth_end - base);
        snprintf(out, (size_t)cap, "%.*s%s", pre, base, ref);
        return;
    }
    q = strchr(auth_end, '?');
    if (!q) q = base + strlen(base);
    last_slash = auth_end;
    for (const char *p = auth_end; p < q; p++) if (*p == '/') last_slash = p;
    pre = (int)(last_slash - base) + 1;
    snprintf(out, (size_t)cap, "%.*s%s", pre, base, ref);
}

static void proxy_register_id_ex(const char *url, char *out, int cap, int duration_ms, const char *group) {
    char ext[16];
    int id;
    AcquireSRWLockExclusive(&g_proxy_lk);
    if (g_proxy_count >= g_proxy_cap) {
        int ncap = g_proxy_cap ? g_proxy_cap * 2 : 128;
        proxy_url_entry *nurls = (proxy_url_entry *)realloc(g_proxy_urls, (size_t)ncap * sizeof(proxy_url_entry));
        if (nurls) { g_proxy_urls = nurls; g_proxy_cap = ncap; }
    }
    id = g_proxy_count;
    if (g_proxy_count < g_proxy_cap) {
        g_proxy_urls[id].url = _strdup(url);
        g_proxy_urls[id].group = group && group[0] ? _strdup(group) : _strdup("");
        g_proxy_urls[id].duration_ms = duration_ms > 0 ? duration_ms : 2000;
        g_proxy_count++;
    } else {
        id = -1;
    }
    ReleaseSRWLockExclusive(&g_proxy_lk);
    if (id < 0) { if (cap > 0) out[0] = 0; return; }
    url_suffix(url, ext, sizeof ext);
    snprintf(out, (size_t)cap, "http://127.0.0.1:%d/u/%d%s", g_proxy_port, id + 1, ext);
}

static void proxy_register_id(const char *url, char *out, int cap) {
    proxy_register_id_ex(url, out, cap, 0, NULL);
}

static int is_manifest_url(const char *url) {
    const char *q = strchr(url, '?');
    int len = q ? (int)(q - url) : (int)strlen(url);
    if (strstr(url, "/api/manifest/hls_")) return 1;
    if (len >= 5 && !_strnicmp(url + len - 5, ".m3u8", 5)) return 1;
    return 0;
}

static int is_cacheable_segment_path(const char *path) {
    const char *ext = strrchr(path, '.');
    return ext && (!_stricmp(ext, ".ts") || !_stricmp(ext, ".m4s") || !_stricmp(ext, ".aac"));
}

static int segment_cache_oldest(const char *group) {
    int i, oldest = -1;
    for (i = 0; i < PROXY_CACHE_MAX_ENTRIES; i++) {
        segment_cache_entry *e = g_segment_cache[i];
        if (!e || (group && strcmp(e->group, group) != 0)) continue;
        if (oldest < 0 || e->used < g_segment_cache[oldest]->used) oldest = i;
    }
    return oldest;
}

static void segment_cache_remove(int index) {
    segment_cache_entry *e = g_segment_cache[index];
    if (!e) return;
    g_segment_cache_bytes -= e->len;
    g_segment_cache_count--;
    free(e->url); free(e->group); free(e->data); free(e);
    g_segment_cache[index] = NULL;
}

static int segment_cache_group_duration(const char *group) {
    int i, total = 0;
    for (i = 0; i < PROXY_CACHE_MAX_ENTRIES; i++) {
        segment_cache_entry *e = g_segment_cache[i];
        if (e && strcmp(e->group, group) == 0) total += e->duration_ms;
    }
    return total;
}

static unsigned char *segment_cache_copy(const char *url, int *len_out) {
    unsigned char *copy = NULL;
    int i;
    *len_out = 0;
    AcquireSRWLockExclusive(&g_segment_cache_lk);
    for (i = 0; i < PROXY_CACHE_MAX_ENTRIES; i++) {
        segment_cache_entry *e = g_segment_cache[i];
        if (e && strcmp(e->url, url) == 0) {
            copy = (unsigned char *)malloc((size_t)e->len);
            if (copy) {
                memcpy(copy, e->data, (size_t)e->len);
                *len_out = e->len;
                e->used = ++g_segment_cache_seq;
            }
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_segment_cache_lk);
    return copy;
}

static void segment_cache_store(const char *url, const char *group, int duration_ms,
                                const unsigned char *data, int len) {
    segment_cache_entry *entry;
    int i, slot = -1;
    if (len <= 0 || len > PROXY_CACHE_MAX_BYTES) return;
    entry = (segment_cache_entry *)calloc(1, sizeof(*entry));
    if (!entry) return;
    entry->url = _strdup(url);
    entry->group = _strdup(group && group[0] ? group : url);
    entry->data = (unsigned char *)malloc((size_t)len);
    if (!entry->url || !entry->group || !entry->data) {
        free(entry->url); free(entry->group); free(entry->data); free(entry); return;
    }
    memcpy(entry->data, data, (size_t)len);
    entry->len = len;
    entry->duration_ms = duration_ms > 0 ? duration_ms : 2000;
    if (entry->duration_ms > PROXY_CACHE_WINDOW_MS) entry->duration_ms = PROXY_CACHE_WINDOW_MS;

    AcquireSRWLockExclusive(&g_segment_cache_lk);
    for (i = 0; i < PROXY_CACHE_MAX_ENTRIES; i++) {
        if (g_segment_cache[i] && strcmp(g_segment_cache[i]->url, url) == 0) {
            segment_cache_remove(i);
            break;
        }
    }
    while (g_segment_cache_count >= PROXY_CACHE_MAX_ENTRIES || slot < 0) {
        for (i = 0; i < PROXY_CACHE_MAX_ENTRIES; i++) {
            if (!g_segment_cache[i]) { slot = i; break; }
        }
        if (slot >= 0) break;
        i = segment_cache_oldest(NULL);
        if (i < 0) break;
        segment_cache_remove(i);
    }
    if (slot >= 0) {
        entry->used = ++g_segment_cache_seq;
        g_segment_cache[slot] = entry;
        g_segment_cache_count++;
        g_segment_cache_bytes += len;
        entry = NULL;
        while (segment_cache_group_duration(group && group[0] ? group : url) > PROXY_CACHE_WINDOW_MS) {
            i = segment_cache_oldest(group && group[0] ? group : url);
            if (i < 0) break;
            segment_cache_remove(i);
        }
        while (g_segment_cache_bytes > PROXY_CACHE_MAX_BYTES) {
            i = segment_cache_oldest(NULL);
            if (i < 0) break;
            segment_cache_remove(i);
        }
    }
    ReleaseSRWLockExclusive(&g_segment_cache_lk);
    if (entry) { free(entry->url); free(entry->group); free(entry->data); free(entry); }
}

static int chunked_reply_complete(const char *resp, int total, int body_off) {
    int rp = body_off;
    while (rp < total) {
        int size = 0, digits = 0, extension = 0;
        while (rp < total && resp[rp] != '\r' && resp[rp] != '\n') {
            char c = resp[rp++];
            if (c == ';') { extension = 1; continue; }
            if (extension) continue;
            {
                int h = vu_hex_val(c);
                if (h >= 0) { size = size * 16 + h; digits++; }
            }
        }
        while (rp < total && (resp[rp] == '\r' || resp[rp] == '\n')) rp++;
        if (!digits) return 0;
        if (size == 0) return 1;
        if (rp + size > total) return 0;
        rp += size;
        if (rp < total && resp[rp] == '\r') rp++;
        if (rp < total && resp[rp] == '\n') rp++;
    }
    return 0;
}

static const char *segment_content_type(const char *path) {
    const char *ext = strrchr(path, '.');
    if (ext && !_stricmp(ext, ".ts")) return "video/mp2t";
    if (ext && !_stricmp(ext, ".aac")) return "audio/aac";
    return "application/octet-stream";
}

static void send_segment_response(SOCKET cs, const char *path, const unsigned char *data, int len,
                                 const char *range_hdr) {
    char h[512];
    int start = 0, end = len - 1, status = 200, body_len = len, n;
    if (range_hdr && range_hdr[0]) {
        const char *value = strstr(range_hdr, "bytes=");
        const char *dash = value ? strchr(value + 6, '-') : NULL;
        if (!dash) start = len;
        else if (dash == value + 6) {
            int suffix = atoi(dash + 1);
            if (suffix <= 0) start = len;
            else start = suffix >= len ? 0 : len - suffix;
        } else {
            start = atoi(value + 6);
            if (dash[1]) end = atoi(dash + 1);
        }
        if (start >= len || end < start || len <= 0) {
            n = snprintf(h, sizeof h,
                "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */%d\r\n"
                "Content-Length: 0\r\nConnection: close\r\n\r\n", len);
            send_all(cs, h, n);
            return;
        }
        if (end >= len) end = len - 1;
        status = 206;
        body_len = end - start + 1;
    }
    if (status == 206)
        n = snprintf(h, sizeof h,
            "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
            "Accept-Ranges: bytes\r\nContent-Range: bytes %d-%d/%d\r\n"
            "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
            segment_content_type(path), body_len, start, end, len);
    else
        n = snprintf(h, sizeof h,
            "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
            "Accept-Ranges: bytes\r\nAccess-Control-Allow-Origin: *\r\n"
            "Connection: close\r\n\r\n",
            segment_content_type(path), body_len);
    if (send_all(cs, h, n) == 0 && body_len > 0)
        send_all(cs, (const char *)data + start, body_len);
}

static int header_val(const char *hdrs, const char *hend, const char *key, char *out, int cap) {
    const char *ln = hdrs;
    size_t klen = strlen(key);
    out[0] = 0;
    while (ln < hend) {
        const char *le = ln;
        while (le < hend && *le != '\r' && *le != '\n') le++;
        if ((size_t)(le - ln) > klen + 1 && starts_ci(ln, le, key) && ln[klen] == ':') {
            const char *v = ln + klen + 1;
            int n;
            while (v < le && (*v == ' ' || *v == '\t')) v++;
            n = (int)(le - v);
            if (n >= cap) n = cap - 1;
            memcpy(out, v, (size_t)n);
            out[n] = 0;
            return 1;
        }
        ln = le;
        while (ln < hend && (*ln == '\r' || *ln == '\n')) ln++;
    }
    return 0;
}

static void rewrite_uri_attr(const char *line, const char *base_url, char *out, int cap) {
    const char *u = strstr(line, "URI=\"");
    if (!u) { vu_str_copy(out, cap, line); return; }
    {
        const char *s = u + 5;
        const char *e = strchr(s, '"');
        char raw[2048], abs[2048], reg[128];
        int plen, rlen;
        if (!e) { vu_str_copy(out, cap, line); return; }
        rlen = (int)(e - s);
        if (rlen >= (int)sizeof raw) rlen = (int)sizeof raw - 1;
        memcpy(raw, s, (size_t)rlen);
        raw[rlen] = 0;
        url_join(base_url, raw, abs, sizeof abs);
        proxy_register_id(abs, reg, sizeof reg);
        plen = (int)(s - line);
        snprintf(out, (size_t)cap, "%.*s%s%s", plen, line, reg, e);
    }
}

typedef struct {
    char *inf;
    char *uri;
    int rank;
    int score_ok;
    int height;
    int bandwidth;
} hls_var;

static int cmp_hls_var(const void *pa, const void *pb) {
    const hls_var *a = (const hls_var *)pa;
    const hls_var *b = (const hls_var *)pb;
    if (a->score_ok != b->score_ok) return b->score_ok - a->score_ok;
    if (a->score_ok) {
        if (a->height != b->height) return b->height - a->height;
        if (a->bandwidth != b->bandwidth) return a->bandwidth - b->bandwidth;
        if (a->rank != b->rank) return a->rank - b->rank;
        return 0;
    }
    if (a->height != b->height) return a->height - b->height;
    if (a->bandwidth != b->bandwidth) return a->bandwidth - b->bandwidth;
    return a->rank - b->rank;
}

static char *rewrite_master_playlist(const char *text, const char *base_url, int *out_len) {
    char *copy = _strdup(text);
    char **lines = NULL;
    int nlines = 0, cap_lines = 0;
    char *medias[64];
    int nmedia = 0;
    hls_var vars[64];
    int nvar = 0;
    char *p, *res;
    int i, rcap = 16384, rlen = 0;

    if (!copy) return NULL;
    p = copy;
    while (*p) {
        char *nl = p;
        while (*nl && *nl != '\r' && *nl != '\n') nl++;
        if (*nl) { *nl++ = 0; while (*nl == '\r' || *nl == '\n') nl++; }
        if (nlines >= cap_lines) {
            int nc = cap_lines ? cap_lines * 2 : 128;
            char **nl2 = (char **)realloc(lines, (size_t)nc * sizeof(char *));
            if (!nl2) break;
            lines = nl2; cap_lines = nc;
        }
        lines[nlines++] = p;
        p = nl;
    }

    for (i = 0; i < nlines; i++) {
        char *ln = lines[i];
        if (!strncmp(ln, "#EXT-X-MEDIA:", 13)) {
            if (nmedia < 64) medias[nmedia++] = ln;
        } else if (!strncmp(ln, "#EXT-X-STREAM-INF:", 18)) {
            int j = i + 1;
            while (j < nlines && (!lines[j][0] || lines[j][0] == '#')) j++;
            if (j < nlines && lines[j][0] && nvar < 64) {
                const char *res_tag = strstr(ln, "RESOLUTION=");
                const char *band_tag = strstr(ln, "BANDWIDTH=");
                int h = 0;
                int bandwidth = band_tag ? atoi(band_tag + 10) : 2147483647;
                if (res_tag) {
                    const char *x = strchr(res_tag + 11, 'x');
                    if (x) h = atoi(x + 1);
                }
                vars[nvar].inf = ln;
                vars[nvar].uri = lines[j];
                vars[nvar].rank = strstr(ln, "avc1") ? 0 : (strstr(ln, "vp09") ? 1 : 2);
                vars[nvar].score_ok = (h > 0 && h <= 360) ? 1 : 0;
                vars[nvar].height = h;
                vars[nvar].bandwidth = bandwidth > 0 ? bandwidth : 2147483647;
                nvar++;
                i = j;
            }
        }
    }

    qsort(vars, (size_t)nvar, sizeof(hls_var), cmp_hls_var);
    res = (char *)malloc((size_t)rcap);
    rlen += snprintf(res + rlen, (size_t)(rcap - rlen), "#EXTM3U\n#EXT-X-INDEPENDENT-SEGMENTS\n");
    if (nvar > 0) {
        hls_var *best = &vars[0];
        char grp[128] = {0}, *audio = NULL;
        const char *ag = strstr(best->inf, "AUDIO=\"");
        if (ag) {
            const char *ge = strchr(ag + 7, '"');
            if (ge && (int)(ge - (ag + 7)) < 127) {
                memcpy(grp, ag + 7, (size_t)(ge - (ag + 7)));
                grp[ge - (ag + 7)] = 0;
            }
        }
        /* Pick audio: original in group -> original -> DEFAULT=YES in group -> group -> DEFAULT=YES -> any */
        for (int pass = 0; pass < 6 && !audio; pass++) {
            for (i = 0; i < nmedia; i++) {
                char *m = medias[i];
                int in_grp, is_orig, is_def;
                if (!strstr(m, "TYPE=AUDIO")) continue;
                in_grp = !grp[0] || (strstr(m, grp) != NULL);
                is_orig = has_ci(m, m + strlen(m), "original");
                is_def = strstr(m, "DEFAULT=YES") != NULL;
                if ((pass == 0 && in_grp && is_orig) ||
                    (pass == 1 && is_orig) ||
                    (pass == 2 && in_grp && is_def) ||
                    (pass == 3 && in_grp) ||
                    (pass == 4 && is_def) ||
                    (pass == 5)) {
                    audio = m;
                    break;
                }
            }
        }
        if (audio) {
            char rewritten[2048];
            rewrite_uri_attr(audio, base_url, rewritten, sizeof rewritten);
            rlen += snprintf(res + rlen, (size_t)(rcap - rlen), "%s\n", rewritten);
        }
        {
            char abs[2048], reg[128];
            url_join(base_url, best->uri, abs, sizeof abs);
            proxy_register_id(abs, reg, sizeof reg);
            rlen += snprintf(res + rlen, (size_t)(rcap - rlen), "%s\n%s\n", best->inf, reg);
        }
    }
    free(lines);
    free(copy);
    *out_len = rlen;
    return res;
}

static char *rewrite_media_playlist(const char *text, const char *base_url, int *out_len) {
    int cap = (int)strlen(text) * 2 + 4096;
    char *out = (char *)malloc((size_t)cap);
    char *copy = _strdup(text);
    char *p = copy;
    int len = 0, next_duration_ms = 2000;
    if (!out || !copy) { free(out); free(copy); return NULL; }
    while (*p) {
        char *nl = p;
        while (*nl && *nl != '\r' && *nl != '\n') nl++;
        if (*nl) { *nl++ = 0; while (*nl == '\r' || *nl == '\n') nl++; }
        if (len + 4096 >= cap) {
            cap *= 2;
            out = (char *)realloc(out, (size_t)cap);
        }
        if (p[0] == '#') {
            char linebuf[2048];
            if (!strncmp(p, "#EXTINF:", 8)) {
                double seconds = atof(p + 8);
                if (seconds > 0.0 && seconds <= 120.0) next_duration_ms = (int)(seconds * 1000.0 + 0.5);
            }
            rewrite_uri_attr(p, base_url, linebuf, sizeof linebuf);
            len += snprintf(out + len, (size_t)(cap - len), "%s\n", linebuf);
        } else {
            char *s = p;
            while (*s == ' ' || *s == '\t') s++;
            if (*s) {
                char abs[2048], reg[128];
                url_join(base_url, s, abs, sizeof abs);
                proxy_register_id_ex(abs, reg, sizeof reg, next_duration_ms, base_url);
                next_duration_ms = 2000;
                len += snprintf(out + len, (size_t)(cap - len), "%s\n", reg);
            }
        }
        p = nl;
    }
    free(copy);
    *out_len = len;
    return out;
}

static DWORD WINAPI proxy_client_thread(LPVOID arg) {
    SOCKET cs = (SOCKET)(uintptr_t)arg;
    char reqbuf[8192], method[16] = {0}, path[512] = {0}, range_hdr[256] = {0};
    char cache_key[4096] = {0}, cache_group[2048] = {0};
    int req_got = 0, url_idx = -1, cacheable = 0, cache_duration_ms = 2000;
    char *up_url = NULL;
    char cur_url[2048];
    int redirects = 0;

    while (req_got < (int)sizeof reqbuf - 1) {
        int k;
        if (!wait_sock(cs, 0, 5000)) break;
        k = recv(cs, reqbuf + req_got, (int)sizeof reqbuf - 1 - req_got, 0);
        if (k <= 0) break;
        req_got += k;
        reqbuf[req_got] = 0;
        if (strstr(reqbuf, "\r\n\r\n")) break;
    }
    if (req_got <= 0 || sscanf(reqbuf, "%15s %511s", method, path) != 2) { closesocket(cs); return 0; }
    {
        char *q = strchr(path, '?');
        if (q) *q = 0;
    }
    if (!strncmp(path, "/u/", 3)) url_idx = atoi(path + 3) - 1;
    header_val(reqbuf, reqbuf + req_got, "Range", range_hdr, sizeof range_hdr);
    cacheable = !strcmp(method, "GET") && is_cacheable_segment_path(path);

    AcquireSRWLockShared(&g_proxy_lk);
    if (url_idx >= 0 && url_idx < g_proxy_count) {
        up_url = _strdup(g_proxy_urls[url_idx].url);
        cache_duration_ms = g_proxy_urls[url_idx].duration_ms;
        vu_str_copy(cache_group, sizeof cache_group, g_proxy_urls[url_idx].group);
    }
    ReleaseSRWLockShared(&g_proxy_lk);

    if (!up_url) {
        const char *r404 = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(cs, r404, (int)strlen(r404));
        closesocket(cs);
        return 0;
    }
    vu_str_copy(cache_key, sizeof cache_key, up_url);
    vu_str_copy(cur_url, sizeof cur_url, up_url);
    free(up_url);
    if (cacheable) {
        int cached_len = 0;
        unsigned char *cached = segment_cache_copy(cache_key, &cached_len);
        if (cached) {
            send_segment_response(cs, path, cached, cached_len, range_hdr);
            free(cached);
            closesocket(cs);
            return 0;
        }
    }

    for (redirects = 0; redirects < 4; redirects++) {
        char host[256], up_path[2048], up_req[4096], hdr[8192];
        int tls_mode = 0, port = 80, head = !strcmp(method, "HEAD");
        int manifest = is_manifest_url(cur_url);
        SOCKET us = INVALID_SOCKET;
        tls_state *tls = NULL;
        int hgot = 0, body_off = -1, status = 0, clen = -1, chunked = 0;
        char ctype[128] = {0}, crange[128] = {0}, aranges[64] = {0}, loc[2048] = {0};

        if (parse_url(cur_url, &tls_mode, host, sizeof host, &port, up_path, sizeof up_path) != 0) break;
        us = tcp_open(host, port);
        if (us == INVALID_SOCKET) break;
        if (tls_mode) {
            tls = (tls_state *)calloc(1, sizeof(tls_state));
            if (!tls || tls_handshake(tls, us, host, NULL, 0) != 0) {
                free(tls); closesocket(us); break;
            }
        }
        {
            int n = snprintf(up_req, sizeof up_req,
                "%s %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nUser-Agent: %s\r\nAccept: */*\r\nAccept-Encoding: identity\r\n",
                head ? "HEAD" : "GET", up_path, host, VU_VISIONOS_UA);
            if (range_hdr[0] && !manifest && !cacheable) n += snprintf(up_req + n, sizeof up_req - n, "Range: %s\r\n", range_hdr);
            n += snprintf(up_req + n, sizeof up_req - n, "\r\n");
            if ((tls ? tls_send_all(tls, us, up_req, n, NULL, 0) : send_all(us, up_req, n)) != 0) {
                free(tls); closesocket(us); break;
            }
        }

        /* Read response headers */
        while (hgot < (int)sizeof hdr - 1) {
            int k = tls ? tls_recv_chunk(tls, us, hdr + hgot, 1024)
                        : (wait_sock(us, 0, 15000) ? recv(us, hdr + hgot, 1024, 0) : -1);
            if (k <= 0) break;
            hgot += k;
            hdr[hgot] = 0;
            if (parse_http_reply(hdr, hgot, &status, &body_off, &clen, &chunked) >= 0) break;
        }
        if (body_off < 0) { free(tls); closesocket(us); break; }

        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
            header_val(hdr, hdr + body_off, "Location", loc, sizeof loc) && loc[0]) {
            url_join(cur_url, loc, cur_url, sizeof cur_url);
            free(tls); closesocket(us);
            continue;
        }

        header_val(hdr, hdr + body_off, "Content-Type", ctype, sizeof ctype);
        header_val(hdr, hdr + body_off, "Content-Range", crange, sizeof crange);
        header_val(hdr, hdr + body_off, "Accept-Ranges", aranges, sizeof aranges);

        if (manifest || has_ci(ctype, ctype + strlen(ctype), "mpegurl")) {
            int cap = 2 * 1024 * 1024;
            char *mbuf = (char *)malloc((size_t)cap);
            int mlen = 0;
            if (mbuf) {
                memcpy(mbuf, hdr, (size_t)hgot);
                mlen = hgot;
                if (!head) {
                    while (mlen < cap - 1) {
                        int k = tls ? tls_recv_chunk(tls, us, mbuf + mlen, cap - 1 - mlen)
                                    : (wait_sock(us, 0, 15000) ? recv(us, mbuf + mlen, cap - 1 - mlen, 0) : -1);
                        if (k <= 0) break;
                        mlen += k;
                    }
                }
                mbuf[mlen] = 0;
                if (!head) {
                    int blen = finish_http_reply(mbuf, mlen, body_off, clen, chunked);
                    int rlen = 0;
                    char *rew = strstr(mbuf, "#EXT-X-STREAM-INF:")
                              ? rewrite_master_playlist(mbuf, cur_url, &rlen)
                              : rewrite_media_playlist(mbuf, cur_url, &rlen);
                    if (rew) {
                        char resp_h[512];
                        int hn = snprintf(resp_h, sizeof resp_h,
                            "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n"
                            "Content-Length: %d\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n", rlen);
                        send_all(cs, resp_h, hn);
                        send_all(cs, rew, rlen);
                        free(rew);
                    }
                    (void)blen;
                } else {
                    const char *resp_h = "HTTP/1.1 200 OK\r\nContent-Type: application/vnd.apple.mpegurl\r\n"
                                         "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n";
                    send_all(cs, resp_h, (int)strlen(resp_h));
                }
                free(mbuf);
            }
            free(tls); closesocket(us); closesocket(cs);
            return 0;
        }

        /* Binary media stream (mp4 / ts / m4s / aac) */
        {
            if (cacheable && status == 200) {
                int cap = PROXY_SEGMENT_MAX_BYTES + (int)sizeof hdr;
                int total = hgot, complete = 0, ok = 1, body_len;
                char *bbuf = (char *)malloc((size_t)cap);
                if (!bbuf) ok = 0;
                else memcpy(bbuf, hdr, (size_t)hgot);
                while (ok && total < cap) {
                    int want = cap - total;
                    int k;
                    if (chunked && chunked_reply_complete(bbuf, total, body_off)) { complete = 1; break; }
                    if (!chunked && clen >= 0 && total >= body_off + clen) { complete = 1; break; }
                    if (!wait_sock(us, 0, 15000)) { ok = 0; break; }
                    if (!chunked && clen >= 0 && body_off + clen - total < want)
                        want = body_off + clen - total;
                    k = tls ? tls_recv_chunk(tls, us, bbuf + total, want) : recv(us, bbuf + total, want, 0);
                    if (k == 0) { complete = 1; break; }
                    if (k < 0) { ok = 0; break; }
                    total += k;
                }
                if (total >= cap) ok = 0;
                if (!chunked && clen >= 0 && total - body_off < clen) ok = 0;
                if (chunked && !chunked_reply_complete(bbuf, total, body_off)) ok = 0;
                if (!chunked && clen < 0 && !complete) ok = 0;
                if (ok) {
                    body_len = finish_http_reply(bbuf, total, body_off, clen, chunked);
                    if (body_len <= PROXY_SEGMENT_MAX_BYTES) {
                        segment_cache_store(cache_key, cache_group, cache_duration_ms,
                                            (const unsigned char *)bbuf, body_len);
                        send_segment_response(cs, path, (const unsigned char *)bbuf, body_len, range_hdr);
                    } else {
                        const char *r502 = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                        send_all(cs, r502, (int)strlen(r502));
                    }
                } else {
                    const char *r502 = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                    send_all(cs, r502, (int)strlen(r502));
                }
                free(bbuf); free(tls); closesocket(us); closesocket(cs);
                return 0;
            }
            char resp_h[1024];
            int hn = snprintf(resp_h, sizeof resp_h,
                "HTTP/1.1 %d OK\r\nContent-Type: %s\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n",
                status ? status : 200, ctype[0] ? ctype : "application/octet-stream");
            if (clen >= 0 && !chunked) hn += snprintf(resp_h + hn, sizeof resp_h - hn, "Content-Length: %d\r\n", clen);
            if (crange[0]) hn += snprintf(resp_h + hn, sizeof resp_h - hn, "Content-Range: %s\r\n", crange);
            if (aranges[0]) hn += snprintf(resp_h + hn, sizeof resp_h - hn, "Accept-Ranges: %s\r\n", aranges);
            hn += snprintf(resp_h + hn, sizeof resp_h - hn, "\r\n");
            if (send_all(cs, resp_h, hn) == 0 && !head) {
                int already = hgot - body_off;
                if (!chunked) {
                    int sent_body = 0;
                    if (already > 0) {
                        if (send_all(cs, hdr + body_off, already) != 0) { free(tls); closesocket(us); closesocket(cs); return 0; }
                        sent_body += already;
                    }
                    {
                        char sbuf[32768];
                        while (clen < 0 || sent_body < clen) {
                            int want = (int)sizeof sbuf;
                            int k;
                            if (clen >= 0 && clen - sent_body < want) want = clen - sent_body;
                            k = tls ? tls_recv_chunk(tls, us, sbuf, want)
                                    : (wait_sock(us, 0, 15000) ? recv(us, sbuf, want, 0) : -1);
                            if (k <= 0) break;
                            if (send_all(cs, sbuf, k) != 0) break;
                            sent_body += k;
                        }
                    }
                } else {
                    /* Chunked binary stream: buffer full response up to 16 MB or stream */
                    int cap = 16 * 1024 * 1024;
                    char *bbuf = (char *)malloc((size_t)cap);
                    if (bbuf) {
                        int blen = hgot;
                        memcpy(bbuf, hdr, (size_t)hgot);
                        while (blen < cap) {
                            int k = tls ? tls_recv_chunk(tls, us, bbuf + blen, cap - blen)
                                        : (wait_sock(us, 0, 15000) ? recv(us, bbuf + blen, cap - blen, 0) : -1);
                            if (k <= 0) break;
                            blen += k;
                        }
                        blen = finish_http_reply(bbuf, blen, body_off, -1, 1);
                        send_all(cs, bbuf, blen);
                        free(bbuf);
                    }
                }
            }
        }
        free(tls); closesocket(us); closesocket(cs);
        return 0;
    }
    {
        const char *r502 = "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(cs, r502, (int)strlen(r502));
    }
    closesocket(cs);
    return 0;
}

static DWORD WINAPI proxy_accept_thread(LPVOID arg) {
    (void)arg;
    for (;;) {
        SOCKET cs = accept(g_proxy_listen, NULL, NULL);
        if (cs == INVALID_SOCKET) break;
        {
            HANDLE h = CreateThread(NULL, 0, proxy_client_thread, (LPVOID)(uintptr_t)cs, 0, NULL);
            if (h) CloseHandle(h);
            else closesocket(cs);
        }
    }
    return 0;
}

int sim_proxy_register(const char *url, char *out, int cap) {
    if (!url || !url[0]) { if (out && cap > 0) out[0] = 0; return 0; }
    AcquireSRWLockExclusive(&g_proxy_lk);
    if (!g_proxy_port) {
        struct sockaddr_in sa;
        int slen = sizeof sa;
        SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ls != INVALID_SOCKET) {
            memset(&sa, 0, sizeof sa);
            sa.sin_family = AF_INET;
            sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            sa.sin_port = 0;
            if (bind(ls, (struct sockaddr *)&sa, sizeof sa) == 0 && listen(ls, 32) == 0) {
                getsockname(ls, (struct sockaddr *)&sa, &slen);
                g_proxy_port = ntohs(sa.sin_port);
                g_proxy_listen = ls;
                {
                    HANDLE h = CreateThread(NULL, 0, proxy_accept_thread, NULL, 0, NULL);
                    if (h) CloseHandle(h);
                }
            } else {
                closesocket(ls);
            }
        }
    }
    ReleaseSRWLockExclusive(&g_proxy_lk);
    if (!g_proxy_port) { vu_str_copy(out, cap, url); return 0; }
    proxy_register_id(url, out, cap);
    return 1;
}

DWORD WINAPI ihu_arm_thread(LPVOID p) {
    void **what = (void **)p;
    DWORD (*fn)(void *) = (DWORD (*)(void *))what[0];
    void *arg = what[1];
    ihu_free(what);
    return fn(arg);
}
