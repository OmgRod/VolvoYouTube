/* vu_youtube.c - Innertube request bodies and reply parsing (see vu_youtube.h).
 * Every parser uses the bounded JSON reader in vu_json.c and writes only into
 * caller-provided buffers. */
#include "vu_youtube.h"
#include "vu_util.h"
#include <string.h>

/* ------------------------------------------------------------------ */
/* text helpers                                                        */
/* ------------------------------------------------------------------ */

/* Read a YouTube text object: simpleText, content, runs[].text, or text{} */
static void text_of(const vu_jval *v, char *out, int cap)
{
  vu_buf b;
  const vu_jval *x;
  if (!out || cap <= 0) return;
  out[0] = 0;
  if (!v) return;
  if (v->type == VU_STR) { vu_str_copy(out, cap, v->str); return; }
  if (v->type != VU_OBJ) return;
  x = vu_obj_get(v, "simpleText");
  if (x && x->type == VU_STR) { vu_str_copy(out, cap, x->str); return; }
  x = vu_obj_get(v, "content");
  if (x && x->type == VU_STR) { vu_str_copy(out, cap, x->str); return; }
  x = vu_obj_get(v, "runs");
  if (x && x->type == VU_ARR) {
    vu_buf_init(&b, out, cap);
    for (const vu_jval *r = x->child; r; r = r->next) {
      const vu_jval *t = vu_obj_get(r, "text");
      if (t && t->type == VU_STR) vu_puts(&b, t->str);
    }
    return;
  }
  x = vu_obj_get(v, "text");
  if (x) text_of(x, out, cap);
}

static int has_substr(const char *s, const char *needle)
{
  int nl = vu_str_len(needle), i;
  if (nl == 0) return 1;
  for (; s && *s; s++) {
    for (i = 0; i < nl; i++) if (s[i] != needle[i]) break;
    if (i == nl) return 1;
  }
  return 0;
}

/* ------------------------------------------------------------------ */
/* URLs and request bodies                                             */
/* ------------------------------------------------------------------ */

int vu_innertube_url(char *out, int cap, const char *api_name)
{
  return vu_fmt(out, cap, "%s%s?key=%s&prettyPrint=false", VU_INNERTUBE_BASE, api_name ? api_name : "", VU_API_KEY) < cap;
}

int vu_visitor_headers(char *out, int cap)
{
  return vu_fmt(out, cap, "Origin: https://www.youtube.com\r\nReferer: https://www.youtube.com/\r\nAccept-Language: en;q=0.9\r\n") < cap;
}

static void put_vr_client(vu_buf *b, const char *lang, const char *country, const char *visitor)
{
  vu_puts(b, "{\"hl\":");
  vu_put_json_string(b, lang && *lang ? lang : "en");
  vu_puts(b, ",\"gl\":");
  vu_put_json_string(b, country && *country ? country : "US");
  vu_puts(b, ",\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.65.10\",\"deviceMake\":\"Oculus\","
             "\"deviceModel\":\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"14\",\"androidSdkVersion\":\"34\"");
  if (visitor && *visitor) {
    vu_puts(b, ",\"visitorData\":");
    vu_put_json_string(b, visitor);
  }
  vu_putc(b, '}');
}

int vu_req_search(char *out, int cap, const char *query, const char *lang, const char *country)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":{\"hl\":");
  vu_put_json_string(&b, lang && *lang ? lang : "en");
  vu_puts(&b, ",\"gl\":");
  vu_put_json_string(&b, country && *country ? country : "US");
  vu_puts(&b, ",\"clientName\":\"MWEB\",\"clientVersion\":\"2.20241202.07.00\"}},\"query\":");
  vu_put_json_string(&b, query ? query : "");
  vu_putc(&b, '}');
  return !b.over;
}

int vu_req_search_cont(char *out, int cap, const char *token, const char *lang, const char *country)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":{\"hl\":");
  vu_put_json_string(&b, lang && *lang ? lang : "en");
  vu_puts(&b, ",\"gl\":");
  vu_put_json_string(&b, country && *country ? country : "US");
  vu_puts(&b, ",\"clientName\":\"MWEB\",\"clientVersion\":\"2.20241202.07.00\"}},\"continuation\":");
  vu_put_json_string(&b, token ? token : "");
  vu_putc(&b, '}');
  return !b.over;
}

int vu_req_home(char *out, int cap, const char *lang, const char *country)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":");
  put_vr_client(&b, lang, country, 0);
  vu_puts(&b, "},\"browseId\":\"FEwhat_to_watch\"}");
  return !b.over;
}

int vu_req_home_visitor(char *out, int cap, const char *lang, const char *country, const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"browseId\":\"FEwhat_to_watch\"}");
  return !b.over;
}

int vu_req_browse_cont(char *out, int cap, const char *token, const char *lang, const char *country,
                       const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"continuation\":");
  vu_put_json_string(&b, token ? token : "");
  vu_putc(&b, '}');
  return !b.over;
}

