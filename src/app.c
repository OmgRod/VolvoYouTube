/* app.c - the Sensus worker thread: YouTube Innertube calls, bounded lists,
 * thumbnail cache, Google device-code sign-in and a simulated playback clock.
 * The Sensus build does not decode video; the Windows build uses the same
 * core and plays the stream via Qt Multimedia. See docs/VERIFY_ON_CAR.md. */
#include "unit.h"
#include "settings.h"
#include "cache.h"
#include "app.h"
#include "../ihu/thread.h"

#define LIST_MAX 40
#define SUG_MAX 20
#define COMMENT_MAX 12
#define HIST_MAX 20
#define RESP_CAP 1400000
#define STR_CAP  1400000
#define NODE_CAP 36000
#define IMG_CAP  200000
#ifdef VU_IHU
#define LOG_PATH_TEXT "/HDD3/homebrew/logs/VolvoYouTube/VolvoYouTube.log"
#else
#define LOG_PATH_TEXT "build/sensus_sim_data/VolvoYouTube.log"
extern void sim_open_url(const char *url);
extern int sim_proxy_register(const char *url, char *out, int cap);
#endif

typedef struct {
  int what, value;
  char server[64], user[64], pass[64], search[256];
} command;

static lock state_lk, queue_lk;
static app_view view;
static command queue[16];
static int qhead, qtail;
static HANDLE wake_event;
static HANDLE worker_thread;
static volatile int stopping;

static vu_item list[LIST_MAX], suggestions[SUG_MAX], history[HIST_MAX];
static int list_n, sug_n, hist_n, selected = -1;
static vu_video current;
static vu_comment comments[COMMENT_MAX];
static int comment_n;
static char visitor[1024];
static char home_cont[VU_TOKEN_CAP], search_cont[VU_TOKEN_CAP];
static char comment_token[VU_TOKEN_CAP];
static int connected, playing, paused;
static int64_t pos_ticks, dur_ticks;
static DWORD last_tick;
static int home_mode;                 /* 0 home, 3 search, 4 history */
static char *resp_buf, *img_buf, *json_strs;
static vu_jval *json_nodes;
static char proxy_url[256];
#define CAPTION_TRACK_MAX 8
#define CAPTION_CUE_MAX 2000
static vu_caption_track cap_tracks[CAPTION_TRACK_MAX];
static int cap_track_n, cap_index = -1, cap_cue_n;
static vu_caption_cue *cap_cues;

/* Google sign-in (OAuth device flow); tokens stay in data\oauth.txt */
static char oauth_access[1024], oauth_refresh_tok[512];
static int signed_in, signin_active;
static char signin_device[512], signin_code[32], signin_url[128], auth_error[160];
static int signin_interval = 5;
static DWORD signin_next_poll, signin_expire;
static DWORD oauth_deadline;
static int oauth_refreshed;

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static void set_status(const char *s)
{
  lock_in(&state_lk);
  vu_str_copy(view.status, sizeof view.status, s);
  lock_out(&state_lk);
}

static void set_warning(const char *s)
{
  lock_in(&state_lk);
  vu_str_copy(view.warning, sizeof view.warning, s);
  lock_out(&state_lk);
}

static void update_player_json(void);

static void data_path(wchar_t *out, int cap, const wchar_t *name)
{
  int n = 0;
  const wchar_t *p = g_data;
  while (p && *p && n < cap - 32) out[n++] = *p++;
  while (name && *name && n < cap - 1) out[n++] = *name++;
  out[n] = 0;
}

static void update_settings_json(void)
{
  vu_buf b;
  lock_in(&state_lk);
  vu_buf_init(&b, view.settings_json, sizeof view.settings_json);
  vu_puts(&b, "{\"cacheKb\":"); vu_put_int(&b, cache_total() / 1024);
  vu_puts(&b, ",\"connected\":"); vu_put_int(&b, connected);
  vu_puts(&b, ",\"lang\":"); vu_put_json_string(&b, g_set.lang);
  vu_puts(&b, ",\"country\":"); vu_put_json_string(&b, g_set.country);
  vu_puts(&b, ",\"history\":"); vu_put_int(&b, hist_n);
  vu_puts(&b, ",\"logPath\":"); vu_put_json_string(&b, LOG_PATH_TEXT);
  vu_puts(&b, ",\"signedIn\":"); vu_put_int(&b, signed_in ? 1 : 0);
  vu_puts(&b, ",\"signinActive\":"); vu_put_int(&b, signin_active ? 1 : 0);
  vu_puts(&b, ",\"signinCode\":"); vu_put_json_string(&b, signin_active ? signin_code : "");
  vu_puts(&b, ",\"signinUrl\":"); vu_put_json_string(&b, signin_active ? signin_url : "");
  vu_puts(&b, ",\"authError\":"); vu_put_json_string(&b, auth_error);
  vu_puts(&b, ",\"storageText\":\"\",\"downloads\":0,\"downloadsSize\":\"\"}");
  view.connected = connected;
  lock_out(&state_lk);
}

static void refresh_log(void)
{
  char tail[2800];
  log_tail(tail, sizeof tail);
  lock_in(&state_lk);
  vu_str_copy(view.log_text, sizeof view.log_text, tail);
  lock_out(&state_lk);
}

/* ------------------------------------------------------------------ */
/* Google sign-in (device flow)                                        */
/* ------------------------------------------------------------------ */

static void oauth_load(void)
{
  wchar_t path[340];
  HANDLE h;
  static char buf[4096];
  DWORD got = 0;
  char *p, *end;
  oauth_access[0] = 0; oauth_refresh_tok[0] = 0;
  data_path(path, 340, L"oauth.txt");
  h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) { signed_in = 0; return; }
  ReadFile(h, buf, sizeof buf - 1, &got, 0);
  CloseHandle(h);
  buf[got] = 0;
  p = buf; end = buf + got;
  while (p < end) {
    char *line = p, *nl = p, *next, *eq = 0, *q;
    while (nl < end && *nl != '\n' && *nl != '\r') nl++;
    next = nl;
    while (next < end && (*next == '\n' || *next == '\r')) next++;
    if (nl < end) *nl = 0;
    for (q = line; q < nl; q++) if (*q == '=') { eq = q; break; }
    if (eq) {
      *eq = 0;
      if (vu_str_eq(line, "access_token")) vu_str_copy(oauth_access, sizeof oauth_access, eq + 1);
      else if (vu_str_eq(line, "refresh_token")) vu_str_copy(oauth_refresh_tok, sizeof oauth_refresh_tok, eq + 1);
    }
    p = next;
  }
  signed_in = oauth_refresh_tok[0] != 0 || oauth_access[0] != 0;
  oauth_refreshed = 0;
}

static void oauth_save(void)
{
  wchar_t path[340];
  HANDLE h;
  char buf[2000];
  DWORD put = 0;
  vu_fmt(buf, sizeof buf, "refresh_token=%s\naccess_token=%s\n", oauth_refresh_tok, oauth_access);
  data_path(path, 340, L"oauth.txt");
  h = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (h != INVALID_HANDLE_VALUE) { WriteFile(h, buf, (DWORD)vu_str_len(buf), &put, 0); CloseHandle(h); }
}

static void oauth_clear(void)
{
  oauth_access[0] = 0; oauth_refresh_tok[0] = 0; signed_in = 0; oauth_refreshed = 0;
  oauth_save();
}

