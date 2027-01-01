#!/usr/bin/env python3
"""VolvoYouTube for Windows.

This runs the same QML user interface as the car app (qml/main.qml) in a
normal Windows window. It needs Python 3.9+ and PySide6:

    python build.py setup           (installs PySide6 and the build helpers)
    python build.py win             (starts this program)

It uses YouTube's Innertube API directly (no HTML/JS, no web view):
  * search: MWEB client
  * home recommendations, watch page (next), comments: ANDROID_VR client
  * playback: VISIONOS client (HLS manifest, H.264 + AAC), ANDROID_VR fallback
  * personalized home: Google device-code sign-in (OAuth token stored locally)

Playback goes through a small local HTTP proxy that fetches googlevideo URLs
with a browser user agent and rewrites HLS manifests. Qt Multimedia then
plays real video and sound. Watch history, thumbnails, settings and the
Google sign-in tokens stay in %LOCALAPPDATA%\\VolvoYouTube.
"""
import bisect
import hashlib
import json
import os
import queue
import re
import shutil
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import webbrowser
from collections import OrderedDict
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CLIENT_NAME = "VolvoYouTube"
CLIENT_VERSION = "0.1.0"
UA = "Mozilla/5.0 (Linux; Android 12; Quest 3) AppleWebKit/537.36"
VUA = ("Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 "
       "(KHTML, like Gecko) Version/26.0 Safari/605.1.15")
API_KEY = "AIzaSyAO_FJ2SlqU8Q4STEHLGCilw_Y9_11qcW8"
INNERTUBE = "https://www.youtube.com/youtubei/v1/"
VISITOR_URL = "https://www.youtube.com/sw.js_data"
THUMB_BASE = "https://i.ytimg.com/vi/"

# Google OAuth device flow (same public TV client that FourthTube uses)
OAUTH_CLIENT_ID = "652469312169-4lvs9bnhr9lpns9v451j5oivd81vjvu1.apps.googleusercontent.com"
OAUTH_CLIENT_SECRET = "3fTWrBJI5Uojm1TK7_iJCW5Z"
OAUTH_DEVICE_URL = "https://www.youtube.com/o/oauth2/device/code"
OAUTH_TOKEN_URL = "https://www.youtube.com/o/oauth2/token"
OAUTH_SCOPE = "https://www.googleapis.com/auth/youtube"
OAUTH_GRANT_DEVICE = "http://oauth.net/grant_type/device/1.0"

CACHE_CAP = 32 * 1024 * 1024
LIST_MAX = 40
SUG_MAX = 20
COMMENT_MAX = 12
CAPTION_MAX = 4000
HIST_MAX = 20
DOWNLOAD_RESERVE_BYTES = 500 * 1024 * 1024  # never fill the disk closer than this
STREAM_CACHE_WINDOW_MS = 120000
STREAM_CACHE_MAX_BYTES = 32 * 1024 * 1024
STREAM_CACHE_MAX_SEGMENT_BYTES = 16 * 1024 * 1024
STREAM_CACHE_MAX_ENTRIES = 256


class DownloadCancelled(Exception):
    pass

ROOT = Path(__file__).resolve().parents[2]
QML_MAIN = ROOT / "qml" / "main.qml"

# Command numbers, same as src/app.h
CMD_TEST = 1
CMD_HOME = 2
CMD_SEARCH = 3
CMD_HISTORY = 4
CMD_OPEN_ITEM = 5
CMD_OPEN_SUGGESTION = 6
CMD_BACK = 7
CMD_PLAY = 8
CMD_TOGGLE = 9
CMD_STOP = 10
CMD_SEEK = 11
CMD_CLEAR_CACHE = 12
CMD_DEMO = 13  # removed: ignored when received
CMD_REFRESH_LOG = 14
CMD_GOTO = 15
CMD_CLEAR_HISTORY = 16
CMD_RETRY = 17
CMD_SIGN_IN = 18
CMD_SIGN_OUT = 19
CMD_CANCEL_SIGNIN = 20
CMD_OPEN_DEVICE = 21
CMD_CC = 22  # cycle subtitles: Off -> track 0 -> track 1 ... -> Off
CMD_DOWNLOAD = 23
CMD_CANCEL_DOWNLOAD = 24
CMD_DELETE_DOWNLOAD = 25
CMD_DOWNLOADS = 27  # show the Downloads tab list

# Internal worker commands
CMD_FINISHED = 100
CMD_PLAY_ERROR = 101

SCREEN_HOME, SCREEN_DETAIL, SCREEN_PLAYER, SCREEN_SETTINGS = 0, 1, 2, 3


# ---------------------------------------------------------------------------
# Small helpers and FourthTube-style parsers
# ---------------------------------------------------------------------------


