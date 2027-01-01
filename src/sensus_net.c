/* sensus_net.c - HTTP and HTTPS client for the Sensus build (Windows CE 7).
 *
 * Plain HTTP goes through ws2.dll sockets. HTTPS goes through BearSSL with
 * certificate and host name checks against the bundled root CA anchors
 * (src/trust_anchors.c, generated from the Mozilla CA bundle). One request per
 * connection (Connection: close), which keeps memory and the implementation
 * small. No TLS session state is kept between calls. */
#include "unit.h"
#include "trust_anchors.h"
#include "bearssl.h"

#define AF_INET 2
#define SOCK_STREAM 1
#define IPPROTO_TCP 6
#define SOCK_ERR 0xFFFFFFFFu

typedef struct { unsigned int count, s[64]; } fd_set_w;
typedef struct { unsigned short family, port; unsigned int ip, zero[2]; } sockaddr_in_w;
typedef struct { int tv_sec, tv_usec; } timeval_w;
typedef struct {
  char *h_name;
  char **h_aliases;
  short h_addrtype, h_length;
  char **h_addr_list;
} hostent_w;

static struct {
  int tried, ok;
  int (*startup)(unsigned short, void *);
  int (*error)(void);
  unsigned int (*socket)(int, int, int);
  int (*connect)(unsigned int, const void *, int);
  int (*send)(unsigned int, const void *, int, int);
  int (*recv)(unsigned int, void *, int, int);
  int (*close)(unsigned int);
  int (*select)(int, fd_set_w *, fd_set_w *, fd_set_w *, const timeval_w *);
  int (*option)(unsigned int, int, int, const void *, int);
  hostent_w *(*gethostbyname)(const char *);
} n;
static int sock_init_done;

/* ---- Sensus firewall & network framework (from OpenIHU internet-requests sample) ----
 * An ordinary connect() fails with error 10013 on the car unless we BOTH:
 *   1. register the host with QVICIFStreamCore (QtVictoriaIF.dll) on the main thread
 *   2. add hard-permit rules (flags = 8) to the Windows firewall (fwpuclnt.dll) */

#define FW_APP_NAME L"VolvoYouTube"

typedef struct { const char *p; unsigned n; } stream_text;
typedef struct { void *const *vtable; } stream_callback;

static void *(*stream_instance)(void);
static int (*stream_set_on)(void *core, const stream_callback *, unsigned short);
static int (*stream_set_off)(void *core);
static int (*stream_connect)(void *core, const stream_text *url, unsigned short, int, const stream_text *);
static int (*stream_control)(void *core, int what);
static void *g_core;
static volatile int g_answered;
static volatile int g_reg_state;   /* 0 idle, 1 register req, 2 release req, 3 done */
static char g_reg_addr[192];
static HANDLE g_reg_done;

static void on_stream_nothing(void *me) { (void)me; }
static void on_stream_status(void *me, int status, const void *data, unsigned len)
{
  (void)me; (void)data; (void)len;
  LOG("[net] framework says %d (0 is yes)", status);
  g_answered = 1;
}
static void *const g_stream_vtable[4] = {
  (void *)on_stream_nothing, (void *)on_stream_nothing,
  (void *)on_stream_status,  (void *)on_stream_nothing
};
static const stream_callback g_stream_callback = { g_stream_vtable };