static int oauth_form(const char *url, const char *form, int *status, char *err, int errcap)
{
  return net_request("POST", url, "Content-Type: application/x-www-form-urlencoded\r\n", form,
                     resp_buf, RESP_CAP, status, err, errcap);
}

static int oauth_apply_token(const char *body, int len)
{
  vu_json j;
  const vu_jval *root, *a, *r;
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, body, len)) return 0;
  root = vu_json_root(&j);
  a = vu_obj_get(root, "access_token");
  r = vu_obj_get(root, "refresh_token");
  if (!a || a->type != VU_STR || !a->str[0]) return 0;
  vu_str_copy(oauth_access, sizeof oauth_access, a->str);
  if (r && r->type == VU_STR && r->str[0]) vu_str_copy(oauth_refresh_tok, sizeof oauth_refresh_tok, r->str);
  {
    int64_t sec = vu_int_val(vu_obj_get(root, "expires_in"), 3600);
    if (sec < 300 || sec > 86400) sec = 3600;
    oauth_deadline = GetTickCount() + (DWORD)(sec * 500) + 30000;
  }
  signed_in = 1;
  oauth_refreshed = 1;
  auth_error[0] = 0;
  signin_active = 0;
  signin_code[0] = 0;
  oauth_save();
  LOG("[auth] token stored");
  return 1;
}

static int oauth_refresh(void)
{
  char enc[600], body[1024], err[120];
  int st = 0, n;
  if (!oauth_refresh_tok[0]) { signed_in = 0; return 0; }
  vu_url_encode(enc, sizeof enc, oauth_refresh_tok);
  vu_fmt(body, sizeof body, "client_id=%s&client_secret=%s&refresh_token=%s&grant_type=refresh_token",
         VU_OAUTH_CLIENT_ID, VU_OAUTH_CLIENT_SECRET, enc);
  n = oauth_form(VU_OAUTH_TOKEN_URL, body, &st, err, sizeof err);
  if (n > 0 && st == 200 && oauth_apply_token(resp_buf, n)) {
    LOG("[auth] access token refreshed");
    return 1;
  }
  {
    char ecode[64];
    ecode[0] = 0;
    { /* oauth_apply_token parsed a bad reply; check error again */
      vu_json j;
      vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
      if (n > 0 && vu_json_parse(&j, resp_buf, n)) {
        const vu_jval *x = vu_obj_get(vu_json_root(&j), "error");
        if (x && x->type == VU_STR) vu_str_copy(ecode, sizeof ecode, x->str);
      }
    }
    if (st == 400 || st == 401 || vu_str_eq(ecode, "invalid_grant")) {
      vu_str_copy(auth_error, sizeof auth_error, "Google sign-in expired. Sign in again.");
      oauth_clear();
    }
  }
  LOG("[auth] refresh failed (%d)", st);
  return 0;
}

static void oauth_start(void)
{
  char scope[160], body[768], err[120];
  int st = 0, n;
  vu_json j;
  const vu_jval *root, *d, *u, *v, *iv, *ex;
  auth_error[0] = 0;
  vu_url_encode(scope, sizeof scope, VU_OAUTH_SCOPE);
  vu_fmt(body, sizeof body, "client_id=%s&scope=%s&device_id=%s&device_model=Volvo%%20Sensus",
         VU_OAUTH_CLIENT_ID, scope, "volvoyoutube-sensus-01");
  n = oauth_form(VU_OAUTH_DEVICE_URL, body, &st, err, sizeof err);
  if (n <= 0 || st != 200) {
    vu_fmt(auth_error, sizeof auth_error, "Could not start sign-in: %s", n < 0 ? err : "server error");
    LOG("[auth] device code failed: %s", auth_error);
    return;
  }
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, resp_buf, n)) { vu_str_copy(auth_error, sizeof auth_error, "Bad sign-in reply"); return; }
  root = vu_json_root(&j);
  d = vu_obj_get(root, "device_code");
  u = vu_obj_get(root, "user_code");
  v = vu_obj_get(root, "verification_url");
  iv = vu_obj_get(root, "interval");
  ex = vu_obj_get(root, "expires_in");
  if (!d || d->type != VU_STR || !d->str[0] || !u || u->type != VU_STR) {
    vu_str_copy(auth_error, sizeof auth_error, "Bad sign-in reply");
    return;
  }
  vu_str_copy(signin_device, sizeof signin_device, d->str);
  vu_str_copy(signin_code, sizeof signin_code, u->str);
  vu_str_copy(signin_url, sizeof signin_url, v && v->type == VU_STR && v->str[0] ? v->str : "https://www.google.com/device");
  {
    int64_t sec = vu_int_val(iv, 5);
    signin_interval = (sec >= 5 && sec <= 60) ? (int)sec : 5;
    sec = vu_int_val(ex, 1800);
    if (sec < 60 || sec > 7200) sec = 1800;
    signin_expire = GetTickCount() + (DWORD)(sec * 1000);
  }
  signin_next_poll = GetTickCount();
  signin_active = 1;
  LOG("[auth] device sign-in started, code %s", signin_code);
  {
    char m[220];
    vu_fmt(m, sizeof m, "Sign in: open %s and enter code %s", signin_url, signin_code);
    set_status(m);
  }
}

static void oauth_cancel(void)
{
  signin_active = 0;
  signin_device[0] = 0; signin_code[0] = 0; signin_url[0] = 0; auth_error[0] = 0;
  set_status("Sign-in cancelled");
}

static int oauth_poll(void)
{
  char enc[700], body[1200], err[120];
  int st = 0, n;
  DWORD now = GetTickCount();
  if (!signin_active) return 0;
  if ((int)(now - signin_expire) > 0) {
    signin_active = 0; signin_code[0] = 0;
    vu_str_copy(auth_error, sizeof auth_error, "Sign-in code expired. Try again.");
    set_status(auth_error);
    return 0;
  }
  vu_url_encode(enc, sizeof enc, signin_device);
  vu_fmt(body, sizeof body, "client_id=%s&client_secret=%s&code=%s&grant_type=%s",
         VU_OAUTH_CLIENT_ID, VU_OAUTH_CLIENT_SECRET, enc, VU_OAUTH_GRANT_DEVICE);
  n = oauth_form(VU_OAUTH_TOKEN_URL, body, &st, err, sizeof err);
  signin_next_poll = GetTickCount() + (DWORD)signin_interval * 1000;
  if (n > 0 && st == 200 && oauth_apply_token(resp_buf, n)) {
    LOG("[auth] sign-in complete");
    set_status("Signed in. Loading your recommendations...");
    return 1;
  }
  {
    const char *e = "";
    char ecode[64];
    vu_json j;
    ecode[0] = 0;
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (n > 0 && vu_json_parse(&j, resp_buf, n)) {
      const vu_jval *x = vu_obj_get(vu_json_root(&j), "error");
      if (x && x->type == VU_STR) { vu_str_copy(ecode, sizeof ecode, x->str); e = ecode; }
    }
    /* Google answers 200 with error=authorization_pending while the user has
     * not entered the code yet. */
    if (vu_str_eq(e, "authorization_pending")) return 0;
    if (vu_str_eq(e, "slow_down")) { signin_interval += 5; return 0; }
    if (st == 428) return 0;
    if (!e[0] && (st == 200 || st == 400)) return 0;
    signin_active = 0; signin_code[0] = 0;
    if (vu_str_eq(e, "expired_token")) vu_str_copy(auth_error, sizeof auth_error, "Sign-in code expired. Try again.");
    else if (vu_str_eq(e, "access_denied")) vu_str_copy(auth_error, sizeof auth_error, "Sign-in was denied.");
    else if (n < 0) vu_fmt(auth_error, sizeof auth_error, "Sign-in check failed: %s", err);
    else vu_fmt(auth_error, sizeof auth_error, "Sign-in failed (%s)", e[0] ? e : "error");
    LOG("[auth] sign-in stopped: %s", auth_error);
    return 0;
  }
}