int vu_req_channel(char *out, int cap, const char *channel_id, const char *lang, const char *country,
                   const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"browseId\":");
  vu_put_json_string(&b, channel_id ? channel_id : "");
  vu_putc(&b, '}');
  return !b.over;
}

int vu_req_next(char *out, int cap, const char *video_id, const char *lang, const char *country,
                const char *visitor, int for_comments)
{
  (void)for_comments;
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"videoId\":");
  vu_put_json_string(&b, video_id ? video_id : "");
  vu_puts(&b, ",\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"playbackContext\":{\"contentPlaybackContext\":{\"signatureTimestamp\":\"0\"}}}");
  return !b.over;
}

int vu_req_comments(char *out, int cap, const char *token, const char *lang, const char *country,
                    const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"continuation\":");
  vu_put_json_string(&b, token ? token : "");
  vu_putc(&b, '}');
  return !b.over;
}

int vu_req_player(char *out, int cap, const char *video_id, const char *lang, const char *country,
                  const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"videoId\":");
  vu_put_json_string(&b, video_id ? video_id : "");
  vu_puts(&b, ",\"context\":{\"client\":");
  put_vr_client(&b, lang, country, visitor);
  vu_puts(&b, "},\"playbackContext\":{\"contentPlaybackContext\":{\"signatureTimestamp\":\"0\"}},"
             "\"contentCheckOk\":true,\"racyCheckOk\":true}");
  return !b.over;
}

int vu_req_player_visionos(char *out, int cap, const char *video_id, const char *lang, const char *country,
                           const char *visitor)
{
  vu_buf b;
  vu_buf_init(&b, out, cap);
  vu_puts(&b, "{\"videoId\":");
  vu_put_json_string(&b, video_id ? video_id : "");
  vu_puts(&b, ",\"context\":{\"client\":{\"hl\":");
  vu_put_json_string(&b, lang && *lang ? lang : "en");
  vu_puts(&b, ",\"gl\":");
  vu_put_json_string(&b, country && *country ? country : "US");
  vu_puts(&b, ",\"clientName\":\"VISIONOS\",\"clientVersion\":\"1.02\",\"deviceMake\":\"Apple\","
             "\"deviceModel\":\"RealityDevice17,1\",\"userAgent\":");
  vu_put_json_string(&b, VU_VISIONOS_UA);
  vu_puts(&b, ",\"osName\":\"visionOS\",\"osVersion\":\"26.5.23O471\"");
  if (visitor && *visitor) {
    vu_puts(&b, ",\"visitorData\":");
    vu_put_json_string(&b, visitor);
  }
  vu_puts(&b, "}},\"contentCheckOk\":true,\"racyCheckOk\":true}");
  return !b.over;
}


int vu_req_thumbnail(char *out, int cap, const char *video_id, const char *quality)
{
  return vu_fmt(out, cap, "%s%s/%s.jpg", VU_THUMB_BASE, video_id ? video_id : "", quality && *quality ? quality : "mqdefault") < cap;
}

int vu_video_id_valid(const char *id)
{
  int n = 0;
  if (!id) return 0;
  for (; id[n]; n++) {
    char c = id[n];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return 0;
  }
  return n == 11;
}

/* ------------------------------------------------------------------ */
/* item parsing                                                        */
/* ------------------------------------------------------------------ */

static int parse_item_renderer(const vu_jval *r, vu_item *it)
{
  const vu_jval *x;
  char tmp[64];
  memset(it, 0, sizeof *it);
  x = vu_obj_get(r, "videoId");
  if (!x || x->type != VU_STR || !x->str[0]) return 0;
  vu_str_copy(it->id, sizeof it->id, x->str);
  text_of(vu_obj_get(r, "title"), it->title, sizeof it->title);
  if (!it->title[0]) text_of(vu_obj_get(r, "headline"), it->title, sizeof it->title);
  text_of(vu_obj_get(r, "shortBylineText"), it->author, sizeof it->author);
  if (!it->author[0]) text_of(vu_obj_get(r, "bylineText"), it->author, sizeof it->author);
  if (!it->author[0]) text_of(vu_obj_get(r, "longBylineText"), it->author, sizeof it->author);
  text_of(vu_obj_get(r, "lengthText"), it->duration, sizeof it->duration);
  text_of(vu_obj_get(r, "publishedTimeText"), it->date, sizeof it->date);
  text_of(vu_obj_get(r, "shortViewCountText"), it->views, sizeof it->views);
  if (!it->views[0]) text_of(vu_obj_get(r, "viewCountText"), it->views, sizeof it->views);
  if (!it->duration[0]) {
    const vu_jval *ov = vu_obj_get(r, "thumbnailOverlays");
    if (ov && ov->type == VU_ARR) {
      for (const vu_jval *o = ov->child; o; o = o->next) {
        const vu_jval *ts = vu_obj_get(o, "thumbnailOverlayTimeStatusRenderer");
        if (ts) text_of(vu_obj_get(ts, "text"), it->duration, sizeof it->duration);
        if (it->duration[0]) break;
      }
    }
  }
  if (has_substr(it->duration, "LIVE") || has_substr(it->views, "watching")) it->is_live = 1;
  if (!it->views[0] && it->is_live) vu_str_copy(it->views, sizeof it->views, "LIVE");
  (void)tmp;
  vu_req_thumbnail(it->thumb_url, sizeof it->thumb_url, it->id, "mqdefault");
  return it->title[0] != 0;
}