static void register_host(const char *address)
{
  static const stream_text none = { "", 0 };
  stream_text url;
  int on, a = 0, b = 0;
  url.p = address;
  url.n = (unsigned)vu_str_len(address);
  g_answered = 0;
  if (!stream_control) {
    HANDLE m = LoadLibraryW(L"QtVictoriaIF.dll");
    if (!m) { LOG("[net] no QtVictoriaIF.dll, error %u", (unsigned)GetLastError()); return; }
    stream_instance = (void *(*)(void))GetProcAddressW(m, L"?GetInstance@QVICIFStreamCore@@SAPAV1@XZ");
    stream_set_on = (int (*)(void *, const stream_callback *, unsigned short))GetProcAddressW(m, L"?SetOnEventCallback@QVICIFStreamCore@@QAA_NPAVAbstractQVICIFStreamCoreCallback@@G@Z");
    stream_set_off = (int (*)(void *))GetProcAddressW(m, L"?SetOffEventCallback@QVICIFStreamCore@@QAA_NXZ");
    stream_connect = (int (*)(void *, const stream_text *, unsigned short, int, const stream_text *))GetProcAddressW(m, L"?RequestStreamConnection@QVICIFStreamCore@@QBA?AW4QVICIF_RES_TYPE@1@UQVICIF_Common_String@@GW4QVICIF_STREAM_TYPE@1@0@Z");
    if (stream_instance && stream_set_on && stream_set_off && stream_connect)
      stream_control = (int (*)(void *, int))GetProcAddressW(m, L"?RequestStreamControl@QVICIFStreamCore@@QBA?AW4QVICIF_RES_TYPE@1@W4QVICIF_CONTROL_TYPE@1@@Z");
    if (!stream_control) { LOG("[net] QtVictoriaIF.dll lacks a function"); return; }
  }
  g_core = stream_instance();
  if (!g_core) { LOG("[net] no StreamCore"); return; }
  on = stream_set_on(g_core, &g_stream_callback, 100) & 0xff;
  if (!on) g_core = 0;
  else if ((a = stream_connect(g_core, &url, 1, 0, &none)) == 1) b = stream_control(g_core, 0);
  LOG("[net] host registered: %d %d %d (1 1 1 is good)", on, a, b);
}

static void give_host_back(void)
{
  if (!g_core) return;
  stream_control(g_core, 1);
  stream_set_off(g_core);
  g_core = 0;
}

void net_init_main(void)
{
  if (!g_reg_done) g_reg_done = CreateEventW(0, FALSE, FALSE, 0);
}

void net_main_poll(void)
{
  int s = __atomic_load_n(&g_reg_state, __ATOMIC_ACQUIRE);
  if (s == 1) {
    register_host(g_reg_addr);
    __atomic_store_n(&g_reg_state, 3, __ATOMIC_RELEASE);
    if (g_reg_done) EventModify(g_reg_done, EVENT_SET);
  } else if (s == 2) {
    give_host_back();
    __atomic_store_n(&g_reg_state, 3, __ATOMIC_RELEASE);
    if (g_reg_done) EventModify(g_reg_done, EVENT_SET);
  }
}

static void host_acquire(const char *address)
{
  int i;
  if (!g_reg_done) return;
  vu_str_copy(g_reg_addr, sizeof g_reg_addr, address);
  __atomic_store_n(&g_reg_state, 1, __ATOMIC_RELEASE);
  WaitForSingleObject(g_reg_done, 1000);
  for (i = 0; i < 40 && g_core && !g_answered; i++) Sleep(50);
}

static void host_release(void)
{
  if (!g_reg_done) return;
  __atomic_store_n(&g_reg_state, 2, __ATOMIC_RELEASE);
  WaitForSingleObject(g_reg_done, 500);
}

typedef struct { unsigned a; unsigned short b, c; BYTE d[8]; } fw_guid;
typedef struct { unsigned type; union { unsigned u; const void *p; } v; } fw_value;
typedef struct { fw_guid field; unsigned match; fw_value value; } fw_condition;
typedef struct { fw_guid key; const wchar_t *name, *text; unsigned flags, wait, pid; const void *sid; const wchar_t *user; BOOL kernel; } fw_session;
typedef struct { fw_guid key; const wchar_t *name, *text; unsigned flags; const void *provider; unsigned blob[2]; unsigned short weight, pad; } fw_sublayer;
typedef struct {
  fw_guid key; const wchar_t *name, *text; unsigned flags; const void *provider; unsigned blob[2];
  fw_guid layer, sublayer; fw_value weight; unsigned nconditions; fw_condition *conditions; unsigned action; fw_guid callout;
  unsigned pad, context[4]; void *reserved; unsigned pad2, id[2]; fw_value effective;
} fw_filter;
_Static_assert(sizeof(fw_condition) == 28 && sizeof(fw_session) == 48 && sizeof(fw_sublayer) == 44 && sizeof(fw_filter) == 152, "fwpmtypes.h");