static void set_screen(int s)
{
  int stopped = view.screen == VU_SCREEN_PLAYER && s != VU_SCREEN_PLAYER;
  if (stopped) {
    playing = 0; paused = 0;
    proxy_url[0] = 0;
    cap_track_n = 0; cap_index = -1; cap_cue_n = 0;
  }
  lock_in(&state_lk);
  view.screen = s;
  if (stopped) view.media_seq++;
  lock_out(&state_lk);
  if (stopped) {
    update_player_json();
    set_status("Stopped");
  }
  if (s == VU_SCREEN_SETTINGS) {
    refresh_log();
    update_settings_json();
  }
}

static void update_player_json(void)
{
  char t1[32], t2[32], meta[300], cc_label[32], subtitle[256];
  const char *stream_url;
  int cc_on = 0;
  vu_buf b;
  vu_format_ticks(t1, sizeof t1, pos_ticks);
  vu_format_ticks(t2, sizeof t2, dur_ticks);
#ifdef VU_IHU
  vu_fmt(meta, sizeof meta, "%s%s%s", current.quality[0] ? current.quality : "360p",
         current.is_live ? " | LIVE" : (current.has_stream ? " | mp4 stream" : " | no stream"),
         " | Sensus build plays the clock only; use Windows to watch");
  stream_url = current.video_url[0] ? current.video_url : current.hls_url;
#else
  vu_fmt(meta, sizeof meta, "%s%s%s", current.quality[0] ? current.quality : "HLS",
         current.is_live ? " | LIVE" : "",
    current.has_stream ? (current.video_url[0] ? " | mp4 stream" : " | HLS stream") : " | no stream");
  stream_url = proxy_url[0] ? proxy_url : (current.video_url[0] ? current.video_url : current.hls_url);
#endif
  subtitle[0] = 0;
  vu_str_copy(cc_label, sizeof cc_label, "CC Off");
  if (cap_index >= 0 && cap_index < cap_track_n) {
    vu_fmt(cc_label, sizeof cc_label, "CC %s", cap_tracks[cap_index].name);
    if (cap_cue_n > 0 && cap_cues) {
      int ms = (int)vu_div_small((uint64_t)pos_ticks, 10000, 0);
      int lo = 0, hi = cap_cue_n - 1, found = -1;
      cc_on = 1;
      while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (cap_cues[mid].start_ms <= ms) { found = mid; lo = mid + 1; }
        else hi = mid - 1;
      }
      if (found >= 0 && ms < cap_cues[found].start_ms + cap_cues[found].dur_ms) {
        vu_str_copy(subtitle, sizeof subtitle, cap_cues[found].text);
      }
    }
  }
  lock_in(&state_lk);
  vu_buf_init(&b, view.player_json, sizeof view.player_json);
  vu_puts(&b, "{\"id\":"); vu_put_json_string(&b, current.id);
  vu_puts(&b, ",\"title\":"); vu_put_json_string(&b, current.title);
  vu_puts(&b, ",\"author\":"); vu_put_json_string(&b, current.author);
  vu_puts(&b, ",\"meta\":"); vu_put_json_string(&b, meta);
  vu_puts(&b, ",\"url\":"); vu_put_json_string(&b, stream_url);
  vu_puts(&b, ",\"pos\":"); vu_put_json_string(&b, t1);
  vu_puts(&b, ",\"dur\":"); vu_put_json_string(&b, t2);
  vu_puts(&b, ",\"playing\":"); vu_put_int(&b, playing);
  vu_puts(&b, ",\"paused\":"); vu_put_int(&b, paused);
  vu_puts(&b, ",\"hasStream\":"); vu_put_int(&b, current.has_stream);
  vu_puts(&b, ",\"ccAvailable\":"); vu_put_int(&b, cap_track_n > 0 ? 1 : 0);
  vu_puts(&b, ",\"ccOn\":"); vu_put_int(&b, cc_on);
  vu_puts(&b, ",\"ccLabel\":"); vu_put_json_string(&b, cc_label);
  vu_puts(&b, ",\"subtitle\":"); vu_put_json_string(&b, subtitle);
  vu_putc(&b, '}');
  view.playing = playing; view.paused = paused;
  lock_out(&state_lk);
}

static void encode_item(vu_buf *b, const vu_item *it, int index)
{
  const char *cov = it->cover;
  vu_puts(b, "{\"index\":"); vu_put_int(b, index);
  vu_puts(b, ",\"id\":"); vu_put_json_string(b, it->id);
  vu_puts(b, ",\"title\":"); vu_put_json_string(b, it->title);
  vu_puts(b, ",\"name\":"); vu_put_json_string(b, it->title);
  vu_puts(b, ",\"author\":"); vu_put_json_string(b, it->author);
  vu_puts(b, ",\"duration\":"); vu_put_json_string(b, it->duration);
  vu_puts(b, ",\"views\":"); vu_put_json_string(b, it->views);
  vu_puts(b, ",\"date\":"); vu_put_json_string(b, it->date);
  vu_puts(b, ",\"live\":"); vu_put_int(b, it->is_live ? 1 : 0);
  if (it->is_channel) vu_puts(b, ",\"isChannel\":1");
  if (cov && cov[0]) { vu_puts(b, ",\"cover\":"); vu_put_json_string(b, cov); }
  vu_puts(b, "}");
}

static void update_home_json(void)
{
  vu_buf b;
  int i;
  lock_in(&state_lk);
  vu_buf_init(&b, view.home_json, sizeof view.home_json);
  vu_putc(&b, '[');
  for (i = 0; i < list_n; i++) {
    int save = b.n;
    if (i) vu_putc(&b, ',');
    encode_item(&b, &list[i], i);
    if (b.over || b.n >= b.cap - 4) {
      b.n = save;
      b.over = 0;
      b.p[b.n] = 0;
      break;
    }
  }
  vu_putc(&b, ']');
  lock_out(&state_lk);
}