def fmt_ticks(ticks):
    s = max(0, int(ticks) // 10000000)
    h, m, sec = s // 3600, (s % 3600) // 60, s % 60
    if h:
        return "%d:%02d:%02d" % (h, m, sec)
    return "%d:%02d" % (m, sec)


def fmt_ms(ms):
    return fmt_ticks(max(0, int(ms)) * 10000)


def fmt_bytes(n):
    try:
        n = float(n)
    except (TypeError, ValueError):
        return "0 B"
    if n >= 1024.0 ** 4:
        return "%.1f TB" % (n / 1024.0 ** 4)
    if n >= 1024.0 ** 3:
        return "%.1f GB" % (n / 1024.0 ** 3)
    if n >= 1024.0 ** 2:
        return "%.1f MB" % (n / 1024.0 ** 2)
    if n >= 1024.0:
        return "%.0f kB" % (n / 1024.0)
    return "%.0f B" % n


def text_of(obj):
    if isinstance(obj, str):
        return obj
    if not isinstance(obj, dict):
        return ""
    for k in ("simpleText", "content"):
        v = obj.get(k)
        if isinstance(v, str):
            return v
    runs = obj.get("runs")
    if isinstance(runs, list):
        return "".join(r.get("text", "") for r in runs if isinstance(r, dict) and isinstance(r.get("text"), str))
    if "text" in obj:
        return text_of(obj["text"])
    return ""


def make_item(r):
    """Parse a videoWithContextRenderer or compactVideoRenderer."""
    vid = r.get("videoId") or ""
    if not isinstance(vid, str) or not vid:
        return None
    title = text_of(r.get("title")) or text_of(r.get("headline"))
    author = (text_of(r.get("shortBylineText")) or text_of(r.get("bylineText"))
              or text_of(r.get("longBylineText")))
    duration = text_of(r.get("lengthText"))
    if not duration:
        for o in (r.get("thumbnailOverlays") or []):
            if isinstance(o, dict) and "thumbnailOverlayTimeStatusRenderer" in o:
                duration = text_of(o["thumbnailOverlayTimeStatusRenderer"].get("text"))
                if duration:
                    break
    views = text_of(r.get("shortViewCountText")) or text_of(r.get("viewCountText"))
    date = text_of(r.get("publishedTimeText"))
    live = "LIVE" in duration.upper() or "watching" in views.lower()
    if not views and live:
        views = "LIVE"
    if not title:
        return None
    return {
        "id": vid,
        "title": title,
        "author": author,
        "duration": duration,
        "views": views,
        "date": date,
        "live": bool(live),
        "thumb": THUMB_BASE + vid + "/mqdefault.jpg",
        "cover": "",
    }


def walk_items(obj, out, limit):
    """Collect video and channel renderers in depth-first order, skipping duplicates."""
    if isinstance(obj, dict):
        for ckey in ("compactChannelRenderer", "channelRenderer"):
            cr = obj.get(ckey)
            if isinstance(cr, dict):
                cid = cr.get("channelId") or ""
                if cid and not any(x["id"] == cid for x in out) and len(out) < limit:
                    thumbs = (cr.get("thumbnail") or {}).get("thumbnails") or []
                    cov = thumbs[-1].get("url", "") if thumbs else ""
                    if cov.startswith("//"):
                        cov = "https:" + cov
                    subs = text_of(cr.get("subscriberCountText") or cr.get("videoCountText"))
                    out.append({
                        "id": cid,
                        "isChannel": 1,
                        "title": text_of(cr.get("title") or cr.get("displayName")) or "Channel",
                        "name": text_of(cr.get("title") or cr.get("displayName")) or "Channel",
                        "author": subs or "YouTube Channel",
                        "duration": "CHANNEL",
                        "views": "",
                        "date": "",
                        "live": 0,
                        "cover": cov,
                    })
                return
        for key in ("videoWithContextRenderer", "compactVideoRenderer"):
            r = obj.get(key)
            if isinstance(r, dict):
                it = make_item(r)
                if it and not any(x["id"] == it["id"] for x in out) and len(out) < limit:
                    out.append(it)
                return
        for v in obj.values():
            walk_items(v, out, limit)
    elif isinstance(obj, list):
        for v in obj:
            walk_items(v, out, limit)


def walk_find_string(obj, key1, key2):
    """Find obj[key1][key2] (first non-empty string) anywhere in the tree."""
    result = [""]

    def rec(v):
        if result[0]:
            return
        if isinstance(v, dict):
            a = v.get(key1)
            if isinstance(a, dict):
                b = a.get(key2)
                if isinstance(b, str) and b:
                    result[0] = b
                    return
            for c in v.values():
                rec(c)
        elif isinstance(v, list):
            for c in v:
                rec(c)
    rec(obj)
    return result[0]


def find_continuation(data):
    """Find a continuation token for browsing (nextContinuationData / continuationCommand)."""
    tok = walk_find_string(data, "nextContinuationData", "continuation")
    if tok:
        return tok
    return walk_find_string(data, "continuationCommand", "token")


def parse_visitor(text):
    try:
        s = text
        if s.startswith(")]}'"):
            s = s[4:]
        s = s.lstrip("\r\n")
        data = json.loads(s)
        v = data[0][2][0][0][13]
        return v if isinstance(v, str) else ""
    except Exception:
        return ""


def parse_next(data, current_id=""):
    """Parse an ANDROID_VR watch (next) response: metadata, suggestions, comment token."""
    meta = {"title": "", "author": "", "views": "", "date": "", "description": "",
            "likes": "", "dislikes": "", "commentsTotal": ""}
    sugs = []

    def rec(v):
        if isinstance(v, dict):
            m = v.get("videoMetadataRenderer")
            if isinstance(m, dict) and not meta["title"] and not meta["views"]:
                meta["title"] = text_of(m.get("title"))
                meta["views"] = text_of(m.get("viewCountText")) or text_of(m.get("shortViewCountText"))
                meta["description"] = text_of(m.get("description"))
                meta["date"] = text_of(m.get("dateText"))
                ow = m.get("owner") or {}
                o = ow.get("videoOwnerRenderer") if isinstance(ow, dict) else None
                if isinstance(o, dict):
                    meta["author"] = text_of(o.get("title"))
                lb = m.get("likeButton") or {}
                lr = lb.get("likeButtonRenderer") if isinstance(lb, dict) else None
                if isinstance(lr, dict):
                    meta["likes"] = text_of(lr.get("likeCountText")) or \
                                    text_of(lr.get("likeCountWithLikeText"))
                    if not meta["likes"] and isinstance(lr.get("likeCount"), int):
                        meta["likes"] = str(lr["likeCount"])
                    # YouTube stopped publishing dislike counts; read one when
                    # an API reply still has it.
                    meta["dislikes"] = text_of(lr.get("dislikeCountText")) or \
                                       text_of(lr.get("dislikeCountWithDislikeText"))
                    if not meta["dislikes"] and isinstance(lr.get("dislikeCount"), int):
                        meta["dislikes"] = str(lr["dislikeCount"])
                return
            m = v.get("videoMetadataViewModel")
            if isinstance(m, dict) and not meta["title"]:
                meta["title"] = text_of(m.get("title"))
                sub = (m.get("videoSubtitle") or {}).get("videoSubtitleViewModel") or {}
                if isinstance(sub, dict):
                    meta["author"] = text_of(sub.get("subtitle")) or meta["author"]
                    meta["views"] = text_of(sub.get("viewCount")) or meta["views"]
                return
            for key in ("compactVideoRenderer", "videoWithContextRenderer"):
                r = v.get(key)
                if isinstance(r, dict):
                    it = make_item(r)
                    if it and it["id"] != current_id and not any(x["id"] == it["id"] for x in sugs) and len(sugs) < SUG_MAX:
                        sugs.append(it)
                    return
            m = v.get("videoDescriptionHeaderRenderer")
            if isinstance(m, dict):
                if not meta["title"]:
                    meta["title"] = text_of(m.get("title"))
                if not meta["author"]:
                    meta["author"] = text_of(m.get("channel"))
                if not meta["views"]:
                    meta["views"] = text_of(m.get("views"))
                if not meta["date"]:
                    meta["date"] = text_of(m.get("publishDate"))
            m = v.get("expandableVideoDescriptionBodyRenderer")
            if isinstance(m, dict) and not meta["description"]:
                meta["description"] = text_of(m.get("descriptionBodyText")) or text_of(m.get("attributedDescriptionBodyText"))
            for c in v.values():
                rec(c)
        elif isinstance(v, list):
            for c in v:
                rec(c)
    rec(data)

    token = ""

    def find_panel(v):
        nonlocal token
        if token:
            return
        if isinstance(v, dict):
            pid = v.get("panelIdentifier")
            if pid == "comment-item-section":
                token = walk_find_string(v, "reloadContinuationData", "continuation") or \
                        walk_find_string(v, "continuationCommand", "token")
                hdr = {}

                def find_hdr(q):
                    nonlocal hdr
                    if isinstance(q, dict):
                        if isinstance(q.get("engagementPanelTitleHeaderRenderer"), dict):
                            hdr = q["engagementPanelTitleHeaderRenderer"]
                            return
                        for z in q.values():
                            find_hdr(z)
                    elif isinstance(q, list):
                        for z in q:
                            find_hdr(z)
                find_hdr(v)
                if isinstance(hdr, dict):
                    meta["commentsTotal"] = text_of(hdr.get("contextualInfo"))
                if token:
                    return
            for c in v.values():
                find_panel(c)
        elif isinstance(v, list):
            for c in v:
                find_panel(c)
    find_panel(data)
    return meta, sugs, token


def parse_player(data, video):
    """Parse a player response; fills video dict fields. Returns True if a stream exists."""
    ps = data.get("playabilityStatus") or {}
    video["playability_status"] = ps.get("status") or ""
    video["playability_reason"] = ps.get("reason") or ""
    vd = data.get("videoDetails") or {}
    if isinstance(vd, dict):
        if not video.get("title"):
            video["title"] = vd.get("title") or ""
        if not video.get("author"):
            video["author"] = vd.get("author") or ""
        if vd.get("videoId"):
            video["id"] = vd.get("videoId") or video.get("id") or ""
        sec = int(vd.get("lengthSeconds") or 0)
        if sec > 0:
            video["duration_ms"] = sec * 1000
        video["is_live"] = bool(vd.get("isLive") or vd.get("isLiveContent") or video.get("is_live"))
        if not video.get("description"):
            video["description"] = vd.get("shortDescription") or ""
    sd = data.get("streamingData") or {}
    video["video_url"] = ""
    video["hls_url"] = ""
    pick = None
    formats = sd.get("formats") if isinstance(sd, dict) else []
    if isinstance(formats, list):
        for f in formats:
            if not isinstance(f, dict) or not f.get("url"):
                continue
            if f.get("itag") == 18:
                pick = f
                break
            mime = f.get("mimeType") or ""
            if pick is None and "video" in mime and "mp4a" in mime:
                pick = f
    if pick:
        video["video_url"] = pick.get("url") or ""
        video["quality"] = pick.get("qualityLabel") or ("%dp" % int(pick.get("height") or 0))
        video["width"] = int(pick.get("width") or 0)
        video["height"] = int(pick.get("height") or 0)
    if isinstance(sd, dict) and isinstance(sd.get("hlsManifestUrl"), str):
        video["hls_url"] = sd.get("hlsManifestUrl") or ""
    if isinstance(sd, dict) and isinstance(sd.get("hls_manifest_url"), str) and not video["hls_url"]:
        video["hls_url"] = sd.get("hls_manifest_url") or ""
    if video["hls_url"] and not video.get("quality"):
        choices = []
        for f in (sd.get("adaptiveFormats") if isinstance(sd, dict) else []) or []:
            mime = f.get("mimeType") or "" if isinstance(f, dict) else ""
            if not isinstance(f, dict) or not any(codec in mime for codec in ("avc1", "vp09")):
                continue
            label = f.get("qualityLabel") or ""
            match = re.search(r"(\d+)", label)
            height = int(f.get("height") or (match.group(1) if match else 0))
            if label:
                low = 0 < height <= 360
                choices.append((0 if low else 1, -height if low else (height or 1000000), label))
        if choices:
            best = min(choices)
            video["quality"] = "HLS " + best[2] if best[0] == 0 else "HLS (360p target)"
        else:
            video["quality"] = "HLS (360p target)"
    # Subtitle tracks. The VISIONOS response lists them with a baseUrl that
    # returns json3 cues when fmt=json3 is added.
    caps = data.get("captions") or {}
    tl = (caps.get("playerCaptionsTracklistRenderer") if isinstance(caps, dict) else None) or {}
    tracks = []
    for t in (tl.get("captionTracks") if isinstance(tl, dict) else None) or []:
        if not isinstance(t, dict):
            continue
        url = t.get("baseUrl") or ""
        if not url:
            continue
        name = text_of(t.get("name")) or t.get("languageCode") or "Subtitles"
        tracks.append({
            "url": url,
            "name": name,
            "lang": t.get("languageCode") or "",
            "asr": bool(t.get("kind") == "asr"),
        })
    if tracks:
        video["caption_tracks"] = tracks
    if not pick and not video["hls_url"]:
        for f in (sd.get("adaptiveFormats") if isinstance(sd, dict) else []) or []:
            if isinstance(f, dict) and "video" in (f.get("mimeType") or "") and "avc1" in (f.get("mimeType") or ""):
                video["quality"] = f.get("qualityLabel") or video.get("quality") or "360p"
                break
    has = bool(video["video_url"] or video["hls_url"])
    if not has and not video.get("playability_reason"):
        video["playability_reason"] = ("Live stream without a playable manifest"
                                       if video.get("is_live") else "No playable stream for this video")
    return has


def parse_comments(data):
    comments = []

    def rec(v):
        if isinstance(v, dict):
            th = v.get("commentThreadRenderer")
            if isinstance(th, dict):
                c = th.get("comment") or {}
                cr = c.get("commentRenderer") if isinstance(c, dict) else None
                if not isinstance(cr, dict):
                    cr = th.get("commentRenderer")
                if isinstance(cr, dict) and len(comments) < COMMENT_MAX:
                    text = text_of(cr.get("contentText"))
                    if text:
                        comments.append({
                            "author": text_of(cr.get("authorText")),
                            "text": text,
                            "date": text_of(cr.get("publishedTimeText")),
                            "likes": text_of(cr.get("voteCount")),
                        })
                return
            cr = v.get("commentRenderer")
            if isinstance(cr, dict):
                text = text_of(cr.get("contentText"))
                if text and len(comments) < COMMENT_MAX:
                    comments.append({
                        "author": text_of(cr.get("authorText")),
                        "text": text,
                        "date": text_of(cr.get("publishedTimeText")),
                        "likes": text_of(cr.get("voteCount")),
                    })
                return
            for c in v.values():
                rec(c)
        elif isinstance(v, list):
            for c in v:
                rec(c)
    rec(data)
    nxt = walk_find_string(data, "nextContinuationData", "continuation")
    return comments, nxt


def parse_json3_cues(text):
    """Parse YouTube timedtext json3 into a list of {start, dur, text} in ms."""
    try:
        data = json.loads(text)
    except ValueError:
        return []
    cues = []
    events = data.get("events") if isinstance(data, dict) else None
    for ev in events or []:
        if not isinstance(ev, dict):
            continue
        segs = ev.get("segs")
        if not isinstance(segs, list):
            continue
        s = "".join(seg.get("utf8") or "" for seg in segs if isinstance(seg, dict)).strip()
        s = " ".join(s.split())
        if not s:
            continue
        start = int(ev.get("tStartMs") or 0)
        dur = int(ev.get("dDurationMs") or 0)
        if dur <= 0:
            dur = 3000
        cues.append({"start": start, "dur": dur, "text": s})
    cues.sort(key=lambda c: c["start"])
    if len(cues) > CAPTION_MAX:
        cues = cues[:CAPTION_MAX]
    return cues


def duration_to_ms(s):
    parts = [0, 0, 0]
    np = 0
    cur = 0
    for ch in s or "":
        if ch.isdigit():
            cur = cur * 10 + int(ch)
        elif ch == ":":
            if np < 2:
                parts[np] = cur
                np += 1
            cur = 0
    parts[np] = cur
    if np == 2:
        return (parts[0] * 3600 + parts[1] * 60 + parts[2]) * 1000
    if np == 1:
        return (parts[0] * 60 + parts[1]) * 1000
    return cur * 1000


# ---------------------------------------------------------------------------
# Local stream proxy for Qt Multimedia
# ---------------------------------------------------------------------------


class StreamProxy:
    """Serves YouTube media URLs to QMediaPlayer through 127.0.0.1.

    googlevideo URLs are checked against a browser-like user agent and the
    HLS manifest points to many child playlists and segments. The proxy
    fetches everything with urllib and rewrites the manifest URLs to point
    back into the proxy, so Qt's FFmpeg backend plays the H.264/AAC ladder.
    Range requests are forwarded for seeking."""

    def __init__(self, backend):
        self.backend = backend
        self.urls = {}
        self.lock = threading.Lock()
        self.counter = 0
        self.segment_meta = {}
        self.segment_cache = OrderedDict()
        self.segment_cache_bytes = 0
        self.segment_cache_group_ms = {}
        self.server = None
        self.port = 0

    def start(self):
        import http.server
        proxy = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *args):
                pass

            def do_GET(self):
                proxy.handle(self, head=False)

            def do_HEAD(self):
                proxy.handle(self, head=True)

        try:
            self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
            self.port = self.server.server_address[1]
            threading.Thread(target=self.server.serve_forever, daemon=True).start()
            return True
        except Exception as e:  # noqa: BLE001
            self.backend.log_line("[proxy] start failed: %s" % e)
            return False

    @staticmethod
    def suffix_for(url):
        p = urllib.parse.urlparse(url).path.lower()
        if "/api/manifest/hls_" in p or p.endswith(".m3u8"):
            return ".m3u8"
        ext = os.path.splitext(p)[1]
        if ext in (".ts", ".mp4", ".m4s", ".aac", ".webm", ".mp3", ".vtt"):
            return ext
        return ".ts"

    def register(self, url, duration_ms=0, group=""):
        # FFmpeg's HLS demuxer checks the URL extension of each segment and
        # playlist, so the local URL keeps it (e.g. /u/12.m3u8 or /u/13.ts).
        with self.lock:
            self.counter += 1
            tok = str(self.counter)
            self.urls[tok] = url
            self.segment_meta[tok] = (int(duration_ms) if duration_ms > 0 else 2000, group or url)
        return "http://127.0.0.1:%d/u/%s%s" % (self.port, tok, self.suffix_for(url))

    def register_file(self, path):
        """Serve a downloaded local file (playlist or segment) through the proxy."""
        path = Path(path)
        with self.lock:
            self.counter += 1
            tok = str(self.counter)
            self.urls[tok] = ("file", str(path))
        return "http://127.0.0.1:%d/u/%s%s" % (self.port, tok, self.suffix_for(path.as_posix()))

    def _cache_remove_locked(self, url):
        item = self.segment_cache.pop(url, None)
        if item is None:
            return
        data, duration_ms, group = item
        self.segment_cache_bytes -= len(data)
        remaining = self.segment_cache_group_ms.get(group, 0) - duration_ms
        if remaining > 0:
            self.segment_cache_group_ms[group] = remaining
        else:
            self.segment_cache_group_ms.pop(group, None)

    def _cache_get(self, url):
        with self.lock:
            item = self.segment_cache.get(url)
            if item is None:
                return None
            self.segment_cache.move_to_end(url)
            return item[0]

    def _cache_put(self, url, data, duration_ms, group):
        if not data or len(data) > STREAM_CACHE_MAX_BYTES:
            return
        duration_ms = max(1, min(int(duration_ms or 2000), STREAM_CACHE_WINDOW_MS))
        group = group or url
        with self.lock:
            self._cache_remove_locked(url)
            self.segment_cache[url] = (data, duration_ms, group)
            self.segment_cache_bytes += len(data)
            self.segment_cache_group_ms[group] = self.segment_cache_group_ms.get(group, 0) + duration_ms
            while self.segment_cache_group_ms.get(group, 0) > STREAM_CACHE_WINDOW_MS:
                oldest = next((key for key, item in self.segment_cache.items() if item[2] == group), None)
                if oldest is None:
                    break
                self._cache_remove_locked(oldest)
            while (self.segment_cache_bytes > STREAM_CACHE_MAX_BYTES or
                   len(self.segment_cache) > STREAM_CACHE_MAX_ENTRIES):
                oldest = next(iter(self.segment_cache), None)
                if oldest is None:
                    break
                self._cache_remove_locked(oldest)

    @staticmethod
    def _segment_content_type(path, upstream=""):
        if upstream:
            return upstream
        ext = os.path.splitext(path)[1].lower()
        if ext == ".ts":
            return "video/mp2t"
        if ext == ".aac":
            return "audio/aac"
        return "application/octet-stream"

    def _send_segment(self, h, path, data, content_type="", range_header=""):
        start, end = 0, len(data) - 1
        status = 200
        match = re.fullmatch(r"bytes=(\d*)-(\d*)", range_header.strip()) if range_header else None
        if range_header and not match:
            h.send_error(416)
            return
        if match:
            if match.group(1):
                start = int(match.group(1))
                end = int(match.group(2)) if match.group(2) else len(data) - 1
            else:
                suffix = int(match.group(2) or 0)
                if suffix <= 0:
                    h.send_error(416)
                    return
                start = max(0, len(data) - suffix)
                end = len(data) - 1
            if start >= len(data) or end < start:
                h.send_error(416)
                return
            end = min(end, len(data) - 1)
            status = 206
        body = data[start:end + 1] if data else b""
        h.send_response(status)
        h.send_header("Content-Type", self._segment_content_type(path, content_type))
        h.send_header("Content-Length", str(len(body)))
        h.send_header("Accept-Ranges", "bytes")
        if status == 206:
            h.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, len(data)))
        h.send_header("Access-Control-Allow-Origin", "*")
        h.send_header("Connection", "close")
        h.end_headers()
        h.close_connection = True
        try:
            h.wfile.write(body)
        except Exception:
            pass

    @staticmethod
    def parse_master(text):
        lines = text.splitlines()
        medias = []
        entries = []
        i = 0
        while i < len(lines):
            line = lines[i]
            if line.startswith("#EXT-X-MEDIA:"):
                medias.append(line)
            elif line.startswith("#EXT-X-STREAM-INF:"):
                j = i + 1
                while j < len(lines) and (not lines[j].strip() or lines[j].startswith("#")):
                    j += 1
                uri = lines[j].strip() if j < len(lines) else ""
                entries.append((line, uri))
                i = j
            i += 1
        return medias, entries

    @staticmethod
    def variant_candidates(entries):
        """Prefer variants at or below 360p, then codec compatibility and size."""
        def score(inf):
            m = re.search(r"RESOLUTION=(\d+)x(\d+)", inf)
            h = int(m.group(2)) if m else 0
            return h

        def rank(inf):
            if "avc1" in inf:
                return 0
            if "vp09" in inf:
                return 1
            return 2

        def bandwidth(inf):
            m = re.search(r"BANDWIDTH=(\d+)", inf)
            return int(m.group(1)) if m else 1000000000

        def key(e):
            height = score(e[0])
            low = 0 < height <= 360
            if low:
                return (0, -height, bandwidth(e[0]), rank(e[0]))
            return (1, height if height else 1000000, bandwidth(e[0]), rank(e[0]))

        cands = [(inf, uri) for inf, uri in entries if uri]
        cands.sort(key=key)
        return cands

    @staticmethod
    def pick_variant(entries):
        """Best low-bitrate variant, preferring H.264 at or below 360p."""
        cands = StreamProxy.variant_candidates(entries)
        return cands[0] if cands else None

    @staticmethod
    def pick_audio(medias, inf):
        """Audio rendition for a variant: prefer the original track, then default."""
        am = re.search(r'AUDIO="([^"]+)"', inf or "")
        group = am.group(1) if am else ""
        audio = []
        for media in medias:
            if "TYPE=AUDIO" not in media:
                continue
            gm = re.search(r'GROUP-ID="([^"]+)"', media)
            audio.append((media, gm.group(1) if gm else ""))

        def is_original(media):
            return "original" in media.lower()

        # Dubbed audio is listed first in the master playlist. Prefer the
        # track whose NAME marks it as original (for example
        # "Portugues (Brasil) - original"), then DEFAULT=YES, then the
        # first track of the chosen video variant's audio group.
        order = [
            [m for m, g in audio if (not group or g == group) and is_original(m)],
            [m for m, g in audio if is_original(m)],
            [m for m, g in audio if (not group or g == group) and "DEFAULT=YES" in m],
            [m for m, g in audio if (not group or g == group)],
            [m for m, g in audio if "DEFAULT=YES" in m],
            [m for m, g in audio],
        ]
        for cand in order:
            if cand:
                return cand[0]
        return None

    def rewrite_master(self, text, base_url):
        """Keep one low-bitrate video variant (360p preferred) and its audio.

        The YouTube master playlist lists 20+ variants (VP9, AV1, 144p..2160p).
        FFmpeg probes every one of them before playback starts, which takes
        far too long, so the proxy serves a small master with one video and
        one audio playlist."""
        medias, entries = self.parse_master(text)
        best = None
        for cand_inf, cand_uri in self.variant_candidates(entries):
            u = urllib.parse.urljoin(base_url, cand_uri)
            try:
                req = urllib.request.Request(u, headers={"User-Agent": VUA, "Accept": "*/*"})
                with urllib.request.urlopen(req, timeout=5) as r:
                    if r.status == 200:
                        best = (cand_inf, cand_uri)
                        break
            except Exception:  # noqa: BLE001
                continue
        if best is None:
            best = self.pick_variant(entries)
        out = ["#EXTM3U", "#EXT-X-INDEPENDENT-SEGMENTS"]
        if best is not None:
            inf, uri = best
            chosen = self.pick_audio(medias, inf)
            if chosen is not None:
                def repl(m):
                    u = urllib.parse.urljoin(base_url, m.group(1))
                    return 'URI="%s"' % self.register(u)
                out.append(re.sub(r'URI="([^"]+)"', repl, chosen))
            out.append(inf)
            out.append(self.register(urllib.parse.urljoin(base_url, uri)))
        return "\n".join(out) + "\n"

    def rewrite_local_manifest(self, text, playlist_path):
        """Point a saved playlist's relative URIs at the local file server."""
        parent = playlist_path.parent

        def map_ref(ref):
            if "://" in ref or ref.startswith("/"):
                return ref
            cand = parent / ref
            if cand.is_file():
                return self.register_file(cand)
            return ref

        out = []
        for line in text.splitlines():
            if line.startswith("#"):
                def repl(m):
                    return 'URI="%s"' % map_ref(m.group(1))
                out.append(re.sub(r'URI="([^"]+)"', repl, line))
            elif line.strip():
                out.append(map_ref(line.strip()))
            else:
                out.append(line)
        return "\n".join(out) + "\n"

    def serve_file(self, h, path, head=False):
        """Serve a downloaded file to FFmpeg (playlists rewritten, range support)."""
        try:
            path = Path(path)
            if not path.is_file():
                h.send_error(404)
                return
            low = path.name.lower()
            if low.endswith(".m3u8"):
                text = path.read_text(encoding="utf-8", errors="replace")
                body = self.rewrite_local_manifest(text, path).encode("utf-8")
                h.send_response(200)
                h.send_header("Content-Type", "application/vnd.apple.mpegurl")
                h.send_header("Content-Length", str(len(body)))
                h.send_header("Access-Control-Allow-Origin", "*")
                h.send_header("Connection", "close")
                h.end_headers()
                h.close_connection = True
                if not head:
                    try:
                        h.wfile.write(body)
                    except Exception:
                        pass
                return
            data = path.read_bytes()
            total = len(data)
            start, end = 0, total - 1
            status = 200
            rng = h.headers.get("Range") or ""
            m = re.match(r"bytes=(\d*)-(\d*)", rng)
            if m and total > 0:
                if m.group(1):
                    start = int(m.group(1))
                if m.group(2):
                    end = min(int(m.group(2)), total - 1)
                if start > end or start >= total:
                    h.send_error(416)
                    return
                status = 206
            body = data[start:end + 1] if total > 0 else b""
            if low.endswith(".ts"):
                ctype = "video/mp2t"
            elif low.endswith((".m4s", ".mp4", ".aac")):
                ctype = "audio/mp4"
            else:
                ctype = "application/octet-stream"
            h.send_response(status)
            h.send_header("Content-Type", ctype)
            h.send_header("Content-Length", str(len(body)))
            h.send_header("Accept-Ranges", "bytes")
            if status == 206:
                h.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, total))
            h.send_header("Access-Control-Allow-Origin", "*")
            h.send_header("Connection", "close")
            h.end_headers()
            h.close_connection = True
            if not head:
                try:
                    h.wfile.write(body)
                except Exception:
                    pass
        except Exception as e:  # noqa: BLE001
            self.backend.log_line("[proxy] local file failed: %s" % e)
            try:
                h.send_error(500)
            except Exception:
                pass

    def rewrite_manifest(self, text, base_url):
        if "#EXT-X-STREAM-INF:" in text:
            return self.rewrite_master(text, base_url)
        out = []
        duration_ms = 2000
        for line in text.splitlines():
            if line.startswith("#"):
                m = re.match(r"#EXTINF:([0-9]+(?:\.[0-9]+)?)", line)
                if m:
                    duration_ms = max(1, int(float(m.group(1)) * 1000 + 0.5))
                def repl(m):
                    u = urllib.parse.urljoin(base_url, m.group(1))
                    return 'URI="%s"' % self.register(u)
                line = re.sub(r'URI="([^"]+)"', repl, line)
                out.append(line)
            elif line.strip():
                out.append(self.register(urllib.parse.urljoin(base_url, line.strip()), duration_ms, base_url))
                duration_ms = 2000
            else:
                out.append(line)
        return "\n".join(out) + "\n"

    def handle(self, h, head=False):
        path = urllib.parse.urlparse(h.path).path
        m = re.match(r"^/u/(\d+)(?:\.[A-Za-z0-9]+)?$", path)
        if not m:
            h.send_error(404)
            return
        token = m.group(1)
        with self.lock:
            url = self.urls.get(token)
            duration_ms, group = self.segment_meta.get(token, (2000, ""))
        if not url:
            h.send_error(404)
            return
        if isinstance(url, tuple) and url[0] == "file":
            self.serve_file(h, url[1], head)
            return
        headers = {"User-Agent": VUA, "Accept": "*/*"}
        rng = h.headers.get("Range")
        ext = os.path.splitext(path)[1].lower()
        cacheable = not head and ext in (".ts", ".m4s", ".aac")
        if cacheable:
            cached = self._cache_get(url)
            if cached is not None:
                self._send_segment(h, path, cached, range_header=rng or "")
                return
        # HLS playlists must be fetched whole; FFmpeg sends Range: bytes=0-
        # for them and googlevideo would answer 206 with only part of the list.
        upath = urllib.parse.urlparse(url).path.lower()
        manifest_url = "/api/manifest/hls_" in upath or upath.endswith(".m3u8")
        if rng and not manifest_url and not cacheable:
            headers["Range"] = rng
        r = None
        last_err = None
        for attempt in range(2):
            try:
                r = urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=20)
                break
            except Exception as e:  # noqa: BLE001
                last_err = e
                if attempt == 0:
                    time.sleep(0.2)
        if r is None:
            self.backend.log_line("[proxy] fetch failed: %s" % last_err)
            try:
                h.send_error(502, "upstream error")
            except Exception:
                pass
            return
        final = r.geturl()
        ctype = (r.headers.get("Content-Type") or "").lower()
        lowpath = urllib.parse.urlparse(final).path.lower()
        is_hls = "mpegurl" in ctype or lowpath.endswith(".m3u8") or manifest_url
        if is_hls:
            try:
                text = r.read().decode("utf-8", "replace")
            except Exception as e:  # noqa: BLE001
                self.backend.log_line("[proxy] manifest read failed: %s" % e)
                h.send_error(502)
                return
            body = self.rewrite_manifest(text, final).encode("utf-8")
            h.send_response(200)
            h.send_header("Content-Type", "application/vnd.apple.mpegurl")
            h.send_header("Content-Length", str(len(body)))
            h.send_header("Access-Control-Allow-Origin", "*")
            h.send_header("Connection", "close")
            h.end_headers()
            h.close_connection = True
            if not head:
                try:
                    h.wfile.write(body)
                except Exception:
                    pass
            return
        status = getattr(r, "status", 200)
        if cacheable and status == 200:
            content_type = r.headers.get("Content-Type") or ""
            try:
                body = r.read()
            except Exception as e:  # noqa: BLE001
                self.backend.log_line("[proxy] segment read failed: %s" % e)
                r.close()
                h.send_error(502, "incomplete media segment")
                return
            r.close()
            if len(body) <= STREAM_CACHE_MAX_SEGMENT_BYTES:
                self._cache_put(url, body, duration_ms, group or url)
            self._send_segment(h, path, body, content_type, rng or "")
            return
        length = r.headers.get("Content-Length")
        buffered = None
        if not length and not head:
            # Some googlevideo replies are chunked; read them whole so the
            # reply to FFmpeg has a real Content-Length.
            try:
                buffered = r.read()
                length = str(len(buffered))
            except Exception:
                buffered = b""
                length = "0"
        h.send_response(status)
        h.send_header("Content-Type", r.headers.get("Content-Type") or "application/octet-stream")
        if length:
            h.send_header("Content-Length", length)
        for k in ("Content-Range", "Accept-Ranges"):
            v = r.headers.get(k)
            if v:
                h.send_header(k, v)
        h.send_header("Access-Control-Allow-Origin", "*")
        h.send_header("Connection", "close")
        h.end_headers()
        h.close_connection = True
        if head:
            return
        try:
            if buffered is not None:
                h.wfile.write(buffered)
            else:
                while True:
                    chunk = r.read(65536)
                    if not chunk:
                        break
                    h.wfile.write(chunk)
        except Exception:
            pass