static const fw_guid FW_LAYER_CONNECT_V4 = { 0xc38d57d1, 0x05a7, 0x4c33, { 0x90, 0x4f, 0x7f, 0xbc, 0xee, 0xe6, 0x0e, 0x82 } };
static const fw_guid FW_PROTOCOL         = { 0x3971ef2b, 0x623e, 0x4f9a, { 0x8c, 0xb1, 0x6e, 0x79, 0xb8, 0x06, 0xb9, 0xa7 } };
static const fw_guid FW_REMOTE_PORT      = { 0xc35a604d, 0xd22b, 0x4e1a, { 0x91, 0xb4, 0x68, 0xf6, 0x74, 0xee, 0x67, 0x4b } };
static const fw_guid FW_OUR_SUBLAYER     = { 0x8f3a41c2, 0x7b91, 0x4e64, { 0x92, 0x18, 0x5c, 0x0d, 0xa7, 0x3b, 0xe1, 0x4f } };

static void open_firewall(void)
{
  static const struct { unsigned protocol, port; } RULE[3] = { { 6, 443 }, { 6, 80 }, { 17, 53 } };
  static const unsigned HIGHEST[2] = { 0xffffffffu, 0xffffffffu };
  static HANDLE engine;
  HANDLE m, e = 0;
  DWORD (*engine_open)(const wchar_t *, unsigned, void *, const fw_session *, HANDLE *);
  DWORD (*sublayer_add)(HANDLE, const fw_sublayer *, void *);
  DWORD (*filter_add)(HANDLE, const fw_filter *, void *, unsigned *);
  fw_session session;
  fw_sublayer layer;
  DWORD r;
  int i;
  if (engine) return;
  m = LoadLibraryW(L"fwpuclnt.dll");
  engine_open = m ? (DWORD (*)(const wchar_t *, unsigned, void *, const fw_session *, HANDLE *))GetProcAddressW(m, L"FwpmEngineOpen0") : 0;
  sublayer_add = m ? (DWORD (*)(HANDLE, const fw_sublayer *, void *))GetProcAddressW(m, L"FwpmSubLayerAdd0") : 0;
  filter_add = m ? (DWORD (*)(HANDLE, const fw_filter *, void *, unsigned *))GetProcAddressW(m, L"FwpmFilterAdd0") : 0;
  if (!engine_open || !sublayer_add || !filter_add) { LOG("[net] no firewall functions"); return; }
  memset(&session, 0, sizeof session);
  session.name = FW_APP_NAME; session.text = FW_APP_NAME; session.flags = 1;
  r = engine_open(0, 10, 0, &session, &e);
  if (r) { LOG("[net] firewall cannot be opened: %x", (unsigned)r); return; }
  memset(&layer, 0, sizeof layer);
  layer.key = FW_OUR_SUBLAYER; layer.name = FW_APP_NAME; layer.text = FW_APP_NAME; layer.weight = 0xffff;
  r = sublayer_add(e, &layer, 0);
  LOG("[net] firewall layer: %x (0 is good)", (unsigned)r);
  for (i = 0; i < 3; i++) {
    unsigned id[2] = { 0, 0 };
    fw_condition when[2];
    fw_filter f;
    memset(when, 0, sizeof when);
    when[0].field = FW_PROTOCOL;    when[0].value.type = 1; when[0].value.v.u = RULE[i].protocol;
    when[1].field = FW_REMOTE_PORT; when[1].value.type = 2; when[1].value.v.u = RULE[i].port;
    memset(&f, 0, sizeof f);
    f.name = FW_APP_NAME; f.text = FW_APP_NAME;
    f.layer = FW_LAYER_CONNECT_V4; f.sublayer = FW_OUR_SUBLAYER;
    f.weight.type = 4; f.weight.v.p = HIGHEST;
    f.nconditions = 2; f.conditions = when;
    f.action = 0x1002;   /* permit */
    f.flags = 8;         /* hard permit: without it connect still gives 10013 */
    r = filter_add(e, &f, 0, id);
    LOG("[net] firewall opened for port %u: %x (0 is good)", RULE[i].port, (unsigned)r);
  }
  engine = e;
}

