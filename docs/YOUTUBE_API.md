# How the YouTube API work in VolvoYouTube

VolvoYouTube talks to YouTube's private **Innertube** API directly. It does
not load the YouTube website, does not run JavaScript, and does not use a web
view. Every request is a JSON `POST` to `https://m.youtube.com/youtubei/v1/...`
(or a small GET for visitor data / thumbnails). The request shapes and parsers
follow [FourthTube](https://github.com/erievs/FourthTube) by erievs, checked
against live replies in December 2026.

The shared C implementation is in `core/vu_youtube.c`. The Windows build has
the same logic in `platform/windows/app.py`. Keep the two in step.

## 1. Common request parts

* **Base URL:** `https://www.youtube.com/youtubei/v1/<endpoint>?key=<API_KEY>&prettyPrint=false`
  (the C code uses `m.youtube.com`, which accepts the same calls).
* **API key:** `AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8` (a public web key,
  the same one FourthTube and many clients use).
* **Context:** every JSON body has a `context.client` object. The client name
  and version change per task (see the table below).
* **Headers:** `Content-Type: application/json`, `Accept-Language: <lang>`,
  and a normal browser or device `User-Agent`.
* **Reply:** JSON. YouTube changes layout details often, so the parsers walk
  the tree looking for known renderers (for example `compactVideoRenderer`)
  instead of hard-coding every array index.

### Clients used

| Task | Client (`clientName` / `clientVersion`) | Notes |
| --- | --- | --- |
| Search | `MWEB` / `2.20241202.07.00` | Returns `videoWithContextRenderer` items. |
| Home feed | `ANDROID_VR` / `1.65.10` | Oculus Quest 3, Android 14. `browseId: FEwhat_to_watch`. Works signed out, and becomes personalized when an OAuth Bearer token is sent. |
| Watch page | `ANDROID_VR` / `1.65.10` | `/next` with `videoId`. Gives title, views, date, description, suggestions and the comments continuation token. |
| Comments | `ANDROID_VR` / `1.65.10` | Second `/next` call with `continuation`. |
| Playback (main) | `VISIONOS` / `1.02` | Apple Vision Pro, visionOS 26.5.23O471, Safari user agent. Returns an HLS manifest (H.264 + AAC ladder). |
| Playback (fallback) | `ANDROID_VR` / `1.65.10` | Muxed itag 18 (360p MP4, H.264 + AAC). Kept as a fallback only. |

### Why VISIONOS for playback?

Since August 2026 YouTube requires a **GVS PO Token** (proof-of-origin token)
for most `ANDROID_VR` media URLs. An `ANDROID_VR` player call still returns
`playabilityStatus: OK` and format URLs, but `googlevideo.com` answers HTTP
403 to them. At the time of writing the `VISIONOS` client returns
`streamingData.hlsManifestUrl` pointing at an HLS ladder (144p to 1080p H.264
plus VP9/AV1 variants, with AAC audio) that still plays without a PO token.
The Windows build therefore asks `VISIONOS` first and only falls back to the
`ANDROID_VR` muxed stream when no HLS manifest is returned.

The parser reads both shapes (`streamingData.hlsManifestUrl` and
`streamingData.formats[]`), so an API change on one side does not break the
other.

## 2. Visitor data

`GET https://www.youtube.com/sw.js_data` with `Origin` and `Referer` set to
`https://www.youtube.com/`. The reply starts with `)]}'` and then JSON. The
visitor ID is at:

```
reply[0][2][0][0][13]
```

VolvoYouTube stores this string (`visitorData`) in `settings.txt` and sends it
in every Innertube `context.client`. YouTube uses it to keep recommendations
consistent between sessions. If the request fails, the app continues without
it.

## 3. Search

```json
POST /youtubei/v1/search
{
  "context": { "client": { "hl": "en", "gl": "US",
                           "clientName": "MWEB", "clientVersion": "2.20241202.07.00" } },
  "query": "lofi"
}
```

The parser walks the reply for `videoWithContextRenderer` (or
`compactVideoRenderer`) objects and reads:

* `videoId`
* `headline` / `title` (text is in `runs[].text` or `simpleText` / `content`)
* `shortBylineText` (channel)
* `lengthText` (duration, also found under
  `thumbnailOverlays[].thumbnailOverlayTimeStatusRenderer.text`)
* `shortViewCountText` / `viewCountText` (views)
* `publishedTimeText` (date)

Search is sent without the account token on purpose. It keeps working even
when a token has expired.

## 4. Home feed (recommendations)

```json
POST /youtubei/v1/browse
{
  "context": { "client": { "hl": "en", "gl": "GB",
                           "clientName": "ANDROID_VR", "clientVersion": "1.65.10",
                           "deviceMake": "Oculus", "deviceModel": "Quest 3",
                           "osName": "Android", "osVersion": "14",
                           "androidSdkVersion": "34",
                           "visitorData": "<stored visitor data>" } },
  "browseId": "FEwhat_to_watch"
}
```

`compactVideoRenderer` items are under
`contents.singleColumnBrowseResultsRenderer.tabs[].tabRenderer.content.
sectionListRenderer.contents[].shelfRenderer.content.verticalListRenderer.items[]`
but the parser simply walks the tree for all video renderers, in order, with
de-duplication.

When the user is signed in (see section 7), the same request also sends:

```
Authorization: Bearer <access token>
```

That makes the feed the signed-in user's home recommendations, like the
YouTube website/app. Without sign-in the reply is the normal anonymous feed,
still based on the stored `visitorData`.

The Windows build follows a continuation token for a second page when fewer
than 24 items came back in the first page (up to 40 items total).

## 5. Watch page (`next`) and comments

```json
POST /youtubei/v1/next
{
  "videoId": "<11-character id>",
  "context": { "client": { ...ANDROID_VR... } },
  "playbackContext": { "contentPlaybackContext": { "signatureTimestamp": 0 } }
}
```

The parser looks for:

* `videoMetadataRenderer` (or `videoMetadataViewModel` /
  `videoDescriptionHeaderRenderer` / `expandableVideoDescriptionBodyRenderer`):
  `title`, `viewCountText`, `dateText`, `description`, and
  `owner.videoOwnerRenderer.title` for the channel name.
* Likes: `videoMetadataRenderer.likeButton.likeButtonRenderer.likeCountText`
  (for example `19M`; `likeCount` is the raw number). YouTube no longer
  publishes dislike counts, so `dislikeCountText` / `dislikeCount` is read
  only when a reply still has it; otherwise the app shows "hidden".
* Comment total: `engagementPanels[].engagementPanelSectionListRenderer.header.
  engagementPanelTitleHeaderRenderer.contextualInfo` (for example `2.4M`).
* `compactVideoRenderer` / `videoWithContextRenderer`: recommendations
  ("Up next"), skipping the current video and de-duplicating.
* Comments token: in `engagementPanels`, the panel whose `panelIdentifier` is
  `comment-item-section`; the token is in
  `reloadContinuationData.continuation` or `continuationCommand.token`.

A second `POST /youtubei/v1/next` with `{"continuation": "<token>"}` returns
comments. They sit under
`continuationContents.sectionListContinuation.contents[].commentThreadRenderer.
comment.commentRenderer` (or `commentRenderer` directly). The parser reads
`authorText`, `contentText` (in `runs[].text`), `publishedTimeText` and
`voteCount`. A `nextContinuationData.continuation` token is available for more
comments; the current UI shows the first page (up to 12).

## 6. Player (streams)

```json
POST /youtubei/v1/player
{
  "videoId": "<11-character id>",
  "context": { "client": { ...VISIONOS... } },
  "contentCheckOk": true,
  "racyCheckOk": true
}
```

The VISIONOS context includes
`"deviceMake":"Apple","deviceModel":"RealityDevice17,1","osName":"visionOS",
"osVersion":"26.5.23O471"` and a Safari user agent (both in the JSON and the
HTTP `User-Agent` header). The reply gives:

* `playabilityStatus.status` and `.reason` (`OK`, `UNPLAYABLE`,
  `LOGIN_REQUIRED`, ...)
* `videoDetails`: `videoId`, `title`, `author`, `lengthSeconds`, `isLive`,
  `isLiveContent`, `shortDescription`
* `streamingData.hlsManifestUrl` - an HLS master playlist (used for VOD and
  live)
* `streamingData.adaptiveFormats[]` - separate video/audio streams with
  `mimeType`, `qualityLabel`, width/height (the parser reads the best H.264
  label for display; the streams are not muxed and are not played directly)
* `streamingData.formats[]` - muxed streams on clients that return them
  (prefer `itag: 18`, 360p MP4 with H.264 + AAC).
* `captions.playerCaptionsTracklistRenderer.captionTracks[]` - one entry per
  subtitle track with `baseUrl`, `name.runs[].text` (or `simpleText`),
  `languageCode`, `vssId` and `kind` (`asr` for auto-generated).

### Audio language and subtitles (Windows)

* **Audio:** when a video has several audio languages, the HLS master playlist
  has multiple `#EXT-X-MEDIA:TYPE=AUDIO` lines with the same `GROUP-ID`. The
  dubbed track usually comes first (`NAME="American English - dubbed-auto"`,
  `LANGUAGE="en-US"`); the original track has `- original` in its `NAME` (for
  example `NAME="Português (Brasil) - original"`, `LANGUAGE="pt-BR"`). The
  `adaptiveFormats[]` entries carry the same split with
  `audioTrack.displayName` (e.g. "English (US)" vs "Portuguese (BR) original") and
  `audioIsDefault`. The proxy writes only the rendition whose `NAME` contains
  "original" (case-insensitive), else one with `DEFAULT=YES`, else the first
  one of the group.
* **Subtitles:** fetch a track's `baseUrl` with `&fmt=json3` (append `?fmt=json3`
  if the URL has no query). The reply is JSON with `events[]`; each event has
  `tStartMs`, `dDurationMs` and `segs[].utf8` (join the segments; the text may
  contain `\n`). Empty events and events without `segs` are skipped. In the
  player reply the first non-`asr` track matching the user's language is
  selected by default; `CMD_CC` (22) cycles off -> track 0 -> track 1 ... ->
  off. The `baseUrl` expires with the player response, so fetch cues right
  after calling the player endpoint.