# ---------------------------------------------------------------------------
# Backend: state, worker thread, YouTube client, OAuth, cache, history
# ---------------------------------------------------------------------------


class Backend:
    def __init__(self):
        self.lock = threading.RLock()
        la = os.environ.get("LOCALAPPDATA") or str(Path.home())
        self.data_dir = Path(la) / "VolvoYouTube"
        self.cache_dir = self.data_dir / "cache"
        self.log_path = self.data_dir / "VolvoYouTube.log"
        self.cfg_path = self.data_dir / "settings.txt"
        self.tok_path = self.data_dir / "oauth.txt"
        self.hist_path = self.data_dir / "history.txt"
        self.data_dir.mkdir(parents=True, exist_ok=True)
        self.cache_dir.mkdir(parents=True, exist_ok=True)

        self.cfg = {"lang": "en", "country": "US", "visitor": ""}
        self._load_config()
        self.visitor = self.cfg.get("visitor", "")

        # Google sign-in state
        self.access_token = ""
        self.refresh_token = ""
        self.token_exp = 0.0
        self.signed_in = False
        self.signin_active = False
        self.signin_code = ""
        self.signin_url = ""
        self.signin_device = ""
        self.signin_exp = 0.0
        self.signin_interval = 5
        self.next_poll = 0.0
        self.auth_error = ""
        self._load_tokens()

        self.queue = queue.Queue()
        self.stop_event = threading.Event()
        self.worker = None
        self.connected = False
        self.items = []
        self.suggestions = []
        self.comments = []
        self.current = {}
        self.history = []
        self.history_loaded = False
        self.selected = -1
        self.home_mode = 0
        self.playing = False
        self.paused = False
        self.pos_ticks = 0
        self.dur_ticks = 0
        self.target = {}
        self.pending = []
        self.proxy = StreamProxy(self)
        self.player_active = False
        self.caption_tracks = []
        self.caption_index = -1
        self.caption_cues = []

        # Offline downloads (downloads/<id>/ with local HLS files + index.json)
        self.downloads_dir = self.data_dir / "downloads"
        self.downloads_dir.mkdir(parents=True, exist_ok=True)
        self.download_index_path = self.downloads_dir / "index.json"
        self.downloads = []
        self.download_thread = None
        self.download_cancel = threading.Event()
        self.download_id = ""
        self.download_state = ""       # "" none, "downloading", "done", "error"
        self.download_progress = 0
        self.download_message = ""
        self.storage_free = 0
        self.storage_total = 0
        self._storage_at = 0.0
        self._load_downloads()
        self.root = None
        self.last_push = {}
        self.log_line("[log] VolvoYouTube Windows %s start" % CLIENT_VERSION)
        self.state = {
            "screen": SCREEN_HOME,
            "connected": 0,
            "playing": 0,
            "paused": 0,
            "status": "Loading home...",
            "warning": "",
            "home_json": "[]",
            "detail_json": "{}",
            "player_json": json.dumps({"title": "Nothing playing", "meta": "", "url": "",
                                       "pos": "0:00", "dur": "0:00", "playing": 0, "paused": 0,
                                       "hasStream": 0, "ccAvailable": 0, "ccOn": 0,
                                       "ccLabel": "", "subtitle": ""}),
            "settings_json": "{}",
            "cover_url": "",
            "log_text": "",
        }
        with self.lock:
            self._update_settings_json_locked()
        self._refresh_log_locked()

    # ---- config, tokens, log, small state helpers ----

    def _load_config(self):
        try:
            text = self.cfg_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return
        for line in text.splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                k, v = k.strip(), v.strip()
                if k in self.cfg:
                    self.cfg[k] = v

    def save_config(self):
        lines = ["lang=%s" % self.cfg.get("lang", "en"),
                 "country=%s" % self.cfg.get("country", "US"),
                 "visitor=%s" % self.cfg.get("visitor", "")]
        try:
            self.cfg_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
        except OSError:
            pass

    def _load_tokens(self):
        try:
            text = self.tok_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return
        vals = {}
        for line in text.splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                vals[k.strip()] = v.strip()
        self.refresh_token = vals.get("refresh_token", "")
        self.access_token = vals.get("access_token", "")
        try:
            self.token_exp = float(vals.get("expires_at", "0") or 0)
        except ValueError:
            self.token_exp = 0
        self.signed_in = bool(self.refresh_token or self.access_token)

    def _save_tokens(self):
        lines = ["refresh_token=%s" % self.refresh_token,
                 "access_token=%s" % self.access_token,
                 "expires_at=%d" % int(self.token_exp)]
        try:
            self.tok_path.write_text("\n".join(lines) + "\n", encoding="utf-8")
        except OSError:
            pass
        try:
            os.chmod(self.tok_path, 0o600)
        except OSError:
            pass

    def _clear_tokens(self):
        self.access_token = ""
        self.refresh_token = ""
        self.token_exp = 0
        self.signed_in = False
        try:
            self.tok_path.unlink()
        except OSError:
            pass

    def log_line(self, line):
        try:
            with open(self.log_path, "a", encoding="utf-8", errors="replace") as f:
                f.write(line + "\n")
        except OSError:
            pass

    def _refresh_log_locked(self):
        try:
            data = self.log_path.read_bytes()
            tail = data[-2600:] if len(data) > 2600 else data
            self.state["log_text"] = tail.decode("utf-8", errors="replace")
        except OSError:
            self.state["log_text"] = "(no log yet)"

    def set_status(self, text):
        with self.lock:
            self.state["status"] = text

    def set_warning(self, text):
        with self.lock:
            self.state["warning"] = text

    # ---- downloads and storage ----

    @staticmethod
    def _download_dir_name(vid):
        return re.sub(r"[^A-Za-z0-9_-]", "_", (vid or "video"))[:64]

    def _download_master(self, vid):
        return self.downloads_dir / self._download_dir_name(vid) / "master.m3u8"

    def _load_downloads(self):
        items = []
        try:
            data = json.loads(self.download_index_path.read_text(encoding="utf-8"))
            if isinstance(data, list):
                items = [d for d in data if isinstance(d, dict) and d.get("id")]
        except (OSError, ValueError):
            items = []
        self.downloads = [d for d in items if self._download_master(d.get("id")).is_file()]

    def _save_downloads(self):
        try:
            self.download_index_path.write_text(json.dumps(self.downloads, indent=1),
                                                encoding="utf-8")
        except OSError as e:
            self.log_line("[dl] index save failed: %s" % e)

    def get_download(self, vid):
        for d in self.downloads:
            if d.get("id") == vid:
                return d
        return None

    def _storage_update(self, force=False):
        now = time.time()
        if not force and now - self._storage_at < 1.0:
            return
        self._storage_at = now
        try:
            du = shutil.disk_usage(self.data_dir)
            self.storage_free = int(du.free)
            self.storage_total = int(du.total)
        except OSError:
            self.storage_free = 0
            self.storage_total = 0

    def storage_text(self):
        if self.storage_total > 0:
            return "%s free of %s" % (fmt_bytes(self.storage_free), fmt_bytes(self.storage_total))
        return ""

    def _update_settings_json_locked(self):
        self._storage_update()
        dl_bytes = 0
        for d in self.downloads:
            try:
                dl_bytes += int(d.get("sizeBytes") or 0)
            except (TypeError, ValueError):
                pass
        self.state["settings_json"] = json.dumps({
            "cacheKb": self.cache_total() // 1024,
            "connected": 1 if self.connected else 0,
            "lang": self.cfg.get("lang", "en"),
            "country": self.cfg.get("country", "US"),
            "history": len(self.history),
            "logPath": str(self.log_path),
            "signedIn": 1 if self.signed_in else 0,
            "signinActive": 1 if self.signin_active else 0,
            "signinCode": self.signin_code,
            "signinUrl": self.signin_url,
            "authError": self.auth_error,
            "storageText": self.storage_text(),
            "downloads": len(self.downloads),
            "downloadsSize": fmt_bytes(dl_bytes) if self.downloads else "",
        })

    def update_progress(self, pos_ticks=None, dur_ticks=None):
        with self.lock:
            if pos_ticks is not None:
                self.pos_ticks = max(0, int(pos_ticks))
            if dur_ticks is not None and dur_ticks > 0:
                self.dur_ticks = int(dur_ticks)
            self._update_player_json_locked()

    def _update_player_json_locked(self):
        t = self.target or {}
        v = self.current or {}
        meta_parts = []
        if t.get("quality"):
            meta_parts.append(t["quality"])
        if t.get("is_live"):
            meta_parts.append("LIVE")
        if t.get("stream_url"):
            if t.get("offline"):
                meta_parts.append("offline copy")
            else:
                meta_parts.append("HLS stream" if t.get("hls_url") else "mp4 stream")
        if t.get("error"):
            meta_parts.append(t["error"])
        cc_on = 1 if (self.caption_index >= 0 and self.caption_cues) else 0
        cc_label = "CC Off"
        if self.caption_index >= 0 and self.caption_index < len(self.caption_tracks):
            cc_label = "CC " + (self.caption_tracks[self.caption_index].get("name") or "On")
            if len(cc_label) > 22:
                cc_label = cc_label[:21] + "..."
        subtitle = ""
        if cc_on:
            ms = max(0, int(self.pos_ticks)) // 10000
            starts = [c["start"] for c in self.caption_cues]
            i = bisect.bisect_right(starts, ms) - 1
            if i >= 0:
                c = self.caption_cues[i]
                if c["start"] <= ms < c["start"] + c["dur"]:
                    subtitle = c["text"]
        self.state["player_json"] = json.dumps({
            "id": v.get("id", ""),
            "title": v.get("title", ""),
            "author": v.get("author", ""),
            "meta": " | ".join(meta_parts),
            "url": t.get("stream_url", ""),
            "pos": fmt_ticks(self.pos_ticks),
            "dur": fmt_ticks(self.dur_ticks),
            "playing": 1 if self.playing else 0,
            "paused": 1 if self.paused else 0,
            "hasStream": 1 if t.get("stream_url") else 0,
            "ccAvailable": 1 if self.caption_tracks else 0,
            "ccOn": cc_on,
            "ccLabel": cc_label,
            "subtitle": subtitle,
        })

    # ---- QML bridge ----

    def attach(self, root):
        self.root = root
        if root is not None:
            root.setProperty("videoView", "VideoView.qml")
        self.push(force=True)

    def on_qml_command(self):
        if self.root is None:
            return
        try:
            what = int(self.root.property("cmdWhat") or 0)
            value = int(self.root.property("cmdValue") or 0)
            cmd_text = str(self.root.property("cmdText") or "")
            search = cmd_text or str(self.root.property("searchText") or "")
        except Exception as e:  # noqa: BLE001
            self.log_line("[view] bad command properties: %s" % e)
            return
        self.log_line("[view] command %d value %d" % (what, value))
        if what == CMD_OPEN_DEVICE:
            url = self.signin_url or "https://www.google.com/device"
            try:
                webbrowser.open(url)
                self.set_status("Opened google.com/device in your browser. Enter the code.")
            except Exception as e:  # noqa: BLE001
                self.set_status("Open this address in a browser: %s" % url)
            return
        self.submit(what, value, search=search)

    def submit(self, what, value=0, search=""):
        self.queue.put({"what": int(what), "value": int(value), "search": search, "text": ""})

    def enqueue_internal(self, what, text=""):
        self.queue.put({"what": what, "value": 0, "search": "", "text": text})

    def take_pending(self):
        with self.lock:
            p = self.pending
            self.pending = []
        return p

    def push(self, force=False):
        if self.root is None:
            return
        with self.lock:
            self._update_settings_json_locked()
            vals = {
                "screen": int(self.state["screen"]),
                "connected": int(self.state["connected"]),
                "playing": int(self.state["playing"]),
                "paused": int(self.state["paused"]),
                "statusText": self.state["status"],
                "warningText": self.state["warning"],
                "homeJson": self.state["home_json"],
                "detailJson": self.state["detail_json"],
                "playerJson": self.state["player_json"],
                "settingsJson": self.state["settings_json"],
                "coverUrl": self.state["cover_url"],
                "logText": self.state["log_text"],
                "downloadId": self.download_id,
                "downloadState": self.download_state,
                "downloadProgress": int(self.download_progress),
                "downloadMessage": self.download_message,
            }
        for k, v in vals.items():
            if force or self.last_push.get(k) != v:
                try:
                    self.root.setProperty(k, v)
                    self.last_push[k] = v
                except Exception as e:  # noqa: BLE001
                    self.log_line("[view] set %s failed: %s" % (k, e))

    # ---- worker thread ----

    def start_worker(self):
        self.worker = threading.Thread(target=self._worker_loop, daemon=True)
        self.worker.start()

    def stop_worker(self):
        self.stop_event.set()
        if self.worker:
            self.worker.join(timeout=2)

    def _worker_loop(self):
        while not self.stop_event.is_set():
            try:
                cmd = self.queue.get(timeout=0.1)
            except queue.Empty:
                cmd = None
            if cmd is not None:
                try:
                    self.handle(cmd)
                except Exception as e:  # noqa: BLE001
                    self.log_line("[app] command %s failed: %s" % (cmd.get("what"), e))
                    self.set_status("Error: %s" % e)
            if self.signin_active and time.time() >= self.next_poll:
                try:
                    if self.poll_signin():
                        self.load_home()
                except Exception as e:  # noqa: BLE001
                    self.auth_error = str(e)
                    self.log_line("[auth] poll failed: %s" % e)

    # ---- HTTP ----

    def http(self, method, url, body=None, headers=None, timeout=20, raw=False):
        """Returns (status, body). status < 0 means a transport error."""
        h = {"User-Agent": UA, "Accept-Language": self.cfg.get("lang", "en") + ";q=0.9"}
        if headers:
            h.update(headers)
        data = None
        if body is not None:
            data = body.encode("utf-8") if isinstance(body, str) else body
            if not headers or "Content-Type" not in headers:
                h["Content-Type"] = "application/json"
        req = urllib.request.Request(url, data=data, headers=h, method=method)
        try:
            with urllib.request.urlopen(req, timeout=timeout) as r:
                data = r.read(8 * 1024 * 1024 + 1)
                if len(data) > 8 * 1024 * 1024:
                    return -1, "reply too large"
                return r.status, (data if raw else data.decode("utf-8", errors="replace"))
        except urllib.error.HTTPError as e:
            try:
                data = e.read()
            except Exception:
                data = b""
            return e.code, (data if raw else data.decode("utf-8", errors="replace"))
        except Exception as e:  # noqa: BLE001
            reason = str(e)
            low = reason.lower()
            if "timed out" in low or "timeout" in low:
                reason = "network timeout"
            elif "refused" in low or "unreachable" in low or "getaddrinfo" in low or "resolve" in low:
                reason = "YouTube unreachable"
            elif "certificate" in low or "ssl" in low:
                reason = "TLS certificate check failed"
            return -1, reason

    def refresh_access_token(self, force=False):
        if not self.refresh_token:
            self.signed_in = False
            return False
        if not force and self.access_token and time.time() < self.token_exp - 60:
            return True
        data = urllib.parse.urlencode({
            "client_id": OAUTH_CLIENT_ID,
            "client_secret": OAUTH_CLIENT_SECRET,
            "refresh_token": self.refresh_token,
            "grant_type": "refresh_token",
        })
        status, text = self.http("POST", OAUTH_TOKEN_URL, data, headers={
            "Content-Type": "application/x-www-form-urlencoded"}, timeout=20)
        d = {}
        if status == 200:
            try:
                d = json.loads(text)
            except ValueError:
                d = {}
            if isinstance(d, dict) and d.get("access_token"):
                self.access_token = d["access_token"]
                self.token_exp = time.time() + int(d.get("expires_in") or 3600)
                if d.get("refresh_token"):
                    self.refresh_token = d["refresh_token"]
                self.signed_in = True
                self.auth_error = ""
                self._save_tokens()
                self.log_line("[auth] access token refreshed")
                return True
        err = d.get("error", "") if isinstance(d, dict) else ""
        if status in (400, 401) or err in ("invalid_grant", "unauthorized_client"):
            self.log_line("[auth] refresh rejected (%d): %s" % (status, text[:120]))
            self.auth_error = "Google sign-in expired. Sign in again."
            self._clear_tokens()
        else:
            self.log_line("[auth] refresh failed: %s" % (text if status < 0 else status))
        return False

    def start_signin(self):
        self.auth_error = ""
        data = urllib.parse.urlencode({
            "client_id": OAUTH_CLIENT_ID,
            "scope": OAUTH_SCOPE,
            "device_id": "volvoyoutube-pc",
            "device_model": "PC",
        })
        status, text = self.http("POST", OAUTH_DEVICE_URL, data, headers={
            "Content-Type": "application/x-www-form-urlencoded"}, timeout=20)
        if status != 200:
            self.auth_error = "Could not start sign-in: %s" % (text if status < 0 else "server error %d" % status)
            self.log_line("[auth] device code request failed: %s" % self.auth_error)
            return
        try:
            d = json.loads(text)
        except ValueError:
            self.auth_error = "Could not start sign-in: bad reply"
            return
        self.signin_device = d.get("device_code") or ""
        self.signin_code = d.get("user_code") or ""
        self.signin_url = d.get("verification_url") or "https://www.google.com/device"
        try:
            self.signin_exp = time.time() + int(d.get("expires_in") or 1800)
        except ValueError:
            self.signin_exp = time.time() + 1800
        try:
            self.signin_interval = max(5, int(d.get("interval") or 5))
        except ValueError:
            self.signin_interval = 5
        self.next_poll = time.time()
        self.signin_active = bool(self.signin_device and self.signin_code)
        self.log_line("[auth] device sign-in started, code %s" % self.signin_code)
        self.set_status("Sign in: open %s and enter code %s" % (self.signin_url, self.signin_code))

    def poll_signin(self):
        """Check the device code once. Returns True when sign-in just completed."""
        if not self.signin_active:
            return False
        now = time.time()
        if now > self.signin_exp:
            self.signin_active = False
            self.auth_error = "Sign-in code expired. Try again."
            self.signin_device = ""
            self.signin_code = ""
            self.next_poll = 1e18
            self.set_status(self.auth_error)
            return False
        data = urllib.parse.urlencode({
            "client_id": OAUTH_CLIENT_ID,
            "client_secret": OAUTH_CLIENT_SECRET,
            "code": self.signin_device,
            "grant_type": OAUTH_GRANT_DEVICE,
        })
        status, text = self.http("POST", OAUTH_TOKEN_URL, data, headers={
            "Content-Type": "application/x-www-form-urlencoded"}, timeout=20)
        self.next_poll = time.time() + self.signin_interval
        d = {}
        try:
            d = json.loads(text)
        except Exception:  # noqa: BLE001
            d = {}
        if not isinstance(d, dict):
            d = {}
        tok = d.get("access_token") or ""
        if tok:
            self.access_token = tok
            self.refresh_token = d.get("refresh_token") or self.refresh_token
            self.token_exp = time.time() + int(d.get("expires_in") or 3600)
            self.signed_in = True
            self.signin_active = False
            self.signin_device = ""
            self.auth_error = ""
            self._save_tokens()
            self.log_line("[auth] sign-in complete")
            self.set_status("Signed in. Loading your recommendations...")
            return True
        err = d.get("error") or ""
        # The token endpoint answers 200 with error=authorization_pending
        # while the user has not entered the code yet.
        if err == "authorization_pending":
            return False
        if err == "slow_down":
            self.signin_interval += 5
            return False
        if status == 428 or (status == 400 and not err):
            return False
        self.signin_active = False
        self.signin_device = ""
        if err == "expired_token":
            self.auth_error = "Sign-in code expired. Try again."
        elif err == "access_denied":
            self.auth_error = "Sign-in was denied."
        elif status < 0:
            self.auth_error = "Sign-in check failed: %s" % text
        else:
            self.auth_error = "Sign-in failed (%s)" % (err or status)
        self.log_line("[auth] sign-in stopped: %s" % self.auth_error)
        return False

    def cancel_signin(self):
        self.signin_active = False
        self.signin_device = ""
        self.signin_code = ""
        self.signin_url = ""
        self.auth_error = ""
        self.set_status("Sign-in cancelled")

    def sign_out(self):
        self.cancel_signin()
        self._clear_tokens()
        self.log_line("[auth] signed out")
        self.set_status("Signed out")
        self.load_home()

    def api_post(self, api, obj, timeout=20, ua=None, auth=True):
        url = "%s%s?key=%s&prettyPrint=false" % (INNERTUBE, api, API_KEY)
        headers = {}
        if ua:
            headers["User-Agent"] = ua
        if auth and self.signed_in:
            if self.refresh_access_token():
                headers["Authorization"] = "Bearer " + self.access_token
        status, text = self.http("POST", url, json.dumps(obj), headers=headers or None, timeout=timeout)
        if status < 0:
            self.log_line("[net] POST %s -> %s" % (api, text))
        else:
            self.log_line("[net] POST %s -> %d (%d bytes)" % (api, status, len(text)))
        return status, text

    def ensure_visitor(self):
        if self.cfg.get("visitor"):
            self.visitor = self.cfg["visitor"]
            return True
        if self.visitor:
            return True
        status, text = self.http("GET", VISITOR_URL, headers={
            "Origin": "https://www.youtube.com", "Referer": "https://www.youtube.com/"})
        if status == 200:
            self.visitor = parse_visitor(text)
        if self.visitor:
            self.cfg["visitor"] = self.visitor
            self.save_config()
            self.log_line("[yt] visitor data stored")
            return True
        self.log_line("[yt] visitor data not available (%d)" % status)
        return False

    def vr_client(self):
        c = {"hl": self.cfg.get("lang", "en"), "gl": self.cfg.get("country", "US"),
             "clientName": "ANDROID_VR", "clientVersion": "1.65.10",
             "deviceMake": "Oculus", "deviceModel": "Quest 3", "osName": "Android",
             "osVersion": "14", "androidSdkVersion": "34"}
        if self.visitor:
            c["visitorData"] = self.visitor
        return c

    def vis_client(self):
        c = {"hl": self.cfg.get("lang", "en"), "gl": self.cfg.get("country", "US"),
             "clientName": "VISIONOS", "clientVersion": "1.02",
             "deviceMake": "Apple", "deviceModel": "RealityDevice17,1",
             "userAgent": VUA, "osName": "visionOS", "osVersion": "26.5.23O471"}
        if self.visitor:
            c["visitorData"] = self.visitor
        return c

    # ---- cache ----

    def cache_total(self):
        total = 0
        try:
            for p in self.cache_dir.iterdir():
                if p.is_file():
                    total += p.stat().st_size
        except OSError:
            pass
        return total

    def cache_clear(self):
        try:
            for p in self.cache_dir.iterdir():
                if p.is_file():
                    try:
                        p.unlink()
                    except OSError:
                        pass
        except OSError:
            pass

    def cache_file(self, url):
        return self.cache_dir / (hashlib.sha1(url.encode("utf-8")).hexdigest()[:16] + ".bin")

    def cache_prune(self, needed):
        entries = []
        try:
            for p in self.cache_dir.iterdir():
                if p.is_file():
                    entries.append((p.stat().st_mtime, p.stat().st_size, p))
        except OSError:
            return
        total = sum(e[1] for e in entries)
        if total + needed <= CACHE_CAP:
            return
        for _, size, p in sorted(entries):
            try:
                p.unlink()
            except OSError:
                pass
            total -= size
            if total + needed <= CACHE_CAP:
                break

    def cover_for(self, item, timeout=6):
        url = item.get("thumb") or ""
        if not url:
            return ""
        path = self.cache_file(url)
        try:
            if path.exists():
                os.utime(path, None)
                return path.resolve().as_uri()
        except OSError:
            pass
        status, data = self.http("GET", url, timeout=timeout, raw=True)
        if status != 200 or not isinstance(data, bytes) or not data:
            return ""
        try:
            self.cache_prune(len(data))
            path.write_bytes(data)
            return path.resolve().as_uri()
        except OSError:
            return ""

    def attach_covers(self, items, limit=24):
        if not items:
            return
        with ThreadPoolExecutor(max_workers=4) as pool:
            covers = list(pool.map(lambda it: self.cover_for(it), items[:limit]))
        for it, c in zip(items[:limit], covers):
            it["cover"] = c

    # ---- history ----

    def load_history(self):
        if self.history_loaded:
            return
        self.history_loaded = True
        try:
            text = self.hist_path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return
        for line in text.splitlines():
            f = line.split("\t")
            if len(f) >= 6 and f[0]:
                it = {"id": f[0], "title": f[1], "author": f[2], "duration": f[3],
                      "views": f[4], "date": f[5], "live": False,
                      "thumb": THUMB_BASE + f[0] + "/mqdefault.jpg", "cover": ""}
                self.history.append(it)
            if len(self.history) >= HIST_MAX:
                break

    def save_history(self):
        lines = []
        for it in self.history[:HIST_MAX]:
            fields = [it.get(k, "").replace("\t", " ").replace("\n", " ").replace("\r", " ")
                      for k in ("id", "title", "author", "duration", "views", "date")]
            lines.append("\t".join(fields))
        try:
            self.hist_path.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf-8")
        except OSError:
            pass

    def history_add(self, item):
        self.load_history()
        vid = item.get("id", "")
        if not vid:
            return
        entry = {k: item.get(k, "") for k in ("id", "title", "author", "duration", "views", "date")}
        entry.update({"live": bool(item.get("live")), "thumb": item.get("thumb") or (THUMB_BASE + vid + "/mqdefault.jpg"),
                      "cover": ""})
        self.history = [x for x in self.history if x.get("id") != vid]
        self.history.insert(0, entry)
        self.history = self.history[:HIST_MAX]
        self.save_history()

    # ---- list / detail JSON ----

    def encode_item(self, it, index):
        return {
            "index": index,
            "id": it["id"],
            "title": it["title"],
            "name": it["title"],
            "author": it.get("author", ""),
            "duration": it.get("duration", ""),
            "views": it.get("views", ""),
            "date": it.get("date", ""),
            "live": 1 if it.get("live") else 0,
            "cover": it.get("cover", ""),
        }

    def publish_list(self):
        data = [self.encode_item(it, i) for i, it in enumerate(self.items)]
        with self.lock:
            self.state["home_json"] = json.dumps(data)

    def publish_detail(self):
        v = self.current
        dl = self.get_download(v.get("id", ""))
        detail = {
            "id": v.get("id", ""),
            "title": v.get("title", ""),
            "author": v.get("author", ""),
            "views": v.get("views", ""),
            "date": v.get("date", ""),
            "duration": fmt_ms(v.get("duration_ms") or 0),
            "quality": v.get("quality", ""),
            "isLive": 1 if v.get("is_live") else 0,
            "hasStream": 1 if (v.get("video_url") or v.get("hls_url")) else 0,
            "playReason": v.get("playability_reason", ""),
            "likes": v.get("likes", ""),
            "dislikes": v.get("dislikes", ""),
            "commentsTotal": v.get("commentsTotal", ""),
            "description": v.get("description", ""),
            "downloaded": 1 if dl else 0,
            "downloadSize": fmt_bytes(dl.get("sizeBytes") or 0) if dl else "",
            "suggestions": [self.encode_item(it, i) for i, it in enumerate(self.suggestions)],
            "comments": self.comments,
        }
        with self.lock:
            self.state["detail_json"] = json.dumps(detail)

    # ---- operations (worker thread) ----

    def load_home(self):
        self.ensure_visitor()
        client = self.vr_client()
        body = {"context": {"client": client}, "browseId": "FEwhat_to_watch"}
        status, text = self.api_post("browse", body, auth=True)
        if status != 200:
            self.connected = False
            with self.lock:
                self._update_settings_json_locked()
            self.set_status(text if status < 0 else "YouTube server error %d" % status)
            self.items = []
            self.publish_list()
            with self.lock:
                self.state["screen"] = SCREEN_HOME
            return
        try:
            data = json.loads(text)
        except ValueError:
            self.set_status("Invalid JSON from YouTube")
            return
        items = []
        walk_items(data, items, LIST_MAX)
        self.search_continuation = find_continuation(data) or ""
        # A second page gives a fuller home feed (the same feed as the YouTube app).
        token = find_continuation(data)
        pages = 1
        while token and len(items) < 24 and pages < 2:
            body2 = {"context": {"client": client}, "continuation": token}
            st2, tx2 = self.api_post("browse", body2, auth=True)
            if st2 != 200:
                break
            try:
                d2 = json.loads(tx2)
            except ValueError:
                break
            walk_items(d2, items, LIST_MAX)
            token = find_continuation(d2)
            pages += 1
        self.home_continuation = token or ""
        if token:
            self.log_line("[yt] home continuation token ready")
        self.attach_covers(items)
        self.home_continuation = ""
        self.search_continuation = ""
        self.items = items
        self.suggestions = []
        self.comments = []
        self.selected = -1
        self.home_mode = 0
        self.connected = True
        self.publish_list()
        with self.lock:
            self._update_settings_json_locked()
        self.set_status("Home: %d recommended videos%s" % (
            len(items), " (signed in)" if self.signed_in else ""))
        self.set_warning("")
        with self.lock:
            self.state["screen"] = SCREEN_HOME

    def do_search(self, term):
        body = {"context": {"client": {"hl": self.cfg.get("lang", "en"), "gl": self.cfg.get("country", "US"),
                                       "clientName": "MWEB", "clientVersion": "2.20241202.07.00"}},
                "query": term}
        status, text = self.api_post("search", body, auth=False)
        if status != 200:
            self.connected = False
            with self.lock:
                self._update_settings_json_locked()
            self.set_status(text if status < 0 else "Search failed: server error %d" % status)
            self.items = []
            self.publish_list()
            with self.lock:
                self.state["screen"] = SCREEN_HOME
            return
        try:
            data = json.loads(text)
        except ValueError:
            self.set_status("Invalid JSON from YouTube")
            return
        items = []
        walk_items(data, items, LIST_MAX)
        self.search_continuation = find_continuation(data) or ""
        self.attach_covers(items)
        self.home_continuation = ""
        self.search_continuation = ""
        self.items = items
        self.selected = -1
        self.home_mode = 3
        self.connected = True
        self.publish_list()
        with self.lock:
            self._update_settings_json_locked()
        self.set_status('Search "%s": %d videos' % (term, len(items)))
        self.set_warning("")
        with self.lock:
            self.state["screen"] = SCREEN_HOME

    def show_history(self):
        self.load_history()
        self.items = [dict(x) for x in self.history[:HIST_MAX]]
        self.attach_covers(self.items, limit=12)
        self.publish_list()
        self.selected = -1
        self.home_mode = 4
        self.set_status("History: %d videos" % len(self.items))
        with self.lock:
            self.state["screen"] = SCREEN_HOME

    def open_channel(self, cid, title="Channel"):
        body = {"context": {"client": self.vr_client()}, "browseId": cid}
        status, text = self.api_post("browse", body, auth=True)
        if status != 200:
            self.set_status("Channel failed: server error %d" % status)
            return
        try:
            data = json.loads(text)
        except ValueError:
            self.set_status("Invalid JSON from YouTube")
            return
        items = []
        walk_items(data, items, LIST_MAX)
        for it in items:
            if not it.get("author"):
                it["author"] = title
        self.attach_covers(items)
        self.home_continuation = ""
        self.search_continuation = ""
        self.items = items
        self.selected = -1
        self.home_mode = 3
        self.publish_list()
        self.set_status("%s: %d videos" % (title, len(items)))
        with self.lock:
            self.state["screen"] = SCREEN_HOME

    def open_video(self, item):
        if item.get("isChannel") == 1:
            self.open_channel(item.get("id") or "", item.get("title") or "Channel")
            return
        vid = item.get("id") or ""
        cur = {
            "id": vid,
            "title": item.get("title", ""),
            "author": item.get("author", ""),
            "views": item.get("views", ""),
            "date": item.get("date", ""),
            "description": "",
            "likes": "",
            "dislikes": "",
            "commentsTotal": "",
            "duration_ms": duration_to_ms(item.get("duration", "")),
            "is_live": bool(item.get("live")),
            "playability_status": "",
            "playability_reason": "",
            "video_url": "",
            "hls_url": "",
            "quality": "",
            "width": 0,
            "height": 0,
            "thumb": item.get("thumb") or (THUMB_BASE + vid + "/mqdefault.jpg"),
            "caption_tracks": [],
        }
        self.history_add(cur)
        self.current = cur
        self.suggestions = []
        self.comments = []
        self.ensure_visitor()
        body = {"videoId": vid, "context": {"client": self.vr_client()},
                "playbackContext": {"contentPlaybackContext": {"signatureTimestamp": 0}}}
        status, text = self.api_post("next", body, auth=True)
        if status != 200:
            self.set_warning(text if status < 0 else "Could not load watch page from YouTube")
            meta_raw, sugs, ctoken = {}, [], ""
        else:
            try:
                data = json.loads(text)
            except ValueError:
                self.set_status("Invalid JSON from YouTube")
                return
            meta_raw, sugs, ctoken = parse_next(data, vid)
            self.connected = True
        for k in ("title", "author", "views", "date", "description",
                  "likes", "dislikes", "commentsTotal"):
            if meta_raw.get(k):
                cur[k] = meta_raw[k]
        if not cur.get("title"):
            cur["title"] = "Unknown video"
        self.suggestions = sugs
        if ctoken:
            body = {"context": {"client": self.vr_client()}, "continuation": ctoken}
            status, text = self.api_post("next", body, auth=True)
            if status == 200:
                try:
                    self.comments, _ = parse_comments(json.loads(text))
                except ValueError:
                    self.comments = []
        self.attach_covers(self.suggestions, limit=12)
        cover = self.cover_for({"thumb": cur.get("thumb"), "id": vid})
        with self.lock:
            self.state["cover_url"] = cover
            self._update_settings_json_locked()
        self.publish_detail()
        self.set_warning("" if meta_raw else "Could not load watch page from YouTube")
        self.set_status("%d suggestions | %d comments%s" % (
            len(self.suggestions), len(self.comments), " | thumbnail cached" if cover else ""))
        with self.lock:
            self.state["screen"] = SCREEN_DETAIL

    def player_request(self, video, client):
        if client == "VISIONOS":
            body = {"videoId": video["id"], "context": {"client": self.vis_client()},
                    "contentCheckOk": True, "racyCheckOk": True}
            return self.api_post("player", body, ua=VUA, auth=False)
        body = {"videoId": video["id"], "context": {"client": self.vr_client()},
                "playbackContext": {"contentPlaybackContext": {"signatureTimestamp": 0}},
                "contentCheckOk": True, "racyCheckOk": True}
        return self.api_post("player", body, auth=True)

    # ---- subtitles ----

    def pick_default_caption(self, tracks):
        """First non-generated track in the user's language, else first track."""
        if not tracks:
            return -1
        lang = (self.cfg.get("lang", "en") or "en").lower()[:2]
        for i, t in enumerate(tracks):
            if not t.get("asr") and (t.get("lang") or "").lower().startswith(lang):
                return i
        for i, t in enumerate(tracks):
            if not t.get("asr"):
                return i
        return 0

    def fetch_cues(self, track):
        url = track.get("url") or ""
        if not url:
            return []
        full = url + ("&fmt=json3" if "?" in url else "?fmt=json3")
        status, text = self.http("GET", full, headers={"User-Agent": VUA}, timeout=15)
        if status != 200:
            self.log_line("[cc] fetch failed: %s" % status)
            return []
        cues = parse_json3_cues(text)
        self.log_line("[cc] %s: %d cues" % (track.get("lang") or "?", len(cues)))
        return cues

    def select_caption(self, index):
        with self.lock:
            tracks = self.caption_tracks
            if index < 0 or index >= len(tracks):
                self.caption_index = -1
                self.caption_cues = []
                self._update_player_json_locked()
                return
            track = tracks[index]
            self.caption_index = index
            self.caption_cues = []
            self._update_player_json_locked()
        cues = self.fetch_cues(track)
        with self.lock:
            if self.caption_index == index:
                self.caption_cues = cues
                self._update_player_json_locked()

    def cycle_captions(self):
        tracks = self.caption_tracks
        if not tracks:
            self.set_status("No subtitles for this video")
            return
        nxt = self.caption_index + 1
        if nxt >= len(tracks):
            nxt = -1
        if nxt < 0:
            with self.lock:
                self.caption_index = -1
                self.caption_cues = []
                self._update_player_json_locked()
            self.set_status("Subtitles off")
            return
        track = tracks[nxt]
        self.select_caption(nxt)
        self.set_status("Subtitles: %s" % (track.get("name") or "on"))

    def clear_captions(self):
        with self.lock:
            self.caption_tracks = []
            self.caption_index = -1
            self.caption_cues = []

    def play_current(self):
        v = self.current
        if not v.get("id"):
            self.set_status("No video selected")
            return
        # A downloaded copy plays from local disk and needs no network.
        dl = self.get_download(v["id"])
        if dl is not None:
            master = self._download_master(v["id"])
            if master.is_file():
                self.play_offline(dl, master)
                return
            with self.lock:
                self.downloads = [d for d in self.downloads if d.get("id") != v["id"]]
                self._save_downloads()
        self.ensure_visitor()
        self.caption_tracks = []
        self.caption_index = -1
        self.caption_cues = []
        target = {"quality": v.get("quality", ""), "is_live": v.get("is_live", False),
                  "video_url": "", "hls_url": "", "stream_url": "", "error": ""}
        # VISIONOS returns an HLS manifest (H.264 + AAC ladder) that googlevideo
        # still serves without a proof-of-origin token. ANDROID_VR gives a
        # muxed mp4 as a fallback for videos that have one.
        status, text = self.player_request(v, "VISIONOS")
        data = {}
        has = False
        if status == 200:
            try:
                data = json.loads(text)
                has = parse_player(data, v)
            except ValueError:
                data = {}
        if not has:
            status2, text2 = self.player_request(v, "ANDROID_VR")
            if status2 == 200:
                try:
                    data2 = json.loads(text2)
                    has = parse_player(data2, v)
                except ValueError:
                    pass
            if not has and not v.get("playability_reason"):
                v["playability_reason"] = text if status < 0 else (text2 if status2 < 0 else "No playable stream for this video")
        raw_url = v.get("video_url") or v.get("hls_url") or ""
        if not raw_url:
            self.clear_captions()
            with self.lock:
                self.playing = False
                self.paused = False
                self.pos_ticks = 0
                self.dur_ticks = int(v.get("duration_ms") or 0) * 10000
                self.target = {"quality": v.get("quality", ""), "stream_url": "",
                               "error": "Cannot play: " + (v.get("playability_reason") or "no stream")}
                self.state["playing"] = 0
                self.state["paused"] = 0
                self._update_player_json_locked()
                self.state["screen"] = SCREEN_PLAYER
            self.set_status("Cannot play: %s" % (v.get("playability_reason") or "no stream"))
            self.publish_detail()
            return
        # Caption tracks are filled in by parse_player above.
        tracks = [dict(t) for t in (v.get("caption_tracks") or [])]
        self.caption_tracks = tracks
        target.update({"video_url": v.get("video_url", ""), "hls_url": v.get("hls_url", ""),
                       "quality": v.get("quality") or "HLS"})
        if not self.proxy.port:
            self.proxy.start()
        target["stream_url"] = self.proxy.register(raw_url) if self.proxy.port else raw_url
        with self.lock:
            self.target = target
            self.playing = True
            self.paused = False
            self.player_active = True
            self.pos_ticks = 0
            self.dur_ticks = int(v.get("duration_ms") or 0) * 10000
            self.pending.append(("play", target["stream_url"], 0, 1))
            self.state["playing"] = 1
            self.state["paused"] = 0
            self._update_player_json_locked()
            self.state["screen"] = SCREEN_PLAYER
        self.log_line("[media] play %s (%s)" % (raw_url[:160], target["quality"]))
        default_cc = self.pick_default_caption(tracks)
        if default_cc >= 0:
            self.select_caption(default_cc)
            self.log_line("[cc] default track: %s" % (tracks[default_cc].get("name") or "?"))
        self.set_status("Playing: %s" % target["quality"])
        self.publish_detail()

    def stop_play(self):
        with self.lock:
            self.playing = False
            self.paused = False
            self.player_active = False
            self.state["playing"] = 0
            self.state["paused"] = 0
            self.clear_captions()
            self._update_player_json_locked()
            if self.target.get("stream_url"):
                self.pending.append(("stop",))

    # ---- offline playback, downloads, storage ----

    def play_offline(self, dl, master):
        v = self.current or {}
        if not self.proxy.port:
            self.proxy.start()
        stream_url = self.proxy.register_file(master) if self.proxy.port else master.as_uri()
        quality = dl.get("quality") or "Downloaded"
        self.caption_tracks = []
        self.caption_index = -1
        self.caption_cues = []
        target = {"quality": quality, "is_live": False, "video_url": "", "hls_url": "",
                  "stream_url": stream_url, "offline": True, "error": ""}
        dur_ms = int(v.get("duration_ms") or 0)
        if dur_ms <= 0:
            dur_ms = duration_to_ms(dl.get("duration") or "")
        with self.lock:
            self.target = target
            self.playing = True
            self.paused = False
            self.player_active = True
            self.pos_ticks = 0
            self.dur_ticks = dur_ms * 10000
            self.pending.append(("play", stream_url, 0, 1))
            self.state["playing"] = 1
            self.state["paused"] = 0
            self._update_player_json_locked()
            self.state["screen"] = SCREEN_PLAYER
        self.log_line("[media] play offline %s (%s)" % (master, quality))
        self.set_status("Playing offline: %s" % quality)
        self.publish_detail()

    def start_download(self):
        v = self.current or {}
        vid = v.get("id") or ""
        if not vid:
            self.set_status("No video selected")
            return
        if v.get("is_live"):
            with self.lock:
                self.download_id = vid
                self.download_state = "error"
                self.download_progress = 0
                self.download_message = "Live streams cannot be downloaded."
            self.set_status("Live streams cannot be downloaded.")
            return
        if self.download_state == "downloading":
            self.set_status("Another download is running")
            return
        if self.get_download(vid):
            self.set_status("Already downloaded")
            return
        try:
            free = shutil.disk_usage(self.downloads_dir).free
        except OSError:
            free = 0
        if free <= DOWNLOAD_RESERVE_BYTES + 50 * 1024 * 1024:
            msg = "Not enough storage: %s free. Keep at least %s free." % (
                fmt_bytes(free), fmt_bytes(DOWNLOAD_RESERVE_BYTES))
            with self.lock:
                self.download_id = vid
                self.download_state = "error"
                self.download_progress = 0
                self.download_message = msg
            self.set_status(msg)
            return
        snap = {
            "id": vid,
            "title": v.get("title") or "Video",
            "author": v.get("author") or "",
            "duration_ms": int(v.get("duration_ms") or duration_to_ms(v.get("duration") or "")),
        }
        self.download_cancel.clear()
        with self.lock:
            self.download_id = vid
            self.download_state = "downloading"
            self.download_progress = 0
            self.download_message = "Starting download..."
        self.download_thread = threading.Thread(target=self._download_worker, args=(snap,), daemon=True)
        self.download_thread.start()
        self.set_status("Preparing download: %s" % snap["title"])
        self.log_line("[dl] start %s" % vid)

    def cancel_download(self):
        if self.download_state == "downloading":
            self.download_cancel.set()
            self.set_status("Cancelling download...")

    def delete_download(self):
        vid = (self.current or {}).get("id") or ""
        if not vid:
            return
        if self.download_state == "downloading" and self.download_id == vid:
            self.download_cancel.set()
            return
        if self.target.get("offline") and (self.current or {}).get("id") == vid:
            self.stop_play()
        with self.lock:
            self.downloads = [d for d in self.downloads if d.get("id") != vid]
            self._save_downloads()
            if self.download_id == vid and self.download_state == "done":
                self.download_state = ""
                self.download_message = ""
            self._update_settings_json_locked()
        shutil.rmtree(self.downloads_dir / self._download_dir_name(vid), ignore_errors=True)
        self.log_line("[dl] deleted %s" % vid)
        self.set_status("Download removed")
        self.publish_detail()
        if self.home_mode == 5:
            self.show_downloads()

    def _download_fetch(self, url, limit=64 * 1024 * 1024, retries=3):
        last_err = None
        for attempt in range(retries):
            try:
                req = urllib.request.Request(url, headers={"User-Agent": VUA, "Accept": "*/*"})
                with urllib.request.urlopen(req, timeout=30) as r:
                    data = r.read(limit + 1)
                if len(data) > limit:
                    raise RuntimeError("stream part too large")
                return data
            except Exception as e:  # noqa: BLE001
                last_err = e
                if attempt + 1 < retries:
                    time.sleep(0.5 * (2 ** attempt))
        raise last_err

    @staticmethod
    def _download_plan(pl_text, base_url, prefix):
        """[(kind, ...)] from a media playlist: text lines and local segments."""
        plan = []
        idx = 0
        for line in pl_text.splitlines():
            s = line.strip()
            if not s:
                continue
            if s.startswith("#"):
                if s.startswith("#EXT-X-MAP:") and 'URI="' in s:
                    m = re.search(r'URI="([^"]+)"', s)
                    if m:
                        u = urllib.parse.urljoin(base_url, m.group(1))
                        idx += 1
                        fn = "%s_i%05d%s" % (prefix, idx, StreamProxy.suffix_for(u))
                        plan.append(("seg", u, fn))
                        plan.append(("text", s.replace('URI="%s"' % m.group(1), 'URI="%s"' % fn)))
                        continue
                plan.append(("text", s))
            else:
                u = urllib.parse.urljoin(base_url, s)
                idx += 1
                fn = "%s_%05d%s" % (prefix, idx, StreamProxy.suffix_for(u))
                plan.append(("seg", u, fn))
                plan.append(("text", fn))
        return plan

    def _download_worker(self, snap):
        vid = snap["id"]
        folder = self.downloads_dir / self._download_dir_name(vid)
        try:
            self._download_media(snap, folder)
        except DownloadCancelled:
            shutil.rmtree(folder, ignore_errors=True)
            with self.lock:
                self.download_state = ""
                self.download_progress = 0
                self.download_message = "Download cancelled."
                self._update_settings_json_locked()
            self.set_status("Download cancelled")
            self.log_line("[dl] cancelled %s" % vid)
        except Exception as e:  # noqa: BLE001
            shutil.rmtree(folder, ignore_errors=True)
            if isinstance(e, urllib.error.HTTPError):
                msg = "YouTube refused the stream (HTTP %d)." % e.code
            else:
                msg = "Download failed: %s" % e
            with self.lock:
                self.download_state = "error"
                self.download_message = msg
                self._update_settings_json_locked()
            self.set_status(msg)
            self.log_line("[dl] failed %s: %s" % (vid, e))

    def _download_media(self, snap, folder):
        vid = snap["id"]
        status, text = self.player_request({"id": vid}, "VISIONOS")
        if status != 200:
            raise RuntimeError("YouTube player error %s" % status)
        data = json.loads(text)
        sd = data.get("streamingData") or {}
        manifest_url = sd.get("hlsManifestUrl") or ""
        if not manifest_url:
            raise RuntimeError("this video has no downloadable stream")

        def fetch_text(url):
            return self._download_fetch(url).decode("utf-8", "replace")

        master = fetch_text(manifest_url)
        medias, entries = StreamProxy.parse_master(master)
        best = StreamProxy.pick_variant(entries)
        if best is None:
            raise RuntimeError("no H.264 video variant found")
        # Some videos answer 404 for one H.264 variant; try the other variants
        # (lower H.264, then VP9) before giving up.
        inf = ""
        video_url = ""
        video_text = ""
        for cand_inf, cand_uri in StreamProxy.variant_candidates(entries):
            u = urllib.parse.urljoin(manifest_url, cand_uri)
            try:
                t = fetch_text(u)
            except Exception:  # noqa: BLE001
                self.log_line("[dl] variant skipped: %s" % cand_inf[:70])
                continue
            inf, video_url, video_text = cand_inf, u, t
            break
        if not video_text:
            raise RuntimeError("YouTube has no playable download stream for this video")
        audio_media = StreamProxy.pick_audio(medias, inf)
        audio_url = ""
        a_text = ""
        if audio_media:
            am = re.search(r'URI="([^"]+)"', audio_media)
            if am:
                audio_url = urllib.parse.urljoin(manifest_url, am.group(1))
                a_text = fetch_text(audio_url)
        v_plan = self._download_plan(video_text, video_url, "v")
        a_plan = self._download_plan(a_text, audio_url, "a") if audio_url else []
        total = sum(1 for p in v_plan if p[0] == "seg") + sum(1 for p in a_plan if p[0] == "seg")
        if total == 0:
            raise RuntimeError("the stream playlist is empty")
        # Fresh folder for this video (a partial one from an old run is removed).
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True, exist_ok=True)
        done = 0
        size = 0
        dl_lock = threading.Lock()
        all_segs = []
        for name, plan in (("video.m3u8", v_plan), ("audio.m3u8", a_plan)):
            if not plan:
                continue
            out_lines = []
            for item in plan:
                if item[0] == "text":
                    out_lines.append(item[1])
                else:
                    all_segs.append((item[1], item[2]))
            (folder / name).write_text("\n".join(out_lines) + "\n", encoding="utf-8")

        def fetch_one(seg_item):
            nonlocal done, size
            if self.download_cancel.is_set():
                raise DownloadCancelled()
            seg_url, fn = seg_item
            seg = self._download_fetch(seg_url)
            if self.download_cancel.is_set():
                raise DownloadCancelled()
            with dl_lock:
                try:
                    free = shutil.disk_usage(self.downloads_dir).free
                except OSError:
                    free = 0
                if free - len(seg) <= DOWNLOAD_RESERVE_BYTES:
                    raise RuntimeError("not enough storage; keep at least %s free" % fmt_bytes(DOWNLOAD_RESERVE_BYTES))
                (folder / fn).write_bytes(seg)
                size += len(seg)
                done += 1
                pct = int(done * 100 / total) if total else 0
                with self.lock:
                    self.download_progress = pct
                    self.download_message = "Downloading %d%% (%d parts)" % (pct, total)
                self.set_status("Downloading %s: %d%%" % (snap.get("title") or vid, pct))

        with ThreadPoolExecutor(max_workers=6) as pool:
            list(pool.map(fetch_one, all_segs))
        # Small local master playlist: one video playlist, the original audio.
        master_lines = ["#EXTM3U", "#EXT-X-INDEPENDENT-SEGMENTS"]
        inf_clean = re.sub(r',?SUBTITLES="[^"]+"', "", inf)
        if audio_media:
            audio_line = re.sub(r'URI="[^"]+"', 'URI="audio.m3u8"', audio_media)
            audio_line = re.sub(r'GROUP-ID="[^"]+"', 'GROUP-ID="offline"', audio_line)
            inf_clean = re.sub(r'AUDIO="[^"]+"', 'AUDIO="offline"', inf_clean)
            master_lines.append(audio_line)
        master_lines.append(inf_clean)
        master_lines.append("video.m3u8")
        (folder / "master.m3u8").write_text("\n".join(master_lines) + "\n", encoding="utf-8")
        # Download thumbnail for offline display
        thumb_url = snap.get("thumb") or (THUMB_BASE + vid + "/mqdefault.jpg")
        try:
            thumb_bytes = self._download_fetch(thumb_url, limit=4 * 1024 * 1024, retries=2)
            (folder / "thumb.jpg").write_bytes(thumb_bytes)
            size += len(thumb_bytes)
        except Exception:  # noqa: BLE001
            pass

        # Download all available subtitle tracks as WebVTT
        saved_subs = []
        tracks = ((data.get("captions") or {}).get("playerCaptionsTracklistRenderer") or {}).get("captionTracks") or snap.get("caption_tracks") or []
        for tr in tracks:
            burl = tr.get("baseUrl") or tr.get("url") or ""
            lang = re.sub(r"[^A-Za-z0-9_-]", "_", tr.get("languageCode") or tr.get("lang") or "und")
            if not burl:
                continue
            vtt_url = burl + ("&fmt=vtt" if "?" in burl else "?fmt=vtt") if "fmt=" not in burl else burl
            try:
                sub_bytes = self._download_fetch(vtt_url, limit=4 * 1024 * 1024, retries=2)
                sub_fn = "sub_%s.vtt" % lang
                (folder / sub_fn).write_bytes(sub_bytes)
                size += len(sub_bytes)
                saved_subs.append({"lang": lang, "file": sub_fn})
            except Exception:  # noqa: BLE001
                continue

        m = re.search(r"RESOLUTION=(\d+)x(\d+)", inf)
        quality = ("%sp" % m.group(2)) if m else "HLS"
        entry = {
            "id": vid,
            "title": snap.get("title") or "Video",
            "author": snap.get("author") or "",
            "description": snap.get("description") or ((data.get("videoDetails") or {}).get("shortDescription") or ""),
            "duration": fmt_ms(snap.get("duration_ms") or 0),
            "quality": quality,
            "sizeBytes": size,
            "savedAt": int(time.time()),
            "subtitles": saved_subs,
        }
        with self.lock:
            self.downloads = [d for d in self.downloads if d.get("id") != vid]
            self.downloads.insert(0, entry)
            self._save_downloads()
            self.download_progress = 100
            self.download_state = "done"
            self.download_message = "Downloaded (%s)" % fmt_bytes(size)
            self._update_settings_json_locked()
        self.log_line("[dl] done %s %s %d parts %d bytes" % (vid, quality, done, size))
        self.set_status("Downloaded: %s (%s)" % (entry["title"], fmt_bytes(size)))
        if (self.current or {}).get("id") == vid:
            self.publish_detail()
        if self.home_mode == 5:
            self.show_downloads()

    def show_downloads(self):
        self._load_downloads()
        items = []
        total = 0
        for d in self.downloads:
            n = int(d.get("sizeBytes") or 0)
            total += n
            vid_id = d.get("id", "")
            thumb_p = self.downloads_dir / self._download_dir_name(vid_id) / "thumb.jpg"
            cover_uri = thumb_p.as_uri() if thumb_p.is_file() else ""
            items.append({
                "id": vid_id,
                "title": d.get("title") or "Video",
                "name": d.get("title") or "Video",
                "author": d.get("author") or "",
                "duration": d.get("duration") or "",
                "views": "",
                "date": fmt_bytes(n),
                "live": 0,
                "cover": cover_uri,
                "offline": 1,
            })
        self.home_continuation = ""
        self.search_continuation = ""
        self.items = items
        self.publish_list()
        self.selected = -1
        self.home_mode = 5
        with self.lock:
            self._update_settings_json_locked()
        self.set_status("Downloads: %d %s (%s) | Storage left: %s" % (
            len(items), "video" if len(items) == 1 else "videos", fmt_bytes(total),
            self.storage_text() or "unknown"))
        with self.lock:
            self.state["screen"] = SCREEN_HOME

    def open_download_item(self, item):
        vid = item.get("id") or ""
        dl = self.get_download(vid)
        if dl is None:
            self.show_downloads()
            return
        folder = self.downloads_dir / self._download_dir_name(vid)
        offline_subs = []
        for s in (dl.get("subtitles") or []):
            sf = folder / (s.get("file") or "")
            if sf.is_file():
                offline_subs.append({
                    "lang": s.get("lang") or "und",
                    "name": s.get("lang") or "Subtitles",
                    "url": sf.as_uri(),
                })
        cur = {
            "id": vid,
            "title": dl.get("title") or item.get("title", ""),
            "author": dl.get("author") or item.get("author", ""),
            "views": "", "date": "", "description": dl.get("description") or "",
            "likes": "", "dislikes": "", "commentsTotal": "",
            "duration_ms": duration_to_ms(dl.get("duration") or item.get("duration", "")),
            "is_live": False,
            "playability_status": "", "playability_reason": "",
            "video_url": "", "hls_url": "",
            "quality": dl.get("quality", ""), "width": 0, "height": 0,
            "thumb": item.get("thumb") or (THUMB_BASE + vid + "/mqdefault.jpg"),
            "caption_tracks": offline_subs,
        }
        self.current = cur
        self.suggestions = []
        self.comments = []
        self.publish_detail()
        with self.lock:
            self.state["screen"] = SCREEN_DETAIL

    def load_more(self):
        if self.home_mode == 0 and getattr(self, "home_continuation", ""):
            client = self.vr_client()
            body = {"context": {"client": client}, "continuation": self.home_continuation}
            st, tx = self.api_post("browse", body, auth=True)
            if st == 200:
                try:
                    d = json.loads(tx)
                    more = []
                    walk_items(d, more, 20)
                    self.home_continuation = find_continuation(d) or ""
                    if more:
                        self.attach_covers(more)
                        self.items.extend(more)
                        self.publish_list()
                        self.set_status("Home: %d videos" % len(self.items))
                except ValueError:
                    pass
        elif self.home_mode == 3 and getattr(self, "search_continuation", ""):
            body = {"context": {"client": {"hl": self.cfg.get("lang", "en"), "gl": self.cfg.get("country", "US"),
                                           "clientName": "MWEB", "clientVersion": "2.20241202.07.00"}},
                    "continuation": self.search_continuation}
            st, tx = self.api_post("search", body, auth=False)
            if st == 200:
                try:
                    d = json.loads(tx)
                    more = []
                    walk_items(d, more, 20)
                    self.search_continuation = find_continuation(d) or ""
                    if more:
                        self.attach_covers(more)
                        self.items.extend(more)
                        self.publish_list()
                        self.set_status("Search: %d videos" % len(self.items))
                except ValueError:
                    pass

    def delete_download(self, vid):
        if not vid:
            vid = (self.current or {}).get("id") or ""
        if not vid:
            return
        folder = self.downloads_dir / self._download_dir_name(vid)
        shutil.rmtree(folder, ignore_errors=True)
        with self.lock:
            self.downloads = [d for d in self.downloads if d.get("id") != vid]
            self._save_downloads()
            self._update_settings_json_locked()
        self.set_status("Deleted download")
        if (self.current or {}).get("id") == vid:
            self.publish_detail()
        if self.home_mode == 5:
            self.show_downloads()

    def handle(self, c):
        what = c["what"]
        value = c["value"]
        if what == 25:
            self.delete_download(c.get("search") or c.get("text") or "")
        elif what == 27:
            self.show_downloads()
        elif what == 28:
            self.open_channel(c.get("search") or c.get("text") or "", (self.current or {}).get("author") or "Channel")
        elif what == 29:
            self.load_more()
        elif what == CMD_TEST or what == CMD_HOME or what == CMD_RETRY:
            self.load_home()
        elif what == CMD_SEARCH:
            self.do_search(c.get("search", ""))
        elif what == CMD_HISTORY:
            self.show_history()
        elif what == CMD_OPEN_ITEM:
            if 0 <= value < len(self.items):
                self.selected = value
                if self.home_mode == 5 and self.items[value].get("offline"):
                    self.open_download_item(self.items[value])
                else:
                    self.open_video(self.items[value])
        elif what == CMD_OPEN_SUGGESTION:
            if 0 <= value < len(self.suggestions):
                self.open_video(self.suggestions[value])
        elif what == CMD_BACK:
            with self.lock:
                if self.state["screen"] == SCREEN_PLAYER:
                    self.state["screen"] = SCREEN_DETAIL
                else:
                    self.state["screen"] = SCREEN_HOME
        elif what == CMD_PLAY:
            self.play_current()
        elif what == CMD_TOGGLE:
            with self.lock:
                if self.playing:
                    self.paused = not self.paused
                    self.state["paused"] = 1 if self.paused else 0
                    if self.target.get("stream_url"):
                        self.pending.append(("pause" if self.paused else "resume",))
                    self._update_player_json_locked()
        elif what == CMD_STOP:
            self.stop_play()
            self.set_status("Stopped")
        elif what == CMD_SEEK:
            with self.lock:
                if self.playing:
                    want = max(0, int(value)) * 10000
                    if self.dur_ticks > 0 and want > self.dur_ticks:
                        want = self.dur_ticks
                    self.pos_ticks = want
                    if self.target.get("stream_url"):
                        self.pending.append(("seek", int(value)))
                    self._update_player_json_locked()
        elif what == CMD_CC:
            self.cycle_captions()
        elif what == CMD_DOWNLOAD:
            self.start_download()
        elif what == CMD_CANCEL_DOWNLOAD:
            self.cancel_download()
        elif what == CMD_DELETE_DOWNLOAD:
            self.delete_download()
        elif what == CMD_DOWNLOADS:
            self.show_downloads()
        elif what == CMD_CLEAR_CACHE:
            self.cache_clear()
            with self.lock:
                self._update_settings_json_locked()
            self.set_status("Thumbnail cache cleared")
        elif what == CMD_REFRESH_LOG:
            with self.lock:
                self._refresh_log_locked()
                self._update_settings_json_locked()
        elif what == CMD_GOTO:
            with self.lock:
                if value == SCREEN_SETTINGS:
                    self._refresh_log_locked()
                    self._update_settings_json_locked()
                self.state["screen"] = value
        elif what == CMD_CLEAR_HISTORY:
            self.history = []
            self.history_loaded = True
            self.save_history()
            with self.lock:
                self._update_settings_json_locked()
            self.set_status("History cleared")
            if self.home_mode == 4:
                self.show_history()
        elif what == CMD_SIGN_IN:
            if self.signed_in:
                self.set_status("Already signed in")
            else:
                self.start_signin()
        elif what == CMD_CANCEL_SIGNIN:
            self.cancel_signin()
        elif what == CMD_SIGN_OUT:
            self.sign_out()
        elif what == CMD_FINISHED:
            with self.lock:
                self.playing = False
                self.paused = False
                self.player_active = False
                self.state["playing"] = 0
                self.state["paused"] = 0
                self.clear_captions()
                self._update_player_json_locked()
            self.set_status("Finished")
        elif what == CMD_PLAY_ERROR:
            with self.lock:
                self.playing = False
                self.paused = False
                self.player_active = False
                self.target["error"] = c.get("text", "playback error")
                self.state["playing"] = 0
                self.state["paused"] = 0
                self.clear_captions()
                self._update_player_json_locked()
            self.set_status("Playback error: %s" % c.get("text", "cannot play this stream"))