typedef struct {
  vu_item *out;
  int max;
  int count;
  int total;
  int truncated;
} item_sink;

static int item_seen(const item_sink *s, const char *id)
{
  int i;
  for (i = 0; i < s->count; i++) if (vu_str_eq(s->out[i].id, id)) return 1;
  return 0;
}

static int parse_channel_renderer(const vu_jval *cr, vu_item *it)
{
  const vu_jval *x, *th, *thumbs;
  memset(it, 0, sizeof *it);
  x = vu_obj_get(cr, "channelId");
  if (!x || x->type != VU_STR || !x->str[0]) return 0;
  vu_str_copy(it->id, sizeof it->id, x->str);
  it->is_channel = 1;
  text_of(vu_obj_get(cr, "title"), it->title, sizeof it->title);
  if (!it->title[0]) text_of(vu_obj_get(cr, "displayName"), it->title, sizeof it->title);
  if (!it->title[0]) vu_str_copy(it->title, sizeof it->title, "Channel");
  text_of(vu_obj_get(cr, "subscriberCountText"), it->author, sizeof it->author);
  if (!it->author[0]) text_of(vu_obj_get(cr, "videoCountText"), it->author, sizeof it->author);
  if (!it->author[0]) vu_str_copy(it->author, sizeof it->author, "YouTube Channel");
  vu_str_copy(it->duration, sizeof it->duration, "CHANNEL");
  th = vu_obj_get(cr, "thumbnail");
  thumbs = th ? vu_obj_get(th, "thumbnails") : 0;
  if (thumbs && thumbs->type == VU_ARR) {
    const char *u = 0;
    for (const vu_jval *t = thumbs->child; t; t = t->next) {
      const vu_jval *url = vu_obj_get(t, "url");
      if (url && url->type == VU_STR && url->str[0]) u = url->str;
    }
    if (u) {
      if (u[0] == '/' && u[1] == '/') vu_fmt(it->thumb_url, sizeof it->thumb_url, "https:%s", u);
      else vu_str_copy(it->thumb_url, sizeof it->thumb_url, u);
    }
  }
  return 1;
}

static void walk_items(const vu_jval *v, item_sink *s)
{
  if (!v) return;
  if (v->type == VU_OBJ) {
    const vu_jval *cr = vu_obj_get(v, "compactChannelRenderer");
    if (!cr) cr = vu_obj_get(v, "channelRenderer");
    if (cr && cr->type == VU_OBJ) {
      vu_item it;
      if (parse_channel_renderer(cr, &it) && !item_seen(s, it.id)) {
        if (s->count < s->max) s->out[s->count++] = it;
        else { s->total++; s->truncated = 1; }
      }
      return;
    }
    const vu_jval *r = vu_obj_get(v, "videoWithContextRenderer");
    if (!r) r = vu_obj_get(v, "compactVideoRenderer");
    if (r && r->type == VU_OBJ) {
      vu_item it;
      int ok = parse_item_renderer(r, &it);
      if (ok && !item_seen(s, it.id)) {
        if (s->count < s->max) s->out[s->count++] = it;
        else { s->total++; s->truncated = 1; }
      }
      return;
    }
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) walk_items(c, s);
}

static void find_first_string(const vu_jval *v, const char *k1, const char *k2, char *out, int cap)
{
  if (!v || out[0]) return;
  if (v->type == VU_OBJ) {
    const vu_jval *a = vu_obj_get(v, k1);
    if (a && a->type == VU_OBJ) {
      const vu_jval *b = vu_obj_get(a, k2);
      if (b && b->type == VU_STR && b->str[0]) { vu_str_copy(out, cap, b->str); return; }
    }
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) find_first_string(c, k1, k2, out, cap);
}

int vu_parse_search(const vu_json *j, vu_item *out, int max_items, vu_list *info)
{
  item_sink s;
  memset(&s, 0, sizeof s);
  s.out = out; s.max = max_items;
  walk_items(vu_json_root(j), &s);
  if (info) { info->count = s.count; info->total = s.count + s.total; info->truncated = s.truncated; }
  return s.count;
}

int vu_parse_home(const vu_json *j, vu_item *out, int max_items, vu_list *info)
{
  /* The home page is nested under tabs/shelf/verticalList; the generic walk
   * finds every compactVideoRenderer or videoWithContextRenderer in order. */
  return vu_parse_search(j, out, max_items, info);
}