If the VISIONOS reply has no usable manifest, the code asks `ANDROID_VR` and
uses its muxed `itag 18` URL when present.

### Playing the stream (Windows proxy)

Qt Multimedia (FFmpeg backend) cannot fetch the YouTube URLs directly: they
need specific headers/user agent, and HLS needs a lot of URL rewriting. So
`platform/windows/app.py` runs a local HTTP proxy on `127.0.0.1`:

1. The player registers the master manifest URL and gives Qt
   `http://127.0.0.1:<port>/u/1.m3u8`.
2. The proxy fetches with the Safari user agent (no `Range` for playlists -
   googlevideo would answer `206` with only part of the playlist).
3. **Master playlist:** YouTube's master has 20+ variants (VP9/AV1/H.264 at
   many sizes). FFmpeg probes every one before starting. The proxy rewrites
   the master to a small one: one H.264 variant (720p when available) and
   its matching audio rendition, dropping subtitles and other variants. If
   the audio group has several languages, the rendition marked "original" is
   chosen (the first line is often a dubbed-auto track).
4. **Media playlists:** every segment URL is replaced with a local URL that
   keeps the segment extension (`.ts`, `.m4s`, ...). FFmpeg's HLS demuxer
   rejects segment URLs without a known extension.
5. **Segments:** the proxy forwards the request (including `Range`) to
   `googlevideo.com` with the Safari user agent. If the upstream reply has no
   `Content-Length`, the body is read whole and sent with one. Every reply
   sends `Connection: close`.
