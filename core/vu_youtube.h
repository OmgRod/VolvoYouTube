/* vu_youtube.h - YouTube (Innertube) contract shared by all platform builds.
 *
 * The request shapes and parsers follow FourthTube (erievs/FourthTube):
 *   - search:  POST /youtubei/v1/search with the MWEB client
 *   - home:    POST /youtubei/v1/browse with the ANDROID_VR client (browseId FEwhat_to_watch)
 *   - watch:   POST /youtubei/v1/next with the ANDROID_VR client
 *   - streams: POST /youtubei/v1/player with the VISIONOS client (HLS manifest,
 *              H.264 + AAC); ANDROID_VR (muxed itag 18 mp4) is the fallback
 *   - visitor: GET  https://www.youtube.com/sw.js_data
 *   - sign-in: Google OAuth device flow (same public TV client as FourthTube),
 *              tokens stored in data\oauth.txt and sent as Bearer token so
 *              the home feed is personalized
 * No HTML, CSS or JavaScript is rendered. */
#pragma once
#include <stdint.h>
#include "vu_json.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VU_CLIENT_NAME    "VolvoYouTube"
#define VU_CLIENT_VERSION "0.1.0"
#define VU_DEVICE_NAME    "Volvo Sensus"
#define VU_DEVICE_ID      "volvoyoutube-sensus-01"

#define VU_API_KEY "AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8"
#define VU_INNERTUBE_BASE "https://m.youtube.com/youtubei/v1/"
#define VU_VISITOR_URL "https://www.youtube.com/sw.js_data"
#define VU_THUMB_BASE "https://i.ytimg.com/vi/"

/* Google OAuth device flow (public TV client, as used by FourthTube) */
#define VU_OAUTH_CLIENT_ID "652469312169-4lvs9bnhr9lpns9v451j5oivd81vjvu1.apps.googleusercontent.com"
#define VU_OAUTH_CLIENT_SECRET "3fTWrBJI5Uojm1TK7_iJCW5Z"
#define VU_OAUTH_DEVICE_URL "https://www.youtube.com/o/oauth2/device/code"
#define VU_OAUTH_TOKEN_URL "https://www.youtube.com/o/oauth2/token"
#define VU_OAUTH_SCOPE "https://www.googleapis.com/auth/youtube"
#define VU_OAUTH_GRANT_DEVICE "http://oauth.net/grant_type/device/1.0"
#define VU_VISIONOS_UA "Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15"

#define VU_LANG_CAP     8
#define VU_COUNTRY_CAP  8
#define VU_ID_CAP       16
#define VU_TITLE_CAP    256
#define VU_AUTHOR_CAP   128
#define VU_META_CAP     64
#define VU_URL_CAP      2048
#define VU_DESC_CAP     2048
#define VU_TEXT_CAP     512
#define VU_TOKEN_CAP    1024

typedef struct {
  char id[VU_ID_CAP];
  char title[VU_TITLE_CAP];
  char author[VU_AUTHOR_CAP];
  char duration[24];
  char views[VU_META_CAP];
  char date[VU_META_CAP];
  char thumb_url[320];
  char cover[420];
  int is_live;
  int is_channel;
} vu_item;

typedef struct {
  int count;      /* items written */
  int total;      /* server total when known */
  int truncated;  /* more items than the caller's array */
} vu_list;

typedef struct {
  char id[VU_ID_CAP];
  char channel_id[64];
  char title[VU_TITLE_CAP];
  char author[VU_AUTHOR_CAP];
  char views[VU_META_CAP];
  char date[VU_META_CAP];
  char description[VU_DESC_CAP];
  char likes[32];
  char dislikes[32];
  char comments_total[32];
  int64_t duration_ms;
  char playability_status[32];
  char playability_reason[256];
  char video_url[VU_URL_CAP];   /* muxed mp4 stream, empty if none */
  char hls_url[VU_URL_CAP];     /* HLS manifest fallback */
  char quality[32];
  int width, height;
  int is_live;
  int has_stream;
} vu_video;

typedef struct {
  char author[VU_AUTHOR_CAP];
  char text[VU_TEXT_CAP];
  char date[VU_META_CAP];
  char likes[32];
} vu_comment;

typedef struct {
  char url[VU_URL_CAP];
  char name[64];
  char lang[16];
  int is_asr;
} vu_caption_track;

typedef struct {
  int start_ms;
  int dur_ms;
  char text[256];
} vu_caption_cue;

/* ---- URLs and request bodies ---- */
int vu_innertube_url(char *out, int cap, const char *api_name);
int vu_visitor_headers(char *out, int cap);
int vu_req_search(char *out, int cap, const char *query, const char *lang, const char *country);
int vu_req_search_cont(char *out, int cap, const char *token, const char *lang, const char *country);
int vu_req_home(char *out, int cap, const char *lang, const char *country);
int vu_req_home_visitor(char *out, int cap, const char *lang, const char *country, const char *visitor);
int vu_req_browse_cont(char *out, int cap, const char *token, const char *lang, const char *country,
                       const char *visitor);
int vu_req_channel(char *out, int cap, const char *channel_id, const char *lang, const char *country,
                   const char *visitor);
int vu_req_next(char *out, int cap, const char *video_id, const char *lang, const char *country,
                const char *visitor, int for_comments);
int vu_req_comments(char *out, int cap, const char *token, const char *lang, const char *country,
                    const char *visitor);
int vu_req_player(char *out, int cap, const char *video_id, const char *lang, const char *country,
                  const char *visitor);
int vu_req_player_visionos(char *out, int cap, const char *video_id, const char *lang, const char *country,
                           const char *visitor);
int vu_req_thumbnail(char *out, int cap, const char *video_id, const char *quality);

/* ---- parsers ---- */
int vu_parse_visitor(const vu_json *j, char *out, int cap);
int vu_parse_continuation(const vu_json *j, char *out, int cap);
int vu_parse_search(const vu_json *j, vu_item *out, int max_items, vu_list *info);
int vu_parse_home(const vu_json *j, vu_item *out, int max_items, vu_list *info);
int vu_parse_next(const vu_json *j, vu_video *video, vu_item *suggestions, int max_suggestions,
                  int *suggestion_count, char *comment_token, int comment_cap);
int vu_parse_player(const vu_json *j, vu_video *video);
int vu_parse_comments(const vu_json *j, vu_comment *out, int max_comments, int *count,
                      char *next_token, int next_cap);
int vu_parse_captions(const vu_json *j, vu_caption_track *out, int max_tracks);
int vu_parse_json3_cues(const vu_json *j, vu_caption_cue *out, int max_cues);

/* ---- small helpers shared with hosts ---- */
int vu_format_ms(char *out, int cap, int64_t ms);
int vu_format_ticks(char *out, int cap, int64_t ticks);
int vu_video_id_valid(const char *id);

#ifdef __cplusplus
}
#endif