/* ------------------------------------------------------------------ */
/* watch page (next) parsing                                           */
/* ------------------------------------------------------------------ */

typedef struct {
  vu_video *video;
  vu_item *sugs;
  int max_sugs;
  int sug_count;
  int got_meta;
} next_sink;

static void parse_like_button(const vu_jval *m, vu_video *v)
{
  const vu_jval *lb = vu_obj_get(m, "likeButton");
  const vu_jval *lr;
  if (!lb || lb->type != VU_OBJ) return;
  lr = vu_obj_get(lb, "likeButtonRenderer");
  if (!lr) lr = lb;
  if (lr->type != VU_OBJ) return;
  text_of(vu_obj_get(lr, "likeCountText"), v->likes, sizeof v->likes);
  if (!v->likes[0]) text_of(vu_obj_get(lr, "likeCountWithLikeText"), v->likes, sizeof v->likes);
  if (!v->likes[0]) {
    const vu_jval *n = vu_obj_get(lr, "likeCount");
    if (n && (n->type == VU_NUM || n->type == VU_STR))
      vu_fmt(v->likes, sizeof v->likes, "%lld", (int64_t)vu_int_val(n, 0));
  }
  /* YouTube stopped publishing dislike counts; read one when an API reply
   * still has it. */
  text_of(vu_obj_get(lr, "dislikeCountText"), v->dislikes, sizeof v->dislikes);
  if (!v->dislikes[0]) text_of(vu_obj_get(lr, "dislikeCountWithDislikeText"), v->dislikes, sizeof v->dislikes);
  if (!v->dislikes[0]) {
    const vu_jval *n = vu_obj_get(lr, "dislikeCount");
    if (n && (n->type == VU_NUM || n->type == VU_STR))
      vu_fmt(v->dislikes, sizeof v->dislikes, "%lld", (int64_t)vu_int_val(n, 0));
  }
}

static void parse_metadata_renderer(const vu_jval *m, vu_video *v)
{
  text_of(vu_obj_get(m, "title"), v->title, sizeof v->title);
  parse_like_button(m, v);
  text_of(vu_obj_get(m, "viewCountText"), v->views, sizeof v->views);
  if (!v->views[0]) text_of(vu_obj_get(m, "shortViewCountText"), v->views, sizeof v->views);
  text_of(vu_obj_get(m, "description"), v->description, sizeof v->description);
  text_of(vu_obj_get(m, "dateText"), v->date, sizeof v->date);
  {
    const vu_jval *ow = vu_obj_get(m, "owner");
    if (ow) {
      const vu_jval *o = vu_obj_get(ow, "videoOwnerRenderer");
      if (!o) o = vu_obj_get(ow, "slimOwnerRenderer");
      if (o) {
        text_of(vu_obj_get(o, "title"), v->author, sizeof v->author);
        if (!v->author[0]) text_of(vu_obj_get(o, "channelName"), v->author, sizeof v->author);
        if (!v->channel_id[0]) {
          const vu_jval *ne = vu_obj_get(o, "navigationEndpoint");
          const vu_jval *be = ne ? vu_obj_get(ne, "browseEndpoint") : 0;
          const vu_jval *bid = be ? vu_obj_get(be, "browseId") : 0;
          if (bid && bid->type == VU_STR && bid->str[0])
            vu_str_copy(v->channel_id, sizeof v->channel_id, bid->str);
        }
      }
    }
  }
}