6. Qt's FFmpeg backend decodes the H.264/AAC HLS stream and draws it in the
   QML `VideoOutput` (`qml/VideoView.qml`).

The Sensus build calls the same player API and shows the stream that was
chosen (quality/live), but it keeps a transport clock only - it does not
decode video. See `docs/DETAILS.md`.

## 7. Google sign-in (OAuth device flow)

This is the "cookies or data" that gives VolvoYouTube the user's real
recommendations. Instead of copying browser cookies, the app uses Google's
device-code flow with the same public TV client that FourthTube uses:

```
Client ID:     652469312169-4lvs9bnhr9lpns9v451j5oivd81vjvu1.apps.googleusercontent.com
Client secret: 3fTWrBJI5Uojm1TK7_iJCW5Z
Scope:         https://www.googleapis.com/auth/youtube
Device code:   POST https://www.youtube.com/o/oauth2/device/code
Token:         POST https://www.youtube.com/o/oauth2/token
```

1. **Start:** `POST device/code` as
   `application/x-www-form-urlencoded` with `client_id`, `scope`, `device_id`
   and `device_model`. The reply has `device_code`, `user_code` (e.g.
   `SQS-FKT-DYZB`), `verification_url` (`https://www.google.com/device`),
   `expires_in` and `interval`.