static int sock_init(void)
{
  static unsigned char wsa[1024];
  HANDLE w;
  if (sock_init_done) return n.ok;
  sock_init_done = 1;
  w = dll_load("ws2.dll");
  if (!w) return 0;
  n.startup = dll_function(w, "WSAStartup");
  n.error = dll_function(w, "WSAGetLastError");
  n.socket = dll_function(w, "socket");
  n.connect = dll_function(w, "connect");
  n.send = dll_function(w, "send");
  n.recv = dll_function(w, "recv");
  n.close = dll_function(w, "closesocket");
  n.select = dll_function(w, "select");
  n.option = dll_function(w, "setsockopt");
  n.gethostbyname = dll_function(w, "gethostbyname");
  if (!n.startup || !n.socket || !n.connect || !n.send || !n.recv || !n.close || !n.select || !n.gethostbyname) {
    LOGE("[net] ws2.dll lacks the functions needed");
    return 0;
  }
  if (n.startup(0x0202, wsa) != 0) { LOGE("[net] WSAStartup failed"); return 0; }
  n.ok = 1;
  return 1;
}

static int parse_ipv4(const char *t, unsigned int *ip)
{
  unsigned int out = 0;
  int i;
  for (i = 0; i < 4; i++) {
    unsigned int v = 0; int d = 0;
    for (; *t >= '0' && *t <= '9'; t++, d++) v = v * 10u + (unsigned int)(*t - '0');
    if (!d || d > 3 || v > 255 || *t != (i < 3 ? '.' : 0)) return 0;
    if (i < 3) t++;
    out |= v << (8 * i);
  }
  if (out == 0) return 0;
  *ip = out;
  return 1;
}

static unsigned short port_bytes(unsigned short p)
{
  return (unsigned short)((p >> 8) | (p << 8));
}

static int wait_fd(unsigned int s, int write, int ms)
{
  fd_set_w set;
  timeval_w tv;
  int i;
  set.count = 1;
  for (i = 0; i < 64; i++) set.s[i] = 0;
  set.s[0] = s;
  tv.tv_sec = ms / 1000; tv.tv_usec = (ms % 1000) * 1000;
  return n.select(0, write ? 0 : &set, write ? &set : 0, 0, &tv) > 0;
}

static int starts_ci(const char *s, const char *end, const char *prefix)
{
  while (*prefix) {
    int a, b;
    if (s >= end) return 0;
    a = (unsigned char)*s++; b = (unsigned char)*prefix++;
    if (a >= 'A' && a <= 'Z') a += 32;
    if (b >= 'A' && b <= 'Z') b += 32;
    if (a != b) return 0;
  }
  return 1;
}

static int has_ci(const char *s, const char *end, const char *needle)
{
  const char *p;
  for (p = s; p < end; p++) if (starts_ci(p, end, needle)) return 1;
  return 0;
}

static int send_all(unsigned int s, const char *p, int len)
{
  int off = 0;
  while (off < len) {
    int k;
    if (!wait_fd(s, 1, 6000)) return -1;
    k = n.send(s, p + off, len - off, 0);
    if (k <= 0) return -1;
    off += k;
  }
  return 0;
}

/* ---- TLS ---- */

typedef struct {
  br_ssl_client_context cc;
  br_x509_minimal_context xc;
  unsigned char ibuf[BR_SSL_BUFSIZE_INPUT];
  unsigned char obuf[BR_SSL_BUFSIZE_OUTPUT];
} tls_state;
static tls_state tls;