static void update_detail_json(void)
{
  vu_buf b;
  char dur[32];
  int i;
  vu_format_ms(dur, sizeof dur, current.duration_ms);
  lock_in(&state_lk);
  vu_buf_init(&b, view.detail_json, sizeof view.detail_json);
  vu_puts(&b, "{\"id\":"); vu_put_json_string(&b, current.id);
  vu_puts(&b, ",\"channelId\":"); vu_put_json_string(&b, current.channel_id);
  vu_puts(&b, ",\"title\":"); vu_put_json_string(&b, current.title);
  vu_puts(&b, ",\"author\":"); vu_put_json_string(&b, current.author);
  vu_puts(&b, ",\"views\":"); vu_put_json_string(&b, current.views);
  vu_puts(&b, ",\"date\":"); vu_put_json_string(&b, current.date);
  vu_puts(&b, ",\"duration\":"); vu_put_json_string(&b, dur);
  vu_puts(&b, ",\"quality\":"); vu_put_json_string(&b, current.quality);
  vu_puts(&b, ",\"isLive\":"); vu_put_int(&b, current.is_live ? 1 : 0);
  vu_puts(&b, ",\"hasStream\":"); vu_put_int(&b, current.has_stream ? 1 : 0);
  vu_puts(&b, ",\"playReason\":"); vu_put_json_string(&b, current.playability_reason);
  vu_puts(&b, ",\"likes\":"); vu_put_json_string(&b, current.likes);
  vu_puts(&b, ",\"dislikes\":"); vu_put_json_string(&b, current.dislikes);
  vu_puts(&b, ",\"commentsTotal\":"); vu_put_json_string(&b, current.comments_total);
  vu_puts(&b, ",\"description\":"); vu_put_json_string(&b, current.description);
  vu_puts(&b, ",\"downloaded\":0,\"downloadSize\":\"\"");
  vu_puts(&b, ",\"suggestions\":[");
  for (i = 0; i < sug_n; i++) {
    int save = b.n;
    if (i) vu_putc(&b, ',');
    encode_item(&b, &suggestions[i], i);
    if (b.over || b.n >= b.cap - 64) {
      b.n = save;
      b.over = 0;
      b.p[b.n] = 0;
      break;
    }
  }
  vu_puts(&b, "],\"comments\":[");
  for (i = 0; i < comment_n; i++) {
    int save = b.n;
    if (i) vu_putc(&b, ',');
    vu_puts(&b, "{\"author\":"); vu_put_json_string(&b, comments[i].author);
    vu_puts(&b, ",\"text\":"); vu_put_json_string(&b, comments[i].text);
    vu_puts(&b, ",\"date\":"); vu_put_json_string(&b, comments[i].date);
    vu_puts(&b, ",\"likes\":"); vu_put_json_string(&b, comments[i].likes);
    vu_puts(&b, "}");
    if (b.over || b.n >= b.cap - 8) {
      b.n = save;
      b.over = 0;
      b.p[b.n] = 0;
      break;
    }
  }
  vu_puts(&b, "]}");
  lock_out(&state_lk);
}

/* ------------------------------------------------------------------ */
/* history                                                             */
/* ------------------------------------------------------------------ */

static void history_load(void)
{
  wchar_t path[340];
  HANDLE h;
  static char buf[8192];
  DWORD got = 0;
  char *p, *end;
  hist_n = 0;
  data_path(path, 340, L"history.txt");
  h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
  if (h == INVALID_HANDLE_VALUE) return;
  ReadFile(h, buf, sizeof buf - 1, &got, 0);
  CloseHandle(h);
  buf[got] = 0;
  p = buf;
  end = buf + got;
  while (p < end && hist_n < HIST_MAX) {
    char *line = p, *nl = p, *f[6];
    int nf = 0;
    while (nl < end && *nl != '\n' && *nl != '\r') nl++;
    if (nl > line) {
      char *q = line;
      while (q < nl) {
        f[nf++] = q;
        while (q < nl && *q != '\t') q++;
        if (q < nl) *q++ = 0;
        if (nf >= 6) break;
      }
      if (nf >= 6 && f[0][0]) {
        vu_item *it = &history[hist_n++];
        memset(it, 0, sizeof *it);
        vu_str_copy(it->id, sizeof it->id, f[0]);
        vu_str_copy(it->title, sizeof it->title, f[1]);
        vu_str_copy(it->author, sizeof it->author, f[2]);
        vu_str_copy(it->duration, sizeof it->duration, f[3]);
        vu_str_copy(it->views, sizeof it->views, f[4]);
        vu_str_copy(it->date, sizeof it->date, f[5]);
        vu_req_thumbnail(it->thumb_url, sizeof it->thumb_url, it->id, "mqdefault");
      }
    }
    p = nl;
    while (p < end && (*p == '\n' || *p == '\r')) p++;
  }
}

static void clean_field(char *out, int cap, const char *s)
{
  int n = 0;
  if (!s) s = "";
  for (; *s && n < cap - 1; s++) out[n++] = (*s == '\t' || *s == '\n' || *s == '\r') ? ' ' : *s;
  out[n] = 0;
}

static void history_save(void)
{
  wchar_t path[340];
  HANDLE h;
  vu_buf b;
  char *buf;
  int cap = 12288, i;
  DWORD put = 0;
  buf = (char *)ihu_alloc((size_t)cap);
  if (!buf) return;
  vu_buf_init(&b, buf, cap);
  for (i = 0; i < hist_n; i++) {
    char t[VU_TITLE_CAP], a[VU_AUTHOR_CAP], d[32], v[64], dt[64];
    clean_field(t, sizeof t, history[i].title);
    clean_field(a, sizeof a, history[i].author);
    clean_field(d, sizeof d, history[i].duration);
    clean_field(v, sizeof v, history[i].views);
    clean_field(dt, sizeof dt, history[i].date);
    vu_puts(&b, history[i].id); vu_putc(&b, '\t');
    vu_puts(&b, t); vu_putc(&b, '\t');
    vu_puts(&b, a); vu_putc(&b, '\t');
    vu_puts(&b, d); vu_putc(&b, '\t');
    vu_puts(&b, v); vu_putc(&b, '\t');
    vu_puts(&b, dt); vu_putc(&b, '\n');
  }
  data_path(path, 340, L"history.txt");
  h = CreateFileW(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
  if (h != INVALID_HANDLE_VALUE) {
    WriteFile(h, buf, (DWORD)b.n, &put, 0);
    CloseHandle(h);
  }
  ihu_free(buf);
}

static void history_add(const vu_item *it)
{
  int i, pos = -1;
  if (!it->id[0]) return;
  for (i = 0; i < hist_n; i++) if (vu_str_eq(history[i].id, it->id)) { pos = i; break; }
  if (pos >= 0) {
    vu_item tmp = history[pos];
    for (i = pos; i > 0; i--) history[i] = history[i - 1];
    history[0] = tmp;
  } else {
    if (hist_n >= HIST_MAX) hist_n = HIST_MAX - 1;
    for (i = hist_n; i > 0; i--) history[i] = history[i - 1];
    history[0] = *it;
    hist_n++;
  }
  history_save();
  update_settings_json();
}

/* ------------------------------------------------------------------ */
/* network                                                             */
/* ------------------------------------------------------------------ */

static int parse_json(const char *body, int len)
{
  vu_json j;
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, body, len)) {
    LOG("[json] parse failed, error %d (len %d)", j.err, len);
    return 0;
  }
  return 1;
}

static const vu_json *json_view(void)
{
  /* The parser copies the document root into nodes[0]; callers only use the
   * helpers on that root through the global pools. */
  static vu_json j;
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  j.node_used = 1;
  return &j;
}

static int do_request(const char *method, const char *url, const char *headers, const char *body,
                      char *out, int cap, int *status, char *err, int errcap)
{
  int r = net_request(method, url, headers, body, out, cap, status, err, errcap);
  if (r < 0) LOG("[net] %s %s -> %s", method, url, err);
  else LOG("[net] %s %s -> %d (%d bytes)", method, url, status ? *status : 0, r);
  return r;
}