2. The user opens <https://www.google.com/device> on a phone or computer and
   enters the code. The Settings page shows the code and URL. On Windows an
   "Open browser" button opens the page.
3. **Poll:** `POST token` with `client_id`, `client_secret`, `code` and
   `grant_type=http://oauth.net/grant_type/device/1.0`. While the user has not
   entered the code, the token endpoint answers **HTTP 200** with
   `{"error":"authorization_pending", ...}` - this is not a failure. Keep
   polling every `interval` seconds (`slow_down` adds 5 s).
4. **Success:** the reply has `access_token`, `refresh_token` and
   `expires_in`. Store `refresh_token` and `access_token` in
   `oauth.txt`:
   * Windows: `%LOCALAPPDATA%\VolvoYouTube\oauth.txt`
   * Sensus: `<package>\data\oauth.txt`
5. **Use:** send `Authorization: Bearer <access_token>` on the
   `ANDROID_VR` browse (home), next and comments requests. Search and the
   VISIONOS player call stay anonymous.
6. **Refresh:** when the access token is about to expire (or a request
   returns `401`), `POST token` with `grant_type=refresh_token`,
   `client_id`, `client_secret`, `refresh_token`. If Google returns
   `invalid_grant`, clear the tokens and show "Google sign-in expired. Sign in
   again."
7. **Sign out:** the app deletes `oauth.txt` and reloads the anonymous home
   feed.

The token is only stored on the device. Logs never include token values or
the device code.

## 8. Thumbnails

`https://i.ytimg.com/vi/<videoId>/mqdefault.jpg` (320x180). Both builds download
thumbnails with a regular GET, cache them (32 MB LRU in the cache folder) and
show them from the cache. Failed downloads just leave the placeholder with
the video's first letter.

## 9. Request limits and errors

* All parsers use fixed-size buffers and predictable limits (`LIST_MAX 40`,
  `SUG_MAX 20`, `COMMENT_MAX 12`, `HIST_MAX 20`).
* HTTP reply cap on Sensus is 900 KB; a typical home/search reply is
  60-600 KB.
* Timeouts are 20 seconds. Network errors are mapped to short messages
  (`network timeout`, `YouTube unreachable`, `TLS certificate check failed`)
  and shown in the status/warning lines.
* The Sensus HTTPS client checks the real certificate chain against 113
  Mozilla trust anchors and the hostname, using BearSSL.

## 10. Reference and changes

If YouTube changes a layout, search the live JSON for the renderer name and
update both parsers (`core/vu_youtube.c` and `platform/windows/app.py`). Useful
commands for checking live replies while developing:

```
python platform/windows/app.py --selftest        # home, search, watch, comments, player, proxy
python build.py test                               # parser tests against fixed fixtures
```

FourthTube's parser code lives in `source/youtube_parser` and its OAuth code
in `source/oauth` in its repository; it is the reference for the request
shapes used here.