/* Days since 0000-03-01, then shift to 0000-01-01 (Howard Hinnant's recipe). */
static uint32_t days_from_civil(int y, int m, int d)
{
  int era, yoe, doy, doe;
  uint32_t yoe32;
  y -= m <= 2;
  era = (y >= 0 ? y : y - 399) / 400;
  yoe = y - era * 400;
  doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  {
    long days = (long)era * 146097L + doe - 719468L;   /* days since 1970-01-01 */
    if (days < 0) days = 0;
    if (days > 200000000L) days = 200000000L;
    yoe32 = (uint32_t)days + 719528u;                  /* January 1st, 0 AD */
  }
  return yoe32;
}

static void tls_time(uint32_t *days, uint32_t *secs)
{
  /* SYSTEMTIME: year, month, day of week, day, hour, minute, second, ms */
  WORD t[8] = { 0 };
  GetSystemTime((void *)t);
  *days = days_from_civil((int)t[0], (int)t[1], (int)t[3]);
  *secs = (uint32_t)t[4] * 3600u + (uint32_t)t[5] * 60u + (uint32_t)t[6];
}

static void get_seed(unsigned char seed[32])
{
  int i;
  DWORD tick = GetTickCount();
  if (!CeGenRandom(32, seed)) {
    for (i = 0; i < 32; i++) seed[i] = (unsigned char)((tick >> ((i & 3) * 8)) ^ (i * 37) ^ (unsigned char)(size_t)&seed);
  }
  for (i = 0; i < 4; i++) seed[i] ^= (unsigned char)(tick >> (i * 8));
}

static const char *br_error_text(int e, char *out, int cap)
{
  if (e == 0) return "TLS connection closed";
  if (e >= BR_ERR_X509_NOT_TRUSTED || (e >= BR_ERR_X509_LIMIT_EXCEEDED && e <= BR_ERR_X509_NOT_TRUSTED))
    vu_fmt(out, cap, "TLS certificate check failed (error %d); check the car's date and time", e);
  else if (e <= BR_ERR_SEND_FATAL_ALERT && e >= BR_ERR_RECV_FATAL_ALERT)
    vu_fmt(out, cap, "TLS alert %d from the server", e - BR_ERR_RECV_FATAL_ALERT);
  else
    vu_fmt(out, cap, "TLS error %d", e);
  return out;
}

static int tls_handshake(unsigned int s, const char *host, char *err, int errcap)
{
  size_t tn = 0;
  const br_x509_trust_anchor *ta = vu_trust_anchors(&tn);
  unsigned char seed[32];
  uint32_t days, secs;
  br_ssl_client_init_full(&tls.cc, &tls.xc, ta, tn);
  tls_time(&days, &secs);
  br_x509_minimal_set_time(&tls.xc, days, secs);
  br_ssl_engine_set_buffers_bidi(&tls.cc.eng, tls.ibuf, sizeof tls.ibuf, tls.obuf, sizeof tls.obuf);
  get_seed(seed);
  br_ssl_engine_inject_entropy(&tls.cc.eng, seed, sizeof seed);
  if (!br_ssl_client_reset(&tls.cc, host, 0)) {
    char t[128];
    vu_str_copy(err, errcap, br_error_text(br_ssl_engine_last_error(&tls.cc.eng), t, sizeof t));
    return -1;
  }
  for (;;) {
    unsigned st = br_ssl_engine_current_state(&tls.cc.eng);
    if (st & BR_SSL_CLOSED) {
      char t[128];
      vu_str_copy(err, errcap, br_error_text(br_ssl_engine_last_error(&tls.cc.eng), t, sizeof t));
      return -1;
    }
    if (st & BR_SSL_SENDREC) {
      size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(&tls.cc.eng, &n);
      if (send_all(s, (const char *)b, (int)n) != 0) { vu_str_copy(err, errcap, "TLS send failed"); return -1; }
      br_ssl_engine_sendrec_ack(&tls.cc.eng, n);
      continue;
    }
    if (st & BR_SSL_SENDAPP) return 0;      /* handshake done */
    if (st & BR_SSL_RECVREC) {
      size_t room;
      unsigned char *b = br_ssl_engine_recvrec_buf(&tls.cc.eng, &room);
      int got;
      if (!wait_fd(s, 0, 10000)) { vu_str_copy(err, errcap, "TLS handshake timeout"); return -1; }
      got = n.recv(s, b, (int)room, 0);
      if (got <= 0) { vu_str_copy(err, errcap, "TLS handshake closed by server"); return -1; }
      br_ssl_engine_recvrec_ack(&tls.cc.eng, (size_t)got);
      continue;
    }
    vu_str_copy(err, errcap, "TLS handshake stalled");
    return -1;
  }
}