static void walk_next(const vu_jval *v, next_sink *s)
{
  if (!v) return;
  if (v->type == VU_OBJ) {
    const vu_jval *m = vu_obj_get(v, "videoMetadataRenderer");
    if (m && m->type == VU_OBJ) {
      parse_metadata_renderer(m, s->video);
      if (s->video->title[0]) s->got_meta = 1;
      return;
    }
    m = vu_obj_get(v, "slimVideoMetadataRenderer");
    if (m && m->type == VU_OBJ) {
      parse_metadata_renderer(m, s->video);
      if (!s->video->description[0]) text_of(vu_obj_get(m, "description"), s->video->description, sizeof s->video->description);
      if (!s->video->views[0]) text_of(vu_obj_get(m, "expandedSubtitle"), s->video->views, sizeof s->video->views);
      if (s->video->title[0]) s->got_meta = 1;
      return;
    }
    m = vu_obj_get(v, "videoMetadataViewModel");
    if (m && m->type == VU_OBJ) {
      const vu_jval *t = vu_obj_get(m, "title");
      const vu_jval *sub = vu_obj_get(m, "videoSubtitle");
      const vu_jval *vm = sub ? vu_obj_get(sub, "videoSubtitleViewModel") : 0;
      if (t) text_of(t, s->video->title, sizeof s->video->title);
      if (vm && vm->type == VU_OBJ) {
        if (!s->video->author[0]) text_of(vu_obj_get(vm, "subtitle"), s->video->author, sizeof s->video->author);
        if (!s->video->views[0]) text_of(vu_obj_get(vm, "viewCount"), s->video->views, sizeof s->video->views);
      }
      if (s->video->title[0]) s->got_meta = 1;
      return;
    }
    m = vu_obj_get(v, "compactVideoRenderer");
    if (!m) m = vu_obj_get(v, "videoWithContextRenderer");
    if (m && m->type == VU_OBJ) {
      vu_item it;
      if (parse_item_renderer(m, &it) && !vu_str_eq(it.id, s->video->id)) {
        int i, dup = 0;
        for (i = 0; i < s->sug_count; i++) if (vu_str_eq(s->sugs[i].id, it.id)) dup = 1;
        if (!dup && s->sug_count < s->max_sugs) s->sugs[s->sug_count++] = it;
      }
      return;
    }
    /* The MWEB watch page nests metadata in slimVideoInformationRenderer,
     * slimOwnerRenderer and slimVideoDescriptionRenderer. */
    m = vu_obj_get(v, "slimVideoInformationRenderer");
    if (m && m->type == VU_OBJ) {
      text_of(vu_obj_get(m, "title"), s->video->title, sizeof s->video->title);
      if (s->video->title[0]) s->got_meta = 1;
    }
    m = vu_obj_get(v, "slimOwnerRenderer");
    if (m && m->type == VU_OBJ && !s->video->author[0]) {
      text_of(vu_obj_get(m, "channelName"), s->video->author, sizeof s->video->author);
    }
    m = vu_obj_get(v, "slimVideoDescriptionRenderer");
    if (m && m->type == VU_OBJ && !s->video->description[0]) {
      text_of(vu_obj_get(m, "description"), s->video->description, sizeof s->video->description);
    }
    m = vu_obj_get(v, "videoDescriptionHeaderRenderer");
    if (m && m->type == VU_OBJ) {
      if (!s->video->date[0]) text_of(vu_obj_get(m, "publishDate"), s->video->date, sizeof s->video->date);
      if (!s->video->views[0]) text_of(vu_obj_get(m, "views"), s->video->views, sizeof s->video->views);
      if (!s->video->author[0]) text_of(vu_obj_get(m, "channel"), s->video->author, sizeof s->video->author);
    }
    m = vu_obj_get(v, "expandableVideoDescriptionBodyRenderer");
    if (m && m->type == VU_OBJ && !s->video->description[0]) {
      text_of(vu_obj_get(m, "descriptionBodyText"), s->video->description, sizeof s->video->description);
      if (!s->video->description[0])
        text_of(vu_obj_get(m, "attributedDescriptionBodyText"), s->video->description, sizeof s->video->description);
    }
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) walk_next(c, s);
}

/* Find the comment continuation token. The Android VR watch page has an
 * engagement panel with panelIdentifier "comment-item-section" whose header
 * carries reloadContinuationData.continuation. */
static int is_comment_panel(const vu_jval *v)
{
  const vu_jval *p = vu_obj_get(v, "panelIdentifier");
  if (p && p->type == VU_STR && vu_str_eq(p->str, "comment-item-section")) return 1;
  p = vu_obj_get(v, "identifier");
  if (p && p->type == VU_OBJ) {
    const vu_jval *t = vu_obj_get(p, "tag");
    if (t && t->type == VU_STR && has_substr(t->str, "comment")) return 1;
  }
  return 0;
}

static void find_ep_header(const vu_jval *v, char *out, int cap)
{
  if (!v || out[0]) return;
  if (v->type == VU_OBJ) {
    const vu_jval *h = vu_obj_get(v, "engagementPanelTitleHeaderRenderer");
    if (h && h->type == VU_OBJ) {
      text_of(vu_obj_get(h, "contextualInfo"), out, cap);
      if (out[0]) return;
    }
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) find_ep_header(c, out, cap);
}

static void find_comment_panel(const vu_jval *v, char *token, int cap, char *total, int tcap)
{
  if (!v || token[0]) return;
  if (v->type == VU_OBJ && is_comment_panel(v)) {
    if (total && tcap > 0) find_ep_header(v, total, tcap);
    find_first_string(v, "reloadContinuationData", "continuation", token, cap);
    if (!token[0]) find_first_string(v, "continuationCommand", "token", token, cap);
    if (token[0]) return;
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) find_comment_panel(c, token, cap, total, tcap);
}

int vu_parse_next(const vu_json *j, vu_video *video, vu_item *suggestions, int max_suggestions,
                  int *suggestion_count, char *comment_token, int comment_cap)
{
  next_sink s;
  memset(&s, 0, sizeof s);
  s.video = video;
  s.sugs = suggestions; s.max_sugs = max_suggestions;
  walk_next(vu_json_root(j), &s);
  if (suggestion_count) *suggestion_count = s.sug_count;
  if (comment_token && comment_cap > 0) {
    comment_token[0] = 0;
    find_comment_panel(vu_json_root(j), comment_token, comment_cap,
                       video->comments_total, sizeof video->comments_total);
  }
  return s.got_meta || s.sug_count > 0;
}