static int api_post_ex(const char *api, const char *body, int auth, int visionos,
                       char *out, int cap, int *status, char *err, int errcap)
{
  char url[256], hdr[1400];
  int attempt, auth_retried = 0, r = -1;
  vu_innertube_url(url, sizeof url, api);
  for (attempt = 0; attempt < 3; attempt++) {
    hdr[0] = 0;
    if (auth && signed_in) {
      if (!oauth_access[0] || (oauth_refreshed && (int)(GetTickCount() - oauth_deadline) > 0)) oauth_refresh();
      if (oauth_access[0]) vu_fmt(hdr, sizeof hdr, "Authorization: Bearer %s\r\n", oauth_access);
    }
    if (visionos && vu_str_len(hdr) < (int)sizeof hdr - 260) {
      int hl = vu_str_len(hdr);
      vu_fmt(hdr + hl, (int)sizeof hdr - hl, "User-Agent: %s\r\n", VU_VISIONOS_UA);
    }
    r = do_request("POST", url, hdr, body, out, cap, status, err, errcap);
    if (r >= 0 && status && *status >= 400) {
      char excerpt[241];
      vu_str_copy(excerpt, sizeof excerpt, out);
      LOG("[yt] %s HTTP %d request=%d auth=%d: %s", api, *status,
          vu_str_len(body), auth && signed_in, excerpt);
    }
    if (r >= 0 && status && *status == 401 && auth && signed_in && !auth_retried) {
      auth_retried = 1;
      if (oauth_refresh()) { attempt--; continue; }
    }
    if (r >= 0 && status && attempt < 2 &&
        (*status == 411 || *status == 429 || *status >= 500)) {
      Sleep((DWORD)(250u << attempt));
      continue;
    }
    break;
  }
  return r;
}

static int api_post(const char *api, const char *body, char *out, int cap, int *status, char *err, int errcap)
{
  return api_post_ex(api, body, 1, 0, out, cap, status, err, errcap);
}

static int ensure_visitor(void)
{
  char err[120];
  int st = 0, n;
  if (g_set.visitor[0]) { vu_str_copy(visitor, sizeof visitor, g_set.visitor); return 1; }
  if (visitor[0]) return 1;
  {
    char hdr[256];
    vu_visitor_headers(hdr, sizeof hdr);
    n = do_request("GET", VU_VISITOR_URL, hdr, 0, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n > 0 && st == 200) {
      char *p = resp_buf;
      if (vu_str_starts(p, ")]}'")) p += 4;
      if (*p == '\n' || *p == '\r') p++;
      if (parse_json(p, n - (int)(p - resp_buf)) &&
          vu_parse_visitor(json_view(), visitor, sizeof visitor)) {
        vu_str_copy(g_set.visitor, sizeof g_set.visitor, visitor);
        settings_save();
        LOG("[yt] visitor data stored");
        return 1;
      }
    }
    LOG("[yt] visitor data not available (%d)", st);
  }
  return 0;
}

static int cover_url_for(const char *thumb_url, char *out, int cap)
{
  char url[1024];
  wchar_t wfull[340];
  int i, n = 0;
  out[0] = 0;
  if (!thumb_url || !thumb_url[0]) return 0;
  vu_str_copy(url, sizeof url, thumb_url);
  if (!cache_has(url)) {
    char err[120]; int st = 0;
    int got = do_request("GET", url, "", 0, img_buf, IMG_CAP, &st, err, sizeof err);
    if (got > 0 && st == 200) cache_store(url, img_buf, got);
    else { LOG("[cover] failed: %s", got < 0 ? err : "HTTP error"); return 0; }
  }
  if (!cache_file(url, wfull, 340)) return 0;
  out[n++] = 'f'; out[n++] = 'i'; out[n++] = 'l'; out[n++] = 'e'; out[n++] = ':'; out[n++] = '/'; out[n++] = '/';
  if (wfull[0] != L'\\' && wfull[0] != L'/') out[n++] = '/';
  for (i = 0; wfull[i] && n < cap - 1; i++) {
    wchar_t c = wfull[i];
    if (c == '\\') c = '/';
    if (c == ' ') {
      if (n + 3 >= cap) break;
      out[n++] = '%'; out[n++] = '2'; out[n++] = '0';
    } else out[n++] = (char)(c < 128 ? c : '?');
  }
  out[n] = 0;
  return 1;
}

static void attach_covers(vu_item *items, int count, int limit)
{
  int i, n = count < limit ? count : limit;
  for (i = 0; i < n; i++) {
    if (!items[i].cover[0] && items[i].thumb_url[0])
      cover_url_for(items[i].thumb_url, items[i].cover, sizeof items[i].cover);
  }
}

static void append_unique_items(vu_item *dst, int *dst_n, int max_n, const vu_item *src, int src_n)
{
  int i, k;
  for (i = 0; i < src_n && *dst_n < max_n; i++) {
    int dup = 0;
    for (k = 0; k < *dst_n; k++) {
      if (vu_str_eq(dst[k].id, src[i].id)) { dup = 1; break; }
    }
    if (!dup) dst[(*dst_n)++] = src[i];
  }
}

/* ------------------------------------------------------------------ */
/* YouTube flows (worker thread)                                       */
/* ------------------------------------------------------------------ */

static void load_home(void)
{
  char err[160], body[2048];
  int st = 0, n, pages = 1;
  vu_list info;
  vu_json j;
  list_n = 0; selected = -1; sug_n = 0; comment_n = 0;
  home_cont[0] = 0; search_cont[0] = 0;
  ensure_visitor();
  vu_req_home_visitor(body, sizeof body, g_set.lang, g_set.country, visitor);
  n = api_post("browse", body, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n < 0 || st != 200) {
    connected = 0;
    update_settings_json();
    if (n < 0) set_status(err);
    else {
      char message[128];
      vu_fmt(message, sizeof message, "YouTube returned HTTP %d. Tap Refresh to retry.", st);
      set_status(message);
    }
    update_home_json();
    set_screen(VU_SCREEN_HOME);
    return;
  }
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, resp_buf, n)) {
    set_status("Invalid JSON from YouTube");
    return;
  }
  list_n = vu_parse_home(&j, list, LIST_MAX, &info);
  vu_parse_continuation(&j, home_cont, sizeof home_cont);
  while (home_cont[0] && list_n < 24 && pages < 2) {
    static vu_item more[LIST_MAX];
    int mn;
    vu_req_browse_cont(body, sizeof body, home_cont, g_set.lang, g_set.country, visitor);
    n = api_post("browse", body, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n <= 0 || st != 200) break;
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (!vu_json_parse(&j, resp_buf, n)) break;
    mn = vu_parse_home(&j, more, LIST_MAX, 0);
    append_unique_items(list, &list_n, LIST_MAX, more, mn);
    vu_parse_continuation(&j, home_cont, sizeof home_cont);
    pages++;
  }
  attach_covers(list, list_n, 24);
  connected = 1;
  home_mode = 0;
  set_warning("");
  update_home_json();
  update_settings_json();
  {
    char m[160];
    vu_fmt(m, sizeof m, "Home: %d recommended videos%s", list_n, signed_in ? " (signed in)" : "");
    set_status(m);
  }
  set_screen(VU_SCREEN_HOME);
}