static int tls_send(unsigned int s, const char *data, int len, char *err, int errcap)
{
  const unsigned char *p = (const unsigned char *)data;
  int left = len;
  while (left > 0) {
    size_t room; unsigned char *b;
    if (!(br_ssl_engine_current_state(&tls.cc.eng) & BR_SSL_SENDAPP)) {
      vu_str_copy(err, errcap, "TLS not ready to send");
      return -1;
    }
    b = br_ssl_engine_sendapp_buf(&tls.cc.eng, &room);
    if (!b || room == 0) { vu_str_copy(err, errcap, "TLS send buffer full"); return -1; }
    if ((int)room > left) room = (size_t)left;
    memcpy(b, p, room);
    br_ssl_engine_sendapp_ack(&tls.cc.eng, room);
    p += room; left -= (int)room;
    br_ssl_engine_flush(&tls.cc.eng, 0);
    while (br_ssl_engine_current_state(&tls.cc.eng) & BR_SSL_SENDREC) {
      size_t n;
      unsigned char *r = br_ssl_engine_sendrec_buf(&tls.cc.eng, &n);
      if (send_all(s, (const char *)r, (int)n) != 0) { vu_str_copy(err, errcap, "TLS send failed"); return -1; }
      br_ssl_engine_sendrec_ack(&tls.cc.eng, n);
    }
  }
  return 0;
}

/* Read decrypted bytes until the socket closes or the buffer is full. */
static int tls_recv_all(unsigned int s, char *resp, int respcap, char *err, int errcap)
{
  int total = 0;
  for (;;) {
    unsigned st = br_ssl_engine_current_state(&tls.cc.eng);
    if (st & BR_SSL_RECVAPP) {
      size_t n; unsigned char *b = br_ssl_engine_recvapp_buf(&tls.cc.eng, &n);
      int room = respcap - 1 - total, k = (int)n;
      if (room <= 0) { vu_str_copy(err, errcap, "reply too large"); br_ssl_engine_recvapp_ack(&tls.cc.eng, n); break; }
      if (k > room) k = room;
      memcpy(resp + total, b, (size_t)k);
      total += k;
      br_ssl_engine_recvapp_ack(&tls.cc.eng, n);
      continue;
    }
    if (st & BR_SSL_SENDREC) {
      size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(&tls.cc.eng, &n);
      if (send_all(s, (const char *)b, (int)n) != 0) break;
      br_ssl_engine_sendrec_ack(&tls.cc.eng, n);
      continue;
    }
    if (st & BR_SSL_RECVREC) {
      size_t room;
      unsigned char *b = br_ssl_engine_recvrec_buf(&tls.cc.eng, &room);
      int got;
      if (!wait_fd(s, 0, 10000)) { vu_str_copy(err, errcap, "network timeout"); break; }
      got = n.recv(s, b, (int)room, 0);
      if (got <= 0) break;
      br_ssl_engine_recvrec_ack(&tls.cc.eng, (size_t)got);
      continue;
    }
    if (st & BR_SSL_CLOSED) {
      int e = br_ssl_engine_last_error(&tls.cc.eng);
      char t[128];
      if (total == 0 && e != 0) vu_str_copy(err, errcap, br_error_text(e, t, sizeof t));
      break;
    }
    break;
  }
  resp[total] = 0;
  return total;
}