/* ------------------------------------------------------------------ */
/* player parsing                                                      */
/* ------------------------------------------------------------------ */

static void format_label(const vu_jval *f, vu_video *v)
{
  const vu_jval *q = vu_obj_get(f, "qualityLabel");
  if (q && q->type == VU_STR) vu_str_copy(v->quality, sizeof v->quality, q->str);
  else {
    const vu_jval *h = vu_obj_get(f, "height");
    if (h) vu_fmt(v->quality, sizeof v->quality, "%dp", (int)vu_int_val(h, 0));
  }
  v->width = (int)vu_int_val(vu_obj_get(f, "width"), 0);
  v->height = (int)vu_int_val(vu_obj_get(f, "height"), 0);
}

int vu_parse_player(const vu_json *j, vu_video *video)
{
  const vu_jval *root = vu_json_root(j);
  const vu_jval *ps = vu_obj_get(root, "playabilityStatus");
  const vu_jval *vd = vu_obj_get(root, "videoDetails");
  const vu_jval *sd = vu_obj_get(root, "streamingData");
  int found = 0;
  if (ps) {
    text_of(vu_obj_get(ps, "status"), video->playability_status, sizeof video->playability_status);
    text_of(vu_obj_get(ps, "reason"), video->playability_reason, sizeof video->playability_reason);
  }
  if (vd) {
    text_of(vu_obj_get(vd, "videoId"), video->id, sizeof video->id);
    if (!video->title[0]) text_of(vu_obj_get(vd, "title"), video->title, sizeof video->title);
    if (!video->author[0]) text_of(vu_obj_get(vd, "author"), video->author, sizeof video->author);
    {
      int64_t sec = vu_int_val(vu_obj_get(vd, "lengthSeconds"), 0);
      if (sec > 0) video->duration_ms = sec * 1000;
      video->is_live = vu_bool_val(vu_obj_get(vd, "isLive"), 0) ||
                       vu_bool_val(vu_obj_get(vd, "isLiveContent"), 0);
    }
  }
  if (!video->description[0] && vd) {
    text_of(vu_obj_get(vd, "shortDescription"), video->description, sizeof video->description);
  }
  memset(video->video_url, 0, sizeof video->video_url);
  memset(video->hls_url, 0, sizeof video->hls_url);
  if (sd) {
    const vu_jval *formats = vu_obj_get(sd, "formats");
    const vu_jval *hls = vu_obj_get(sd, "hlsManifestUrl");
    const vu_jval *pick = 0;
    if (!hls || hls->type != VU_STR || !hls->str[0]) hls = vu_obj_get(sd, "hls_manifest_url");
    if (formats && formats->type == VU_ARR) {
      for (const vu_jval *f = formats->child; f; f = f->next) {
        const vu_jval *url = vu_obj_get(f, "url");
        const vu_jval *mime = vu_obj_get(f, "mimeType");
        if (!url || url->type != VU_STR || !url->str[0]) continue;
        if (vu_int_val(vu_obj_get(f, "itag"), 0) == 18) { pick = f; break; }
        if (!pick && mime && mime->type == VU_STR &&
            has_substr(mime->str, "video") && has_substr(mime->str, "mp4a")) pick = f;
      }
    }
    if (pick) {
      const vu_jval *url = vu_obj_get(pick, "url");
      vu_str_copy(video->video_url, sizeof video->video_url, url->str);
      format_label(pick, video);
      found = 1;
    }
    if (hls && hls->type == VU_STR && hls->str[0]) {
      vu_str_copy(video->hls_url, sizeof video->hls_url, hls->str);
      if (!video->quality[0]) {
        const vu_jval *ad = vu_obj_get(sd, "adaptiveFormats");
        const vu_jval *best = 0;
        int best_h = 0;
        if (ad && ad->type == VU_ARR) {
          for (const vu_jval *f = ad->child; f; f = f->next) {
            const vu_jval *mime = vu_obj_get(f, "mimeType");
            const vu_jval *ql = vu_obj_get(f, "qualityLabel");
            const char *p;
            int height, low, best_low;
            if (!mime || mime->type != VU_STR ||
              (!has_substr(mime->str, "avc1") && !has_substr(mime->str, "vp09")) ||
                !ql || ql->type != VU_STR || !ql->str[0]) continue;
            height = (int)vu_int_val(vu_obj_get(f, "height"), 0);
            if (height <= 0) {
              for (p = ql->str; *p >= '0' && *p <= '9'; p++) height = height * 10 + (*p - '0');
            }
            low = height > 0 && height <= 360;
            best_low = best && best_h > 0 && best_h <= 360;
            if (!best || (low && !best_low) ||
                (low == best_low && ((low && height > best_h) ||
                                     (!low && height > 0 && (best_h <= 0 || height < best_h))))) {
              best = f;
              best_h = height;
            }
          }
        }
        if (best && best_h > 0 && best_h <= 360) {
          char label[32];
          format_label(best, video);
          vu_str_copy(label, sizeof label, video->quality);
          vu_fmt(video->quality, sizeof video->quality, "HLS %s", label);
        } else vu_str_copy(video->quality, sizeof video->quality, "HLS (360p target)");
      }
    }
    if (!found && !video->hls_url[0]) {
      const vu_jval *ad = vu_obj_get(sd, "adaptiveFormats");
      if (ad && ad->type == VU_ARR) {
        /* Remember one video quality for the label, but adaptive streams are
         * not muxed and cannot be played by a single media player. */
        for (const vu_jval *f = ad->child; f; f = f->next) {
          const vu_jval *mime = vu_obj_get(f, "mimeType");
          if (mime && mime->type == VU_STR && has_substr(mime->str, "video") &&
              has_substr(mime->str, "avc1")) {
            format_label(f, video);
            break;
          }
        }
      }
    }
  }
  video->has_stream = (video->video_url[0] != 0 || video->hls_url[0] != 0);
  if (!found && !video->hls_url[0]) {
    if (!video->playability_reason[0]) {
      if (video->is_live) vu_str_copy(video->playability_reason, sizeof video->playability_reason, "Live stream without a playable manifest");
      else vu_str_copy(video->playability_reason, sizeof video->playability_reason, "No muxed stream found for this video");
    }
    return 0;
  }
  return 1;
}

