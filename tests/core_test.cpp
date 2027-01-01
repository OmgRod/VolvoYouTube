/* core_test.cpp - host tests for the shared VolvoYouTube core (no network).
 * Build and run:  python build.py test
 */
#include <cstdio>
#include <cstring>
#include <string>
#include "../core/vu_youtube.h"
#include "../core/vu_util.h"

static int fails = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)
#define CHECK_STR(a, b) do { if (std::strcmp((a), (b)) != 0) { std::printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, (a), (b)); fails++; } } while (0)

static int count_sub(const std::string &s, const std::string &needle)
{
  int n = 0;
  for (size_t p = s.find(needle); p != std::string::npos; p = s.find(needle, p + 1)) n++;
  return n;
}

static vu_jval nodes[20000];
static char strs[200000];

static int run_json(const char *json, vu_json &j, const vu_jval *&root)
{
  vu_json_init(&j, nodes, 20000, strs, (int)sizeof strs);
  int ok = vu_json_parse(&j, json, (int)std::strlen(json)) != 0;
  root = ok ? vu_json_root(&j) : 0;
  return ok;
}

int main()
{
  char buf[8192];
  vu_item items[20];
  vu_list info;
  vu_video video;
  vu_comment comments[8];
  int n = 0;
  char tok[VU_TOKEN_CAP];

  /* ---- URL and request builders ---- */
  CHECK(vu_innertube_url(buf, sizeof buf, "browse"));
  CHECK(std::strstr(buf, "https://m.youtube.com/youtubei/v1/browse?key=") != 0);

  CHECK(vu_req_search(buf, sizeof buf, "lofi \"music\"", "en", "US"));
  CHECK(std::strstr(buf, "\"clientName\":\"MWEB\"") != 0);
  CHECK(std::strstr(buf, "\"query\":\"lofi \\\"music\\\"\"") != 0);

  CHECK(vu_req_home_visitor(buf, sizeof buf, "en", "GB", "VISITOR"));
  CHECK(std::strstr(buf, "\"clientName\":\"ANDROID_VR\"") != 0);
  CHECK(std::strstr(buf, "\"browseId\":\"FEwhat_to_watch\"") != 0);
  CHECK(std::strstr(buf, "\"visitorData\":\"VISITOR\"") != 0);
  CHECK(std::strstr(buf, "\"gl\":\"GB\"") != 0);

  CHECK(vu_req_next(buf, sizeof buf, "dQw4w9WgXcQ", "en", "US", "VIS", 0));
  CHECK(std::strstr(buf, "\"videoId\":\"dQw4w9WgXcQ\"") != 0);
  CHECK(std::strstr(buf, "\"clientName\":\"ANDROID_VR\"") != 0);

  CHECK(vu_req_comments(buf, sizeof buf, "TOKEN", "en", "US", "VIS"));
  CHECK(std::strstr(buf, "\"continuation\":\"TOKEN\"") != 0);

  CHECK(vu_req_player(buf, sizeof buf, "dQw4w9WgXcQ", "en", "US", "VIS"));
  CHECK(std::strstr(buf, "\"clientName\":\"ANDROID_VR\"") != 0);

  CHECK(vu_req_player_visionos(buf, sizeof buf, "dQw4w9WgXcQ", "en", "US", "VIS"));
  CHECK(std::strstr(buf, "\"clientName\":\"VISIONOS\"") != 0);
  CHECK(std::strstr(buf, "\"clientVersion\":\"1.02\"") != 0);
  CHECK(std::strstr(buf, "\"contentCheckOk\":true") != 0);

  CHECK(vu_url_encode(buf, sizeof buf, "https://www.googleapis.com/auth/youtube"));
  CHECK_STR(buf, "https%3A%2F%2Fwww.googleapis.com%2Fauth%2Fyoutube");

  CHECK(vu_req_thumbnail(buf, sizeof buf, "dQw4w9WgXcQ", "mqdefault"));
  CHECK_STR(buf, "https://i.ytimg.com/vi/dQw4w9WgXcQ/mqdefault.jpg");

  CHECK(vu_video_id_valid("dQw4w9WgXcQ"));
  CHECK(!vu_video_id_valid("short"));
  CHECK(!vu_video_id_valid("dQw4w9WgXc/"));
  CHECK(vu_str_contains("Content-Type: application/json\r\n", "Content-Type:"));

  /* ---- formatting ---- */
  vu_format_ms(buf, sizeof buf, 3723000);
  CHECK_STR(buf, "1:02:03");
  vu_format_ticks(buf, sizeof buf, 650000000LL);
  CHECK_STR(buf, "1:05");

  /* ---- visitor ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *vis = "[[null,null,[[[null,null,null,null,null,null,null,null,null,null,null,null,null,\"CgV2aXNpdG9y\"]]]]]";
    CHECK(run_json(vis, j, root));
    CHECK(vu_parse_visitor(&j, buf, sizeof buf));
    CHECK_STR(buf, "CgV2aXNpdG9y");
  }

  /* ---- search (MWEB videoWithContextRenderer) ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json = R"JSON({"contents":{"twoColumnSearchResultsRenderer":{"primaryContents":{"sectionListRenderer":{"contents":[{"itemSectionRenderer":{"contents":[{"videoWithContextRenderer":{"videoId":"abc12345678","headline":{"runs":[{"text":"Hello "},{"text":"World"}]},"shortBylineText":{"runs":[{"text":"Test Channel"}]},"lengthText":{"simpleText":"4:05"},"publishedTimeText":{"simpleText":"2 days ago"},"shortViewCountText":{"simpleText":"12K views"}}}]}}],"continuations":[{"nextContinuationData":{"continuation":"SEARCH_TOKEN"}}]}}}}})JSON";
    CHECK(run_json(json, j, root));
    info = {0, 0, 0};
    int count = vu_parse_search(&j, items, 20, &info);
    CHECK(count == 1);
    CHECK_STR(items[0].id, "abc12345678");
    CHECK_STR(items[0].title, "Hello World");
    CHECK_STR(items[0].author, "Test Channel");
    CHECK_STR(items[0].duration, "4:05");
    CHECK_STR(items[0].views, "12K views");
    CHECK_STR(items[0].date, "2 days ago");
    CHECK(!items[0].is_live);
  }

  /* ---- home (ANDROID_VR compactVideoRenderer, LIVE badge, dedupe) ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json = R"JSON({"contents":{"singleColumnBrowseResultsRenderer":{"tabs":[{"tabRenderer":{"content":{"sectionListRenderer":{"contents":[{"shelfRenderer":{"content":{"verticalListRenderer":{"items":[{"compactVideoRenderer":{"videoId":"vid00000001","title":{"simpleText":"First"},"shortBylineText":{"runs":[{"text":"Chan One"}]},"lengthText":{"simpleText":"10:00"},"shortViewCountText":{"simpleText":"1.2K views"},"publishedTimeText":{"simpleText":"1 week ago"}}},{"compactVideoRenderer":{"videoId":"live0000001","title":{"simpleText":"Live Now"},"shortBylineText":{"runs":[{"text":"News"}]},"lengthText":{"simpleText":"LIVE"},"shortViewCountText":{"simpleText":"3K watching"}}},{"compactVideoRenderer":{"videoId":"vid00000001","title":{"simpleText":"First again"}}}]}}}}]}}}}]}}})JSON";
    CHECK(run_json(json, j, root));
    info = {0, 0, 0};
    int count = vu_parse_home(&j, items, 20, &info);
    CHECK(count == 2);
    CHECK_STR(items[0].title, "First");
    CHECK_STR(items[0].author, "Chan One");
    CHECK(!items[0].is_live);
    CHECK(items[1].is_live);
    CHECK_STR(items[1].views, "3K watching");
  }

  /* ---- watch page: metadata, suggestions, comment token ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json =
      "{\"contents\":{\"twoColumnWatchNextResults\":{\"results\":{\"results\":{\"contents\":["
      "{\"videoMetadataRenderer\":{\"title\":{\"runs\":[{\"text\":\"Watch Title\"}]},\"viewCountText\":{\"simpleText\":\"99 views\"},"
      "\"dateText\":{\"simpleText\":\"3 days ago\"},\"description\":{\"simpleText\":\"A description\"},"
      "\"likeButton\":{\"likeButtonRenderer\":{\"likeCountText\":{\"simpleText\":\"1.2K\"},\"likeStatus\":\"INDIFFERENT\"}},"
      "\"owner\":{\"videoOwnerRenderer\":{\"title\":{\"runs\":[{\"text\":\"Owner\"}]}}}}}," 
      "{\"compactVideoRenderer\":{\"videoId\":\"sug00000001\",\"title\":{\"simpleText\":\"Related\"},\"shortBylineText\":{\"runs\":[{\"text\":\"Other\"}]},"
      "\"lengthText\":{\"simpleText\":\"5:00\"}}}," 
      "{\"compactVideoRenderer\":{\"videoId\":\"cur00000001\",\"title\":{\"simpleText\":\"Self\"},\"lengthText\":{\"simpleText\":\"1:00\"}}}]}}},"
      "\"engagementPanels\":[{\"engagementPanelSectionListRenderer\":{\"panelIdentifier\":\"comment-item-section\","
      "\"header\":{\"engagementPanelTitleHeaderRenderer\":{\"contextualInfo\":{\"simpleText\":\"42\"}}},"
      "\"content\":{\"sectionListRenderer\":{\"continuations\":[{\"reloadContinuationData\":{\"continuation\":\"COMMENT_TOKEN\"}}]}}}}]}}";
    CHECK(run_json(json, j, root));
    std::memset(&video, 0, sizeof video);
    vu_str_copy(video.id, sizeof video.id, "cur00000001");
    int count = 0;
    tok[0] = 0;
    CHECK(vu_parse_next(&j, &video, items, 20, &count, tok, sizeof tok));
    CHECK_STR(video.title, "Watch Title");
    CHECK_STR(video.author, "Owner");
    CHECK_STR(video.views, "99 views");
    CHECK_STR(video.date, "3 days ago");
    CHECK_STR(video.description, "A description");
    CHECK_STR(video.likes, "1.2K");
    CHECK_STR(video.comments_total, "42");
    CHECK(count == 1);
    CHECK_STR(items[0].id, "sug00000001");
    CHECK_STR(tok, "COMMENT_TOKEN");
  }

  /* ---- player: prefer the muxed 360p stream over HLS ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"videoDetails\":{\"videoId\":\"cur00000001\",\"title\":\"Player Title\","
      "\"lengthSeconds\":\"125\",\"author\":\"Player Author\"},"
      "\"streamingData\":{\"hlsManifestUrl\":\"https://manifest.googlevideo.com/api/manifest/hls_variant/test/index.m3u8\","
      "\"formats\":[{\"itag\":18,\"url\":\"https://rr1.googlevideo.com/videoplayback?id=x&itag=18\","
      "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\",\"qualityLabel\":\"360p\",\"width\":640,\"height\":360}],"
      "\"adaptiveFormats\":[{\"itag\":137,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"qualityLabel\":\"1080p\"},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\"}]}}";
    CHECK(run_json(json, j, root));
    std::memset(&video, 0, sizeof video);
    vu_str_copy(video.id, sizeof video.id, "cur00000001");
    CHECK(vu_parse_player(&j, &video));
    CHECK(video.has_stream);
    CHECK_STR(video.hls_url, "https://manifest.googlevideo.com/api/manifest/hls_variant/test/index.m3u8");
    CHECK(std::strstr(video.video_url, "itag=18") != 0);
    CHECK_STR(video.quality, "360p");
    CHECK(video.duration_ms == 125000);
    CHECK(video.is_live == 0);
  }

  /* ---- player: HLS metadata reports the <=360p rendition, not first 1080p ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"videoDetails\":{\"videoId\":\"cur00000001\"},"
      "\"streamingData\":{\"hlsManifestUrl\":\"https://manifest.googlevideo.com/api/manifest/hls_variant/test/index.m3u8\","
      "\"adaptiveFormats\":[{\"itag\":137,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"qualityLabel\":\"1080p\",\"height\":1080},"
      "{\"itag\":242,\"mimeType\":\"video/webm; codecs=\\\"vp09.00.21.08\\\"\",\"qualityLabel\":\"360p\",\"height\":360},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\"}]}}";
    CHECK(run_json(json, j, root));
    std::memset(&video, 0, sizeof video);
    vu_str_copy(video.id, sizeof video.id, "cur00000001");
    CHECK(vu_parse_player(&j, &video));
    CHECK(video.video_url[0] == 0);
    CHECK_STR(video.quality, "HLS 360p");
    CHECK(video.height == 360);
  }

  /* ---- player: muxed itag 18 mp4 (ANDROID_VR fallback) ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json =
      "{\"playabilityStatus\":{\"status\":\"OK\"},\"videoDetails\":{\"videoId\":\"cur00000001\",\"title\":\"T\",\"lengthSeconds\":\"60\"},"
      "\"streamingData\":{\"formats\":[{\"itag\":18,\"url\":\"https://rr1.googlevideo.com/videoplayback?id=x&itag=18\","
      "\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\",\"qualityLabel\":\"360p\",\"width\":640,\"height\":360}]}}";
    CHECK(run_json(json, j, root));
    std::memset(&video, 0, sizeof video);
    vu_str_copy(video.id, sizeof video.id, "cur00000001");
    CHECK(vu_parse_player(&j, &video));
    CHECK(video.has_stream);
    CHECK_STR(video.quality, "360p");
    CHECK(video.width == 640 && video.height == 360);
    CHECK(std::strstr(video.video_url, "itag=18") != 0);
  }

  /* ---- player: unplayable ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json = "{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":\"Video unavailable\"},\"videoDetails\":{\"videoId\":\"cur00000001\"}}";
    CHECK(run_json(json, j, root));
    std::memset(&video, 0, sizeof video);
    vu_str_copy(video.id, sizeof video.id, "cur00000001");
    CHECK(!vu_parse_player(&j, &video));
    CHECK_STR(video.playability_reason, "Video unavailable");
  }

  /* ---- comments ---- */
  {
    vu_json j; const vu_jval *root = 0;
    const char *json =
      "{\"continuationContents\":{\"sectionListContinuation\":{\"contents\":[{\"commentThreadRenderer\":{\"comment\":{\"commentRenderer\":{"
      "\"authorText\":{\"simpleText\":\"@alice\"},\"contentText\":{\"runs\":[{\"text\":\"Nice video\"}]},"
      "\"publishedTimeText\":{\"runs\":[{\"text\":\"1 day ago\"}]},\"voteCount\":{\"simpleText\":\"12\"}}}}}]}}}";
    CHECK(run_json(json, j, root));
    n = 0; tok[0] = 0;
    CHECK(vu_parse_comments(&j, comments, 8, &n, tok, sizeof tok));
    CHECK(n == 1);
    CHECK_STR(comments[0].author, "@alice");
    CHECK_STR(comments[0].text, "Nice video");
    CHECK_STR(comments[0].date, "1 day ago");
    CHECK_STR(comments[0].likes, "12");
  }

  if (fails) {
    std::printf("core_test: %d failure(s)\n", fails);
    return 1;
  }
  std::printf("core_test: all checks passed\n");
  return 0;
}