/* Parse an HTTP/1.1 reply in place. Returns body length or -1. */
static int parse_http_reply(char *resp, int total, int *status, int *body_off_out,
                            int *content_len_out, int *chunked_out)
{
  int i, body_off = -1, content_len = -1, chunked = 0;
  char *hs = resp, *he2, *ln;
  char *sp = 0;
  for (i = 0; i + 3 < total; i++) {
    if (resp[i] == '\r' && resp[i + 1] == '\n' && resp[i + 2] == '\r' && resp[i + 3] == '\n') {
      body_off = i + 4; break;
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
      char *q = ln + 15; int v = 0;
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

static int finish_http_reply(char *resp, int total, int body_off, int content_len, int chunked)
{
  int blen = total - body_off, i;
  if (content_len >= 0 && blen > content_len) blen = content_len;
  if (chunked) {
    int rp = body_off, wp = body_off, end = total;
    while (rp < end) {
      int sz = 0, d = 0, ext = 0; char c;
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

/* ---- common connection + request build ---- */

static int tcp_connect(const char *host, unsigned short port, unsigned int *out_s, char *err, int errcap)
{
  unsigned int ip = 0, s;
  hostent_w *he;
  sockaddr_in_w sa;
  if (!sock_init()) { vu_str_copy(err, errcap, "network (ws2.dll) not available"); return -1; }
  open_firewall();
  if (parse_ipv4(host, &ip)) {
    s = n.socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == SOCK_ERR) { vu_str_copy(err, errcap, "socket failed"); return -1; }
    memset(&sa, 0, sizeof sa);
    sa.family = AF_INET; sa.port = port_bytes(port); sa.ip = ip;
    if (n.connect(s, (const void *)&sa, sizeof sa) == 0) { *out_s = s; return 0; }
    LOG("[net] connect %s:%u error %d", host, (unsigned)port, n.error ? n.error() : 0);
    n.close(s);
    vu_str_copy(err, errcap, "server unreachable");
    return -1;
  }
  he = n.gethostbyname(host);
  if (!he || !he->h_addr_list || !he->h_addr_list[0]) {
    vu_str_copy(err, errcap, "server name cannot be resolved");
    return -1;
  }
  for (int i = 0; he->h_addr_list[i]; i++) {
    memcpy(&ip, he->h_addr_list[i], 4);
    s = n.socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == SOCK_ERR) { vu_str_copy(err, errcap, "socket failed"); return -1; }
    memset(&sa, 0, sizeof sa);
    sa.family = AF_INET; sa.port = port_bytes(port); sa.ip = ip;
    if (n.connect(s, (const void *)&sa, sizeof sa) == 0) { *out_s = s; return 0; }
    LOG("[net] connect %s[%d]:%u error %d", host, i + 1, (unsigned)port, n.error ? n.error() : 0);
    n.close(s);
  }
  vu_str_copy(err, errcap, "server unreachable");
  return -1;
}

int net_request(const char *method, const char *url, const char *headers, const char *body,
                char *resp, int respcap, int *status, char *err, int errcap)
{
  char host[128], path[2048];
  const char *p;
  unsigned short port = 80;
  int tls_mode = 0, hi = 0, pi = 0;
  unsigned int s = SOCK_ERR;
  char *req = 0;
  int reqcap, reqlen = 0, total = 0;
  if (status) *status = 0;
  if (err && errcap > 0) err[0] = 0;
  if (!resp || respcap <= 1) return -1;
  resp[0] = 0;
  if (!method || !url) return -1;
  if (vu_str_starts(url, "https://")) { tls_mode = 1; port = 443; p = url + 8; }
  else if (vu_str_starts(url, "http://")) p = url + 7;
  else { vu_str_copy(err, errcap, "URL must start with http:// or https://"); return -1; }
  while (*p && *p != '/' && *p != ':' && *p != '?' && hi < 127) host[hi++] = *p++;
  host[hi] = 0;
  if (*p == ':') {
    int pv = 0, d = 0; p++;
    while (*p >= '0' && *p <= '9') { pv = pv * 10 + (*p - '0'); p++; d++; }
    if (d && pv > 0 && pv < 65536) port = (unsigned short)pv;
  }
  char reg_addr[192];
  if (*p != '/') path[pi++] = '/';
  while (*p && pi < 2047) path[pi++] = *p++;
  path[pi] = 0;
  vu_fmt(reg_addr, sizeof reg_addr, "%s://%s:%u/", tls_mode ? "https" : "http", host, (unsigned)port);
  host_acquire(reg_addr);
  if (tcp_connect(host, port, &s, err, errcap) != 0) { host_release(); return -1; }
  reqcap = 2048 + pi + vu_str_len(headers ? headers : "") + vu_str_len(body ? body : "");
  req = (char *)ihu_alloc((size_t)reqcap);
  if (!req) { vu_str_copy(err, errcap, "out of memory"); n.close(s); host_release(); return -1; }
  {
    vu_buf b;
    vu_buf_init(&b, req, reqcap);
    vu_puts(&b, method); vu_putc(&b, ' '); vu_puts(&b, path); vu_puts(&b, " HTTP/1.1\r\nHost: ");
    vu_puts(&b, host);
    if ((port != 80 && !tls_mode) || (port != 443 && tls_mode)) { vu_putc(&b, ':'); vu_put_int(&b, port); }
    vu_puts(&b, "\r\nConnection: close\r\nAccept: application/json\r\n");
    if (!headers || !vu_str_contains(headers, "User-Agent:"))
      vu_puts(&b, "User-Agent: Mozilla/5.0 (Linux; Android 12; Quest 3) AppleWebKit/537.36\r\n");
    if (headers && *headers) { vu_puts(&b, headers); if (!vu_str_ends(headers, "\n")) vu_puts(&b, "\r\n"); }
    if (body && *body) {
      if (!headers || !vu_str_contains(headers, "Content-Type:"))
        vu_puts(&b, "Content-Type: application/json\r\n");
      vu_puts(&b, "Content-Length: ");
      vu_put_int(&b, vu_str_len(body));
      vu_puts(&b, "\r\n");
    } else if (vu_str_eq(method, "POST")) {
      vu_puts(&b, "Content-Length: 0\r\n");
    }
    vu_puts(&b, "\r\n");
    if (body) vu_puts(&b, body);
    reqlen = b.n;
    if (b.over) { vu_str_copy(err, errcap, "request too large"); b.over = 0; }
  }

  if (tls_mode) {
    int body_off = -1, content_len = -1, chunked = 0, nread;
    if (tls_handshake(s, host, err, errcap) != 0) { ihu_free(req); n.close(s); host_release(); return -1; }
    if (tls_send(s, req, reqlen, err, errcap) != 0) { ihu_free(req); n.close(s); host_release(); return -1; }
    ihu_free(req);
    nread = tls_recv_all(s, resp, respcap, err, errcap);
    n.close(s);
    host_release();
    if (nread <= 0) {
      if (err && !*err) vu_str_copy(err, errcap, "no HTTP reply");
      return -1;
    }
    if (parse_http_reply(resp, nread, status, &body_off, &content_len, &chunked) < 0) {
      if (err && !*err) vu_str_copy(err, errcap, "no HTTP reply");
      return -1;
    }
    return finish_http_reply(resp, nread, body_off, content_len, chunked);
  }

  if (send_all(s, req, reqlen) != 0) {
    vu_str_copy(err, errcap, "send failed");
    ihu_free(req);
    n.close(s);
    host_release();
    return -1;
  }
  ihu_free(req);
  for (;;) {
    int want, got;
    if (!wait_fd(s, 0, 8000)) { if (!err || !*err) vu_str_copy(err, errcap, "network timeout"); break; }
    want = respcap - 1 - total;
    if (want <= 0) { vu_str_copy(err, errcap, "reply too large"); break; }
    if (want > 4096) want = 4096;
    got = n.recv(s, resp + total, want, 0);
    if (got <= 0) break;
    total += got;
    resp[total] = 0;
  }
  n.close(s);
  host_release();
  {
    int body_off = -1, content_len = -1, chunked = 0;
    if (parse_http_reply(resp, total, status, &body_off, &content_len, &chunked) < 0) {
      if (!err || !*err) vu_str_copy(err, errcap, "no HTTP reply");
      return -1;
    }
    return finish_http_reply(resp, total, body_off, content_len, chunked);
  }
}