# ---------------------------------------------------------------------------
# Windows window
# ---------------------------------------------------------------------------


def run_gui(shots_dir=None):
    try:
        from PySide6.QtCore import QObject, QSize, Qt, QTimer, QUrl
        from PySide6.QtGui import QGuiApplication, QIcon
        from PySide6.QtQuick import QQuickView
    except ImportError:
        sys.stderr.write("PySide6 is missing. Run:  python build.py setup\n")
        return 2
    try:
        from PySide6.QtMultimedia import QAudioOutput, QMediaDevices, QMediaPlayer
    except ImportError:
        QAudioOutput = QMediaDevices = QMediaPlayer = None

    app = QGuiApplication(sys.argv)
    app.setApplicationName("VolvoYouTube")
    app.setOrganizationName("VolvoYouTube")

    backend = Backend()
    backend.start_worker()
    backend.submit(CMD_HOME, 0)

    class Window(QQuickView):
        def __init__(self):
            super().__init__()
            sensus_mode = "--sensus" in sys.argv
            self.resize(768, 1024) if sensus_mode else self.resize(900, 1000)
            self.setTitle("VolvoYouTube (Sensus 768x1024)" if sensus_mode else "VolvoYouTube")
            self.setMinimumSize(QSize(600, 700))
            self.setTitle("VolvoYouTube %s - YouTube" % CLIENT_VERSION)
            self.setResizeMode(QQuickView.ResizeMode.SizeRootObjectToView)
            icon_path = ROOT / "assets" / "tile_icon.png"
            if icon_path.exists():
                self.setIcon(QIcon(str(icon_path)))
            self.key_seq = 0
            self.player = None
            self.audio_out = None
            self.setSource(QUrl.fromLocalFile(str(QML_MAIN)))
            if self.status() != QQuickView.Status.Error:
                root = self.rootObject()
                if root is not None:
                    try:
                        root.command.connect(backend.on_qml_command)
                    except Exception as e:  # noqa: BLE001
                        backend.log_line("[view] command connect failed: %s" % e)
                    backend.attach(root)
            self._init_media()
            self.timer = QTimer(self)
            self.timer.timeout.connect(self._tick)
            self.timer.start(100)

        def _init_media(self):
            if QMediaPlayer is None:
                backend.log_line("[media] QtMultimedia not available; playback uses the clock only")
                return
            try:
                self.player = QMediaPlayer(self)
                self.audio_out = QAudioOutput(self)
                self.audio_out.setDevice(QMediaDevices.defaultAudioOutput())
                self.audio_out.setMuted(False)
                self.audio_out.setVolume(0.9)
                self.player.setAudioOutput(self.audio_out)
                self.player.mediaStatusChanged.connect(self._media_status)
                self.player.errorOccurred.connect(self._media_error)
                backend.log_line("[media] Qt Multimedia player ready")
            except Exception as e:  # noqa: BLE001
                backend.log_line("[media] init failed: %s" % e)
                self.player = None

        def _set_video(self, on):
            root = self.rootObject()
            if root is None or self.player is None:
                return
            try:
                root.setProperty("videoActive", 1 if on else 0)
                if on:
                    slot = root.findChild(QObject, "videoSlot")
                    item = slot.property("item") if slot is not None else None
                    sink = item.property("videoSink") if item is not None else None
                    if sink is not None:
                        self.player.setVideoSink(sink)
                    else:
                        backend.log_line("[media] video surface not ready; playing sound only")
                else:
                    self.player.setVideoSink(None)
            except Exception as e:  # noqa: BLE001
                backend.log_line("[media] video surface error: %s" % e)

        def _media_status(self, status):
            if QMediaPlayer is None:
                return
            if status == QMediaPlayer.MediaStatus.EndOfMedia:
                backend.enqueue_internal(CMD_FINISHED)
            elif status == QMediaPlayer.MediaStatus.InvalidMedia:
                backend.enqueue_internal(CMD_PLAY_ERROR, "this stream cannot be decoded by Windows")

        def _media_error(self, error, text):
            if QMediaPlayer is None or error == QMediaPlayer.Error.NoError:
                return
            backend.log_line("[media] error %s: %s" % (error, text))
            backend.enqueue_internal(CMD_PLAY_ERROR, text or "this stream cannot be played")

        def _apply_pending(self):
            for action in backend.take_pending():
                kind = action[0]
                if self.player is None:
                    continue
                try:
                    if kind == "play":
                        url, start_ms, is_video = action[1], action[2], action[3]
                        self._set_video(bool(is_video))
                        self.player.stop()
                        self.player.setSource(QUrl(url))
                        if start_ms > 0:
                            self.player.setPosition(int(start_ms))
                        self.player.play()
                        backend.log_line("[media] play %s (video=%d)" % (url[-24:], is_video))
                    elif kind == "pause":
                        self.player.pause()
                    elif kind == "resume":
                        self.player.play()
                    elif kind == "stop":
                        self.player.stop()
                        self._set_video(False)
                    elif kind == "seek":
                        self.player.setPosition(int(action[1]))
                except Exception as e:  # noqa: BLE001
                    backend.log_line("[media] %s failed: %s" % (kind, e))

        def _sync_player(self):
            if self.player is None or not backend.player_active:
                return
            pos_ms = self.player.position()
            dur_ms = self.player.duration()
            if pos_ms is not None and pos_ms >= 0:
                backend.update_progress(int(pos_ms) * 10000, int(dur_ms) * 10000 if dur_ms and dur_ms > 0 else None)

        def _tick(self):
            self._apply_pending()
            self._sync_player()
            backend.push()
            self._sync_fullscreen()

        def _sync_fullscreen(self):
            root = self.rootObject()
            if root is None:
                return
            try:
                want = bool(root.property("appFullscreen"))
            except Exception:  # noqa: BLE001
                return
            if want == getattr(self, "_app_fullscreen", False):
                return
            self._app_fullscreen = want
            if want:
                self._normal_geom = self.geometry()
                self.showFullScreen()
                backend.log_line("[view] window fullscreen on")
            else:
                self.showNormal()
                if getattr(self, "_normal_geom", None) is not None:
                    self.setGeometry(self._normal_geom)
                backend.log_line("[view] window fullscreen off")

        def keyPressEvent(self, event):
            key = event.key()
            name, text = "", ""
            if key == Qt.Key.Key_Backspace:
                name = "Backspace"
            elif key in (Qt.Key.Key_Return, Qt.Key.Key_Enter):
                name = "Enter"
            elif key == Qt.Key.Key_Escape:
                name = "Escape"
            elif key == Qt.Key.Key_Left:
                name = "Left"
            elif key == Qt.Key.Key_Right:
                name = "Right"
            elif key in (Qt.Key.Key_Up, Qt.Key.Key_Down):
                name = "Up" if key == Qt.Key.Key_Up else "Down"
            elif key == Qt.Key.Key_Space:
                name = "Space"
            else:
                text = event.text()
                if not text or not text.isprintable():
                    super().keyPressEvent(event)
                    return
            root = self.rootObject()
            if root is None:
                return
            self.key_seq += 1
            root.setProperty("keyName", name)
            root.setProperty("keyText", text)
            root.setProperty("keySeq", self.key_seq)

        def closeEvent(self, event):
            if self.player is not None:
                try:
                    self.player.stop()
                except Exception:
                    pass
            backend.stop_worker()
            backend.save_config()
            super().closeEvent(event)

    win = Window()
    if win.status() == QQuickView.Status.Error:
        sys.stderr.write("QML failed to load:\n")
        for err in win.errors():
            sys.stderr.write("  %s\n" % err.toString())
        return 1
    win.show()

    if shots_dir:
        shots = schedule_shots(win, backend, shots_dir)
        QTimer.singleShot(shots, app.quit)

    rc = app.exec()
    backend.stop_worker()
    return rc