static void do_search(const char *term)
{
  char err[160], body[2048];
  int st = 0, n;
  vu_list info;
  vu_json j;
  list_n = 0; selected = -1;
  home_cont[0] = 0; search_cont[0] = 0;
  vu_req_search(body, sizeof body, term, g_set.lang, g_set.country);
  n = api_post_ex("search", body, 0, 0, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n < 0 || st != 200) {
    connected = 0; update_settings_json();
    if (n < 0) set_status(err);
    else {
      char message[128];
      vu_fmt(message, sizeof message, "Search returned HTTP %d. Try again.", st);
      set_status(message);
    }
    update_home_json();
    set_screen(VU_SCREEN_HOME);
    return;
  }
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, resp_buf, n)) { set_status("Invalid JSON from YouTube"); return; }
  list_n = vu_parse_search(&j, list, LIST_MAX, &info);
  vu_parse_continuation(&j, search_cont, sizeof search_cont);
  attach_covers(list, list_n, 24);
  connected = 1;
  home_mode = 3;
  set_warning("");
  update_home_json();
  update_settings_json();
  {
    char m[192];
    vu_fmt(m, sizeof m, "Search \"%s\": %d videos", term, list_n);
    set_status(m);
  }
  set_screen(VU_SCREEN_HOME);
}

static void show_history(void)
{
  int i;
  home_cont[0] = 0; search_cont[0] = 0;
  list_n = hist_n > LIST_MAX ? LIST_MAX : hist_n;
  for (i = 0; i < list_n; i++) list[i] = history[i];
  attach_covers(list, list_n, 12);
  selected = -1;
  home_mode = 4;
  update_home_json();
  {
    char m[96];
    vu_fmt(m, sizeof m, "History: %d videos", list_n);
    set_status(m);
  }
  set_screen(VU_SCREEN_HOME);
}

static void open_channel(const char *cid, const char *title)
{
  char err[160], body[2048];
  int st = 0, n, i;
  vu_json j;
  if (!cid || !cid[0]) return;
  home_cont[0] = 0; search_cont[0] = 0;
  ensure_visitor();
  vu_req_channel(body, sizeof body, cid, g_set.lang, g_set.country, visitor);
  n = api_post("browse", body, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n < 0 || st != 200) {
    set_status(n < 0 ? err : "Channel failed: server error");
    return;
  }
  vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
  if (!vu_json_parse(&j, resp_buf, n)) { set_status("Invalid JSON from YouTube"); return; }
  list_n = vu_parse_home(&j, list, LIST_MAX, 0);
  for (i = 0; i < list_n; i++) {
    if (!list[i].author[0] && title && title[0]) vu_str_copy(list[i].author, sizeof list[i].author, title);
  }
  attach_covers(list, list_n, 24);
  selected = -1;
  home_mode = 3;
  connected = 1;
  update_home_json();
  update_settings_json();
  {
    char m[192];
    vu_fmt(m, sizeof m, "%s: %d videos", (title && title[0]) ? title : "Channel", list_n);
    set_status(m);
  }
  set_screen(VU_SCREEN_HOME);
}

static void load_more(void)
{
  char err[160], body[2048];
  int st = 0, n, mn, old_n = list_n;
  vu_json j;
  static vu_item more[20];
  if (home_mode == 0 && home_cont[0]) {
    vu_req_browse_cont(body, sizeof body, home_cont, g_set.lang, g_set.country, visitor);
    n = api_post("browse", body, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n <= 0 || st != 200) return;
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (!vu_json_parse(&j, resp_buf, n)) return;
    mn = vu_parse_home(&j, more, 20, 0);
    vu_parse_continuation(&j, home_cont, sizeof home_cont);
    append_unique_items(list, &list_n, LIST_MAX, more, mn);
    if (list_n > old_n) {
      attach_covers(list + old_n, list_n - old_n, list_n - old_n);
      update_home_json();
      {
        char m[96];
        vu_fmt(m, sizeof m, "Home: %d videos", list_n);
        set_status(m);
      }
    }
  } else if (home_mode == 3 && search_cont[0]) {
    vu_req_search_cont(body, sizeof body, search_cont, g_set.lang, g_set.country);
    n = api_post_ex("search", body, 0, 0, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n <= 0 || st != 200) return;
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (!vu_json_parse(&j, resp_buf, n)) return;
    mn = vu_parse_search(&j, more, 20, 0);
    vu_parse_continuation(&j, search_cont, sizeof search_cont);
    append_unique_items(list, &list_n, LIST_MAX, more, mn);
    if (list_n > old_n) {
      attach_covers(list + old_n, list_n - old_n, list_n - old_n);
      update_home_json();
      {
        char m[96];
        vu_fmt(m, sizeof m, "Search: %d videos", list_n);
        set_status(m);
      }
    }
  }
}

static int duration_text_to_ms(const char *s)
{
  int parts[3] = { 0, 0, 0 }, np = 0, cur = 0;
  if (!s) return 0;
  for (; *s; s++) {
    if (*s >= '0' && *s <= '9') cur = cur * 10 + (*s - '0');
    else if (*s == ':') {
      if (np < 2) parts[np++] = cur;
      cur = 0;
    }
  }
  parts[np] = cur;
  if (np == 2) return (int)((parts[0] * 3600 + parts[1] * 60 + parts[2]) * 1000);
  if (np == 1) return (int)((parts[0] * 60 + parts[1]) * 1000);
  return cur * 1000;
}

static void open_video(const vu_item *from_item, const char *id)
{
  char err[160], body[2048], cover[420];
  int st = 0, n, got_meta = 0;
  vu_json j;
  if (from_item && from_item->is_channel) {
    open_channel(from_item->id, from_item->title);
    return;
  }
  memset(&current, 0, sizeof current);
  comment_n = 0; sug_n = 0;
  comment_token[0] = 0;
  if (from_item) {
    vu_str_copy(current.id, sizeof current.id, from_item->id);
    vu_str_copy(current.title, sizeof current.title, from_item->title);
    vu_str_copy(current.author, sizeof current.author, from_item->author);
    vu_str_copy(current.views, sizeof current.views, from_item->views);
    vu_str_copy(current.date, sizeof current.date, from_item->date);
    current.duration_ms = duration_text_to_ms(from_item->duration);
    current.is_live = from_item->is_live;
  } else if (id) {
    vu_str_copy(current.id, sizeof current.id, id);
  }
  if (from_item) history_add(from_item);
  ensure_visitor();
  vu_req_next(body, sizeof body, current.id, g_set.lang, g_set.country, visitor, 0);
  n = api_post("next", body, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n > 0 && st == 200) {
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (vu_json_parse(&j, resp_buf, n)) {
      got_meta = vu_parse_next(&j, &current, suggestions, SUG_MAX, &sug_n, comment_token, sizeof comment_token);
      connected = 1;
    }
  } else {
    LOG("[yt] watch page failed: %s", n < 0 ? err : "server error");
  }
  if (!got_meta) set_warning(n < 0 ? err : "Could not load watch page from YouTube");
  else set_warning("");
  if (comment_token[0]) {
    vu_req_comments(body, sizeof body, comment_token, g_set.lang, g_set.country, visitor);
    n = api_post("next", body, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n > 0 && st == 200) {
      vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
      if (vu_json_parse(&j, resp_buf, n)) {
        char next_tok[VU_TOKEN_CAP];
        vu_parse_comments(&j, comments, COMMENT_MAX, &comment_n, next_tok, sizeof next_tok);
      }
    }
  }
  attach_covers(suggestions, sug_n, 12);
  {
    char thumb[320];
    vu_req_thumbnail(thumb, sizeof thumb, current.id, "mqdefault");
    cover_url_for(thumb, cover, sizeof cover);
    lock_in(&state_lk);
    vu_str_copy(view.cover_url, sizeof view.cover_url, cover);
    lock_out(&state_lk);
  }
  update_detail_json();
  update_settings_json();
  {
    char m[160];
    vu_fmt(m, sizeof m, "%d suggestions | %d comments%s", sug_n, comment_n, cover[0] ? " | thumbnail cached" : "");
    set_status(m);
  }
  set_screen(VU_SCREEN_DETAIL);
}