int vu_parse_visitor(const vu_json *j, char *out, int cap)
{
  const vu_jval *r = vu_json_root(j);
  const vu_jval *a, *b, *c, *d, *e;
  if (cap > 0) out[0] = 0;
  if (!r || r->type != VU_ARR) return 0;
  a = vu_arr_at(r, 0); if (!a) return 0;
  b = vu_arr_at(a, 2); if (!b) return 0;
  c = vu_arr_at(b, 0); if (!c) return 0;
  d = vu_arr_at(c, 0); if (!d) return 0;
  e = vu_arr_at(d, 13);
  if (e && e->type == VU_STR && e->str[0]) { vu_str_copy(out, cap, e->str); return 1; }
  return 0;
}

int vu_parse_continuation(const vu_json *j, char *out, int cap)
{
  if (!out || cap <= 0) return 0;
  out[0] = 0;
  find_first_string(vu_json_root(j), "nextContinuationData", "continuation", out, cap);
  if (!out[0]) find_first_string(vu_json_root(j), "continuationCommand", "token", out, cap);
  return out[0] != 0;
}

/* ------------------------------------------------------------------ */
/* comments parsing                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
  vu_comment *out;
  int max;
  int count;
} comment_sink;

static void walk_comments(const vu_jval *v, comment_sink *s)
{
  if (!v) return;
  if (v->type == VU_OBJ) {
    const vu_jval *th = vu_obj_get(v, "commentThreadRenderer");
    if (th && th->type == VU_OBJ) {
      const vu_jval *c = vu_obj_get(th, "comment");
      const vu_jval *cr = c ? vu_obj_get(c, "commentRenderer") : 0;
      if (!cr) cr = vu_obj_get(th, "commentRenderer");
      if (cr && cr->type == VU_OBJ && s->count < s->max) {
        vu_comment *out = &s->out[s->count];
        memset(out, 0, sizeof *out);
        text_of(vu_obj_get(cr, "authorText"), out->author, sizeof out->author);
        text_of(vu_obj_get(cr, "contentText"), out->text, sizeof out->text);
        text_of(vu_obj_get(cr, "publishedTimeText"), out->date, sizeof out->date);
        text_of(vu_obj_get(cr, "voteCount"), out->likes, sizeof out->likes);
        if (out->text[0]) s->count++;
      }
      return;
    }
    const vu_jval *cr = vu_obj_get(v, "commentRenderer");
    if (cr && cr->type == VU_OBJ) {
      if (s->count < s->max) {
        vu_comment *out = &s->out[s->count];
        memset(out, 0, sizeof *out);
        text_of(vu_obj_get(cr, "authorText"), out->author, sizeof out->author);
        text_of(vu_obj_get(cr, "contentText"), out->text, sizeof out->text);
        text_of(vu_obj_get(cr, "publishedTimeText"), out->date, sizeof out->date);
        text_of(vu_obj_get(cr, "voteCount"), out->likes, sizeof out->likes);
        if (out->text[0]) s->count++;
      }
      return;
    }
  }
  if (v->type == VU_OBJ || v->type == VU_ARR)
    for (const vu_jval *c = v->child; c; c = c->next) walk_comments(c, s);
}

int vu_parse_comments(const vu_json *j, vu_comment *out, int max_comments, int *count,
                      char *next_token, int next_cap)
{
  comment_sink s;
  memset(&s, 0, sizeof s);
  s.out = out; s.max = max_comments;
  walk_comments(vu_json_root(j), &s);
  if (count) *count = s.count;
  if (next_token && next_cap > 0) {
    next_token[0] = 0;
    find_first_string(vu_json_root(j), "nextContinuationData", "continuation", next_token, next_cap);
  }
  return s.count;
}

int vu_parse_captions(const vu_json *j, vu_caption_track *out, int max_tracks)
{
  const vu_jval *root = vu_json_root(j);
  const vu_jval *caps = vu_obj_get(root, "captions");
  const vu_jval *tl = caps ? vu_obj_get(caps, "playerCaptionsTracklistRenderer") : 0;
  const vu_jval *tracks = tl ? vu_obj_get(tl, "captionTracks") : 0;
  int n = 0;
  if (!tracks || tracks->type != VU_ARR) return 0;
  for (const vu_jval *t = tracks->child; t && n < max_tracks; t = t->next) {
    const vu_jval *u = vu_obj_get(t, "baseUrl");
    const vu_jval *lc = vu_obj_get(t, "languageCode");
    const vu_jval *kd = vu_obj_get(t, "kind");
    vu_caption_track *dst = &out[n];
    if (!u || u->type != VU_STR || !u->str[0]) continue;
    memset(dst, 0, sizeof *dst);
    vu_str_copy(dst->url, sizeof dst->url, u->str);
    text_of(vu_obj_get(t, "name"), dst->name, sizeof dst->name);
    if (lc && lc->type == VU_STR) vu_str_copy(dst->lang, sizeof dst->lang, lc->str);
    if (!dst->name[0]) vu_str_copy(dst->name, sizeof dst->name, dst->lang[0] ? dst->lang : "Subtitles");
    dst->is_asr = (kd && kd->type == VU_STR && vu_str_eq(kd->str, "asr")) ? 1 : 0;
    n++;
  }
  return n;
}

int vu_parse_json3_cues(const vu_json *j, vu_caption_cue *out, int max_cues)
{
  const vu_jval *root = vu_json_root(j);
  const vu_jval *events = vu_obj_get(root, "events");
  int n = 0, i, k;
  if (!events || events->type != VU_ARR) return 0;
  for (const vu_jval *ev = events->child; ev && n < max_cues; ev = ev->next) {
    const vu_jval *segs = vu_obj_get(ev, "segs");
    char raw[512];
    vu_buf b;
    int start, dur, wi = 0, sp = 0;
    if (!segs || segs->type != VU_ARR) continue;
    vu_buf_init(&b, raw, sizeof raw);
    for (const vu_jval *sg = segs->child; sg; sg = sg->next) {
      const vu_jval *u = vu_obj_get(sg, "utf8");
      if (u && u->type == VU_STR) vu_puts(&b, u->str);
    }
    if (!raw[0]) continue;
    start = (int)vu_int_val(vu_obj_get(ev, "tStartMs"), 0);
    dur = (int)vu_int_val(vu_obj_get(ev, "dDurationMs"), 0);
    if (dur <= 0) dur = 3000;
    out[n].start_ms = start;
    out[n].dur_ms = dur;
    /* collapse whitespace like Python " ".join(s.split()) */
    for (i = 0; raw[i] && wi < (int)sizeof out[n].text - 1; i++) {
      char c = raw[i];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        if (wi > 0) sp = 1;
      } else {
        if (sp && wi < (int)sizeof out[n].text - 1) { out[n].text[wi++] = ' '; sp = 0; }
        if (wi < (int)sizeof out[n].text - 1) out[n].text[wi++] = c;
      }
    }
    out[n].text[wi] = 0;
    if (wi > 0) n++;
  }
  /* simple insertion sort by start_ms */
  for (i = 1; i < n; i++) {
    vu_caption_cue key = out[i];
    k = i - 1;
    while (k >= 0 && out[k].start_ms > key.start_ms) { out[k + 1] = out[k]; k--; }
    out[k + 1] = key;
  }
  return n;
}

/* ------------------------------------------------------------------ */
/* time formatting                                                     */
/* ------------------------------------------------------------------ */

static void fmt_seconds(char *out, int cap, uint64_t seconds)
{
  uint32_t s = seconds > 0xFFFFFFFFULL ? 0xFFFFFFFFu : (uint32_t)seconds;
  int h = (int)(s / 3600u), m = (int)((s % 3600u) / 60u), sec = (int)(s % 60u);
  if (h > 0) vu_fmt(out, cap, "%d:%02d:%02d", h, m, sec);
  else vu_fmt(out, cap, "%d:%02d", m, sec);
}

int vu_format_ms(char *out, int cap, int64_t ms)
{
  uint64_t sec = 0;
  if (ms > 0) sec = vu_div_small((uint64_t)ms, 1000ULL, 0);
  fmt_seconds(out, cap, sec);
  return 0;
}

int vu_format_ticks(char *out, int cap, int64_t ticks)
{
  uint64_t sec = 0;
  if (ticks > 0) sec = vu_div_small((uint64_t)ticks, 10000000ULL, 0);
  fmt_seconds(out, cap, sec);
  return 0;
}