def schedule_shots(win, backend, out_dir):
    """Render the main pages with live data and save them as PNG files (for checks)."""
    from PySide6.QtCore import QTimer
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)

    def grab(name):
        try:
            img = win.grabWindow()
            if img is not None and not img.isNull():
                img.save(str(out / name))
        except Exception as e:  # noqa: BLE001
            backend.log_line("[shots] grab failed: %s" % e)

    steps = [
        (5500, lambda: None, "1-home.png"),
        (100, lambda: backend.submit(CMD_OPEN_ITEM, 0), None),
        (5500, lambda: None, "2-detail.png"),
        (100, lambda: backend.submit(CMD_PLAY, 0), None),
        (6000, lambda: None, "3-player.png"),
        (100, lambda: backend.submit(CMD_STOP, 0), None),
        (100, lambda: backend.submit(CMD_GOTO, SCREEN_SETTINGS), None),
        (500, lambda: None, "4-settings.png"),
    ]
    t = 0
    for delay, action, name in steps:
        t += delay
        QTimer.singleShot(t, action)
        if name:
            QTimer.singleShot(t + 250, lambda n=name: grab(n))
        t += 350
    return t + 900


def selftest():
    """Run the real network path without a window."""
    backend = Backend()
    backend.ensure_visitor()
    print("visitor stored:", bool(backend.visitor))
    ok = True
    backend.load_home()
    print("home:", len(backend.items), "|", backend.state["status"])
    if not backend.items:
        ok = False
    backend.do_search("lofi")
    print("search:", len(backend.items), "|", backend.state["status"])
    if not backend.items:
        ok = False
    target = next((it for it in backend.items if not it.get("live")), backend.items[0] if backend.items else None)
    if target:
        backend.open_video(target)
        print("detail:", backend.current.get("title"), "| author:", backend.current.get("author"),
              "| sugs:", len(backend.suggestions), "| comments:", len(backend.comments),
              "| desc:", len(backend.current.get("description", "")))
        if not backend.current.get("title") or not backend.suggestions:
            ok = False
        backend.play_current()
        print("player:", backend.state["player_json"][:300])
        raw = backend.target.get("stream_url")
        if not raw:
            ok = False
        else:
            try:
                req = urllib.request.Request(raw, headers={"Range": "bytes=0-1023"})
                with urllib.request.urlopen(req, timeout=20) as r:
                    d = r.read(256)
                    print("proxy:", r.status, r.headers.get("Content-Type"), len(d), d[:24].decode("utf-8", "replace").splitlines()[0])
            except Exception as e:  # noqa: BLE001
                print("proxy FAILED:", e)
                ok = False
    print("SELFTEST", "PASS" if ok else "FAIL")
    return 0 if ok else 1


def check_imports():
    """Quick headless check: load the QML, wait briefly, then exit."""
    os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
    from PySide6.QtCore import QTimer, QUrl
    from PySide6.QtGui import QGuiApplication
    from PySide6.QtQuick import QQuickView
    app = QGuiApplication(sys.argv[:1])
    view = QQuickView()
    view.setSource(QUrl.fromLocalFile(str(QML_MAIN)))
    if view.status() == QQuickView.Status.Error:
        for err in view.errors():
            sys.stderr.write("QML error: %s\n" % err.toString())
        return 1
    QTimer.singleShot(400, app.quit)
    app.exec()
    print("QML loaded:", QML_MAIN)
    return 0


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    shots = None
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--shots" and i + 1 < len(args):
            shots = args[i + 1]
            i += 1
        elif a == "--sensus":
            pass
        elif a == "--selftest":
            return selftest()
        elif a == "--check":
            return check_imports()
        elif a in ("-h", "--help"):
            print(__doc__)
            return 0
        else:
            sys.stderr.write("Unknown argument: %s\n" % a)
            return 2
        i += 1
    return run_gui(shots_dir=shots)


if __name__ == "__main__":
    sys.exit(main())