static void open_from_list(int index)
{
  if (index < 0 || index >= list_n) return;
  selected = index;
  open_video(&list[index], list[index].id);
}

static void select_caption(int index)
{
  char url[VU_URL_CAP + 32], hdr[256], err[120];
  int st = 0, n;
  vu_json j;
  if (index < 0 || index >= cap_track_n) {
    cap_index = -1;
    cap_cue_n = 0;
    update_player_json();
    return;
  }
  cap_index = index;
  cap_cue_n = 0;
  update_player_json();
  vu_fmt(url, sizeof url, "%s%sfmt=json3", cap_tracks[index].url,
         vu_str_contains(cap_tracks[index].url, "?") ? "&" : "?");
  vu_fmt(hdr, sizeof hdr, "User-Agent: %s\r\n", VU_VISIONOS_UA);
  n = do_request("GET", url, hdr, 0, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n > 0 && st == 200 && cap_cues) {
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (vu_json_parse(&j, resp_buf, n)) {
      cap_cue_n = vu_parse_json3_cues(&j, cap_cues, CAPTION_CUE_MAX);
      LOG("[cc] %s: %d cues", cap_tracks[index].lang, cap_cue_n);
    }
  }
  update_player_json();
}

static int pick_default_caption(void)
{
  int i;
  for (i = 0; i < cap_track_n; i++) {
    if (!cap_tracks[i].is_asr && g_set.lang[0] &&
        cap_tracks[i].lang[0] == g_set.lang[0] && cap_tracks[i].lang[1] == g_set.lang[1])
      return i;
  }
  for (i = 0; i < cap_track_n; i++) if (!cap_tracks[i].is_asr) return i;
  return cap_track_n > 0 ? 0 : -1;
}

static void play_current(void)
{
  char err[160], body[2048];
  int st = 0, n;
  vu_json j;
  vu_video tmp;
  if (!current.id[0]) { set_status("No video selected"); return; }
  ensure_visitor();
  tmp = current;
  cap_track_n = 0; cap_index = -1; cap_cue_n = 0;
  proxy_url[0] = 0;
  /* VISIONOS gives an HLS manifest (H.264 + AAC) that googlevideo still
   * serves without a proof-of-origin token; ANDROID_VR is the fallback. */
  vu_req_player_visionos(body, sizeof body, current.id, g_set.lang, g_set.country, visitor);
  n = api_post_ex("player", body, 0, 1, resp_buf, RESP_CAP, &st, err, sizeof err);
  if (n > 0 && st == 200) {
    vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
    if (vu_json_parse(&j, resp_buf, n)) {
      vu_parse_player(&j, &tmp);
      cap_track_n = vu_parse_captions(&j, cap_tracks, CAPTION_TRACK_MAX);
    }
  }
  if (!tmp.has_stream) {
    vu_req_player(body, sizeof body, current.id, g_set.lang, g_set.country, visitor);
    n = api_post_ex("player", body, 1, 0, resp_buf, RESP_CAP, &st, err, sizeof err);
    if (n < 0 || st != 200) {
      set_status(n < 0 ? err : "Player request failed");
    } else {
      vu_json_init(&j, json_nodes, NODE_CAP, json_strs, STR_CAP);
      if (vu_json_parse(&j, resp_buf, n)) {
        vu_parse_player(&j, &tmp);
        if (!cap_track_n) cap_track_n = vu_parse_captions(&j, cap_tracks, CAPTION_TRACK_MAX);
      }
    }
  }
  current = tmp;
  if (current.title[0] == 0) vu_str_copy(current.title, sizeof current.title, "Unknown video");
  pos_ticks = 0;
  dur_ticks = current.duration_ms > 0 ? (int64_t)current.duration_ms * 10000LL : 0;
  if (!current.video_url[0] && !current.hls_url[0]) {
    playing = 0; paused = 0;
    {
      char m[300];
      vu_fmt(m, sizeof m, "Cannot play: %s", current.playability_reason[0] ? current.playability_reason : "no stream available");
      set_status(m);
    }
  } else {
    const char *raw = current.video_url[0] ? current.video_url : current.hls_url;
    playing = 1; paused = 0;
#ifdef VU_IHU
    set_status("Playing (Sensus build: clock only; Windows build decodes video)");
#else
    sim_proxy_register(raw, proxy_url, sizeof proxy_url);
    {
      char m[120];
      vu_fmt(m, sizeof m, "Playing: %s", current.quality[0] ? current.quality : "HLS");
      set_status(m);
    }
#endif
    LOG("[play] %s stream=%s", current.id, raw);
  }
  last_tick = GetTickCount();
  lock_in(&state_lk);
  view.media_seq++;
  lock_out(&state_lk);
  update_player_json();
  update_detail_json();
  set_screen(VU_SCREEN_PLAYER);
#ifndef VU_IHU
  if (playing && cap_track_n > 0) {
    int def_cc = pick_default_caption();
    if (def_cc >= 0) select_caption(def_cc);
  }
#endif
}

/* ------------------------------------------------------------------ */
/* command handling                                                    */
/* ------------------------------------------------------------------ */

static void handle(command *c)
{
  switch (c->what) {
  case VU_CMD_TEST:
    ensure_visitor();
    load_home();
    break;
  case VU_CMD_HOME:
    load_home();
    break;
  case VU_CMD_SEARCH:
    do_search(c->search);
    break;
  case VU_CMD_HISTORY:
    show_history();
    break;
  case VU_CMD_OPEN_ITEM:
    open_from_list(c->value);
    break;
  case VU_CMD_OPEN_SUGGESTION:
    if (c->value >= 0 && c->value < sug_n) open_video(&suggestions[c->value], suggestions[c->value].id);
    break;
  case VU_CMD_BACK:
    if (view.screen == VU_SCREEN_PLAYER) set_screen(VU_SCREEN_DETAIL);
    else if (view.screen == VU_SCREEN_DETAIL) set_screen(VU_SCREEN_HOME);
    else set_screen(VU_SCREEN_HOME);
    break;
  case VU_CMD_PLAY:
    play_current();
    break;
  case VU_CMD_TOGGLE:
    if (playing) {
      paused = !paused;
      last_tick = GetTickCount();
      update_player_json();
    }
    break;
  case VU_CMD_STOP:
    playing = 0; paused = 0;
    proxy_url[0] = 0;
    cap_track_n = 0; cap_index = -1; cap_cue_n = 0;
    lock_in(&state_lk);
    view.media_seq++;
    lock_out(&state_lk);
    update_player_json();
    set_status("Stopped");
    break;
  case VU_CMD_SEEK:
    if (playing) {
      int64_t want = (int64_t)c->value * 10000LL;
      if (want < 0) want = 0;
      if (dur_ticks > 0 && want > dur_ticks) want = dur_ticks;
      pos_ticks = want;
      last_tick = GetTickCount();
      lock_in(&state_lk);
      view.seek_ms = (int64_t)vu_div_small((uint64_t)want, 10000, 0);
      view.seek_seq++;
      lock_out(&state_lk);
      update_player_json();
    }
    break;
  case VU_CMD_CLEAR_CACHE:
    cache_clear();
    update_settings_json();
    set_status("Thumbnail cache cleared");
    break;
  case VU_CMD_SIGN_IN:
    if (signed_in) set_status("Already signed in");
    else oauth_start();
    update_settings_json();
    break;
  case VU_CMD_SIGN_OUT:
    oauth_cancel();
    oauth_clear();
    set_status("Signed out");
    update_settings_json();
    load_home();
    break;
  case VU_CMD_CANCEL_SIGNIN:
    oauth_cancel();
    update_settings_json();
    break;
  case VU_CMD_OPEN_DEVICE:
#ifndef VU_IHU
    sim_open_url(signin_url[0] ? signin_url : "https://www.google.com/device");
#endif
    set_status("Open google.com/device in a browser and enter the code");
    break;
  case VU_CMD_CC:
#ifdef VU_IHU
    set_status("Subtitles are not rendered in the Sensus build");
#else
    if (!cap_track_n) set_status("No subtitles for this video");
    else {
      int nxt = cap_index + 1;
      if (nxt >= cap_track_n) nxt = -1;
      select_caption(nxt);
      if (nxt < 0) set_status("Subtitles off");
      else {
        char m[96];
        vu_fmt(m, sizeof m, "Subtitles: %s", cap_tracks[nxt].name);
        set_status(m);
      }
    }
#endif
    break;
  case VU_CMD_OPEN_CHANNEL:
    open_channel(c->search, current.author[0] ? current.author : "Channel");
    break;
  case VU_CMD_LOAD_MORE:
    load_more();
    break;
  case VU_CMD_REFRESH_LOG:
    refresh_log();
    update_settings_json();
    break;
  case VU_CMD_GOTO:
    set_screen(c->value);
    break;
  case VU_CMD_CLEAR_HISTORY:
    hist_n = 0;
    history_save();
    update_settings_json();
    set_status("History cleared");
    if (home_mode == 4) show_history();
    break;
  case VU_CMD_RETRY:
    load_home();
    break;
  default:
    break;
  }
}

static DWORD worker(void *arg)
{
  (void)arg;
  while (!stopping) {
    DWORD w = WaitForSingleObject(wake_event, 100);
    if (stopping) break;
    if (w == WAIT_OBJECT_0) {
      for (;;) {
        command c;
        int got = 0;
        lock_in(&queue_lk);
        if (qhead != qtail) { c = queue[qhead]; qhead = (qhead + 1) % 16; got = 1; }
        lock_out(&queue_lk);
        if (!got) break;
        handle(&c);
      }
    }
    if (signin_active && (int)(GetTickCount() - signin_next_poll) >= 0) {
      if (oauth_poll()) {
        update_settings_json();
        load_home();
      } else {
        update_settings_json();
      }
    }
#ifdef VU_IHU
    if (playing && !paused) {
      DWORD now = GetTickCount();
      DWORD dt = now - last_tick;
      last_tick = now;
      pos_ticks += (int64_t)dt * 10000LL;
      if (dur_ticks > 0 && pos_ticks >= dur_ticks) {
        pos_ticks = dur_ticks;
        playing = 0; paused = 0;
        set_status("Finished");
      }
      update_player_json();
    }
#endif
  }
  return 0;
}

/* ------------------------------------------------------------------ */
/* start / stop / queue                                                */
/* ------------------------------------------------------------------ */

void app_start(void)
{
  lock_init(&state_lk);
  lock_init(&queue_lk);
  resp_buf = (char *)ihu_alloc(RESP_CAP);
  img_buf = (char *)ihu_alloc(IMG_CAP);
  json_strs = (char *)ihu_alloc(STR_CAP);
  json_nodes = (vu_jval *)ihu_alloc(sizeof(vu_jval) * NODE_CAP);
  cap_cues = (vu_caption_cue *)ihu_alloc(sizeof(vu_caption_cue) * CAPTION_CUE_MAX);
  wake_event = CreateEventW(0, FALSE, FALSE, 0);
  memset(&view, 0, sizeof view);
  view.screen = VU_SCREEN_HOME;
  view.connected = 0;
  vu_str_copy(view.home_json, sizeof view.home_json, "[]");
  vu_str_copy(view.detail_json, sizeof view.detail_json, "{}");
  vu_str_copy(view.player_json, sizeof view.player_json,
             "{\"title\":\"Nothing playing\",\"meta\":\"\",\"url\":\"\",\"pos\":\"0:00\",\"dur\":\"0:00\",\"playing\":0,\"paused\":0}");
  vu_str_copy(view.settings_json, sizeof view.settings_json, "{}");
  oauth_load();
  history_load();
  update_settings_json();
  update_player_json();
  worker_thread = ihu_thread(128 * 1024, worker, 0, 0, 0);
  if (!worker_thread) LOG("[app] worker thread failed to start");
  app_submit(VU_CMD_HOME, 0, 0, 0, 0, 0);
}

void app_stop(void)
{
  stopping = 1;
  if (wake_event) EventModify(wake_event, EVENT_SET);
  if (worker_thread) {
    WaitForSingleObject(worker_thread, 500);
    CloseHandle(worker_thread);
    worker_thread = 0;
  }
  log_flush();
}

void app_submit(int what, int value, const char *server, const char *user, const char *pass, const char *search)
{
  int next;
  lock_in(&queue_lk);
  next = (qtail + 1) % 16;
  if (next != qhead) {
    command *c = &queue[qtail];
    memset(c, 0, sizeof *c);
    c->what = what; c->value = value;
    if (server) vu_str_copy(c->server, sizeof c->server, server);
    if (user) vu_str_copy(c->user, sizeof c->user, user);
    if (pass) vu_str_copy(c->pass, sizeof c->pass, pass);
    if (search) vu_str_copy(c->search, sizeof c->search, search);
    qtail = next;
  }
  lock_out(&queue_lk);
  if (wake_event) EventModify(wake_event, EVENT_SET);
}

void app_view_copy(app_view *out)
{
  lock_in(&state_lk);
  *out = view;
  lock_out(&state_lk);
}

void app_media_progress(int64_t pos_ms, int64_t dur_ms, int finished, const char *err_msg)
{
  int changed = 0;
  if (err_msg && err_msg[0]) {
    playing = 0; paused = 0;
    cap_track_n = 0; cap_index = -1; cap_cue_n = 0;
    lock_in(&state_lk);
    view.media_seq++;
    lock_out(&state_lk);
    set_status(err_msg);
    update_player_json();
    return;
  }
  if (finished) {
    playing = 0; paused = 0;
    cap_track_n = 0; cap_index = -1; cap_cue_n = 0;
    lock_in(&state_lk);
    view.media_seq++;
    lock_out(&state_lk);
    set_status("Finished");
    update_player_json();
    return;
  }
  if (!playing) return;
  if (pos_ms >= 0) {
    pos_ticks = pos_ms * 10000LL;
    changed = 1;
  }
  if (dur_ms > 0) {
    dur_ticks = dur_ms * 10000LL;
    changed = 1;
  }
  if (changed) update_player_json();
}
