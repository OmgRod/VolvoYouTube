# VolvoYouTube in detail

VolvoYouTube is a YouTube client for the Volvo XC90 Sensus IHU 3.2 (Windows
CE 7, Qt 5.1, ARM) and a Windows version that runs the same QML user interface
on a PC for testing without the car. Both builds use YouTube's Innertube API
directly - see `docs/YOUTUBE_API.md` for the API side.

The project structure follows VolvoJelly (`../VolvoJelly`) and the JSON
request/parser knowledge comes from FourthTube
(<https://github.com/erievs/FourthTube>).

## Repository layout

```
VolvoYouTube/
  core/                 shared, bounded C code (no OS calls in parsers)
    vu_json.*           small JSON reader with fixed node/string pools
    vu_util.*           strings, buffers, formatting, URL encoding
    vu_youtube.*        Innertube request builders + reply parsers + time format
    vu_cache.*          cache eviction policy
  src/                  Sensus C/C++ application
    main.cpp            entry point: QML view, HMI handshake, starts the app
    shell.cpp           Qt/QML bridge ("VUShell"), PC/remote key handling
    app.c               worker thread: YouTube calls, OAuth, lists, history, clock
    app.h               commands + app_view shared with the shell
    sensus_net.c        Winsock HTTP + BearSSL HTTPS with trust anchors
    trust_anchors.c/h   113 Mozilla trust anchors (generated)
    settings.c/h        settings.txt load/save
    cache.c/h           thumbnail cache in <package>\data\cache
    log.c/h             append-only log file
    qt.imports          Qt5Core/Gui/Quick imports for the IHU linker
    args.h, unit.h, view.h     shared declarations
  qml/                  the user interface (QtQuick 2.0, runs on Qt 5.1 and Qt 6)
    main.qml            root state, commands, top bar, page container, keyboard
    HomePage.qml        home page: search, Home/History tabs, video list
    DetailPage.qml      watch page: cover, badges, Play, description, Up next, comments
    PlayerPage.qml      player page: 16:9 video box, seek bar, controls, subtitles row
    SettingsPage.qml    settings page: Google sign-in, status, cache/history/log
    VideoLayer.qml      the single video surface, subtitles and tap hints
    FullscreenUI.qml    fullscreen close button, progress bar and controls
    logo.png            in-app header logo (a copy of ./logo.png)
    Card/Press/Flip/Field/Choice/Slide/Step/KeyBoard/Rescue/VideoView.qml
  platform/windows/
    app.py              Windows backend + QML loader + Qt Multimedia player
  ihu/                  OpenIHU SDK, toolchain wrapper, manifest builder
  third_party/bearssl/  BearSSL (TLS for the Sensus build)
  tools/                VBF packer, icon/trust-anchor generators, LZSS
  tests/core_test.cpp   host tests for the shared core
  docs/                 this file, YOUTUBE_API.md, VERIFY_ON_CAR.md
  build.py              build/run/test/package entry point
  app.conf              package settings (ManifestFile.ini is made from it)
  VolvoYouTube.sln/.vcxproj   Visual Studio solution with build presets
```

## How the app works

### Contract between UI and backend

`qml/main.qml` is shared unchanged by both builds. Each page is its own
QML file (`HomePage.qml`, `DetailPage.qml`, `PlayerPage.qml`,
`SettingsPage.qml`) and is created inside `main.qml`. The page files and
shared components use the root item id `plane` for state and commands (QML gives
child components access to the ids of the file that creates them).
`VideoLayer.qml` holds the one video surface; it is placed over the
`videoBox` exposed by `PlayerPage.qml`, or over the whole window in
fullscreen mode. The backend pushes a few properties and signals and the
QML sends numbered commands:

* **State properties:** `screen` (0 home, 1 detail, 2 player, 3 settings),
  `connected`, `playing`, `paused`, `statusText`, `warningText`,
  `homeJson`, `detailJson`, `playerJson`, `settingsJson`, `coverUrl`,
  `logText`, `searchText`.
* **Platform properties (Windows):** `videoView` ("VideoView.qml"),
  `videoActive` (1 while video should be shown), PC keyboard `keyName`,
  `keyText`, `keySeq`.
* **Commands:** QML sets `cmdWhat`, `cmdValue` and emits `command()`. The
  numbers are the same in `src/app.h` and `platform/windows/app.py`:

| No | Command | Meaning |
| --- | --- | --- |
| 1/2/17 | TEST/HOME/RETRY | Load home recommendations |
| 3 | SEARCH | Search `searchText` |
| 4 | HISTORY | Show local watch history |
| 5/6 | OPEN_ITEM/OPEN_SUGGESTION | Open video from list/suggestions |
| 7 | BACK | Player -> detail -> home |
| 8/9/10 | PLAY/TOGGLE/STOP | Transport |
| 11 | SEEK | Position in milliseconds |
| 12 | CLEAR_CACHE | Delete cached thumbnails |
| 14 | REFRESH_LOG | Reload log tail |
| 15 | GOTO | Change screen |
| 16 | CLEAR_HISTORY | Delete local history |
| 18/19/20/21 | SIGN_IN/SIGN_OUT/CANCEL_SIGNIN/OPEN_DEVICE | Google device-code sign-in |
| 22 | CC | Cycle subtitles: off -> track 0 -> track 1 ... -> off (Windows) |

The JSON views are plain JSON strings: lists of encoded items (`index`, `id`,
`title`, `name`, `author`, `duration`, `views`, `date`, `live`, `cover`),
detail (`id`, `title`, `author`, `views`, `date`, `duration`, `quality`,
`isLive`, `hasStream`, `playReason`, `likes`, `dislikes`, `commentsTotal`,
`description`, `suggestions`, `comments`),
player (`title`, `author`, `meta`, `pos`, `dur`, `playing`, `paused`,
`hasStream`, `ccAvailable`, `ccOn`, `ccLabel`, `subtitle`) and settings (`cacheKb`, `connected`, `lang`, `country`,
`history`, `logPath`, `signedIn`, `signinActive`, `signinCode`, `signinUrl`,
`authError`).

### UI pages

* **Home:** search box (opens the on-screen keyboard), Home and History tabs,
  list of video cards with thumbnail (cached file or placeholder with initial),
  duration/LIVE badge, title, channel, views and date.
* **Detail:** cover image, title, channel/views/date, duration/quality/live
  badges, likes and dislikes chips (dislikes show "hidden" when YouTube does
  not publish a count), Play button, description, "Up next" recommendations,
  and comments (with the total count when the watch page gives it). Tapping a
  recommendation opens that video.
* **Player:** 16:9 surface. On Windows it loads `VideoView.qml` (a
  `VideoOutput`) when `videoActive` is set; elsewhere it shows a placeholder
  and the playback mode. Below: title, channel, meta (quality | LIVE | HLS
  stream), a seek bar (tap/drag to seek), position/duration, -15 s / Play /
  Pause, +15 s / Fullscreen / Stop, a subtitles row ("CC Off" / "CC <language>",
  shown when the video has caption tracks), and the status/warning line.
* **Subtitles (Windows):** after a video starts, the first non-generated
  caption track in the user's language is turned on automatically. Cues come
  from YouTube timedtext (`fmt=json3`) and are drawn at the bottom of the
  video (in windowed and fullscreen mode). CC on the player page or in the
  fullscreen bar cycles: off -> track 0 -> track 1 ... -> off.
* **Fullscreen (Windows):** the Fullscreen button on the player page moves the
  video surface (the same `VideoOutput` item) to the whole window and makes
  the window fullscreen. `VideoView.qml` uses `PreserveAspectFit`, so the
  video keeps its aspect ratio and is scaled to fit without cropping. A
  semi-transparent Close button is at the top right; a semi-transparent bar at
  the bottom has a seek track, -15 s / Pause / +15 s / CC / Stop and the
  time. Tap the video to pause or resume; double-tap the left or right third
  to seek -15 s or +15 s. A short hint (Paused, Playing, -15s, +15s) is
  shown for a moment. The app exits fullscreen when the video stops or ends,
  or when Escape (or Close) is used. The same tap/double-tap gestures work on
  the windowed video.
* **Settings:** Google account card (sign in with device code, open
  google.com/device in a browser on Windows, cancel, sign out, error text),
  connection status/region/thumbnail cache/history count, Clear cache /
  Clear history / Refresh log buttons, log path and log tail.
* **Keyboard:** `KeyBoard.qml` overlay for search text, also accepts PC
  keyboard input on Windows (Backspace, Enter, Escape, printable keys).
  Hardware keys on Windows: Escape leaves fullscreen first, else goes back;
  Left/Right seek 15 s on the player, Space toggles play.

### Worker and data flow

* **Sensus (`src/app.c`):** `app_start()` allocates fixed buffers
  (`RESP_CAP` 900 KB reply buffer, `STR_CAP` 900 KB string arena, 26,000 JSON
  nodes, 200 KB image buffer), loads settings/OAuth/history and starts a
  128 KB-stack worker thread. `app_submit()` puts commands into a 16-slot
  queue and wakes the worker with an event. The worker does all network and
  parsing off the UI thread, updates `app_view` under a critical section, and
  advances a playback clock every 100 ms.
* **Windows (`platform/windows/app.py`):** the same structure in Python:
  `Backend` has a worker thread with a command queue, does HTTPS with urllib
  (normal system certificate check), parses replies with the same rules,
  pushes properties to the QML root every 100 ms and receives QML commands.
  Qt Multimedia (`QMediaPlayer` + `QAudioOutput`) plays the stream; a local
  HTTP proxy serves rewritten HLS to it (see `docs/YOUTUBE_API.md`, section 6).

### Recommendations and user data

* `visitorData` from `youtube.com/sw.js_data` is stored in `settings.txt` and
  sent on every request, so the anonymous home feed stays consistent.
* **Sign in with Google** in Settings starts the OAuth device flow (no password
  is ever typed into the car). Tokens go to `oauth.txt`. Once signed in, the
  home `browse FEwhat_to_watch` call sends `Authorization: Bearer ...`, so the
  home page shows the user's own YouTube recommendations. Search, watch page
  and comments work with or without sign-in; watch-page and comments calls
  also send the Bearer token when signed in.
* Watch history is local: the last 20 opened videos are kept in
  `history.txt` (id, title, channel, duration, views, date) and shown on the
  History tab. Clearing history or cache is in Settings.
* Thumbnails are cached in `cache/` (32 MB LRU) under a hash of the URL.
  Detail page cover and list card covers use the cached file.

### Storage locations

| Data | Windows | Sensus |
| --- | --- | --- |
| settings | `%LOCALAPPDATA%\VolvoYouTube\settings.txt` | `<package>\data\settings.txt` |
| Google tokens | `%LOCALAPPDATA%\VolvoYouTube\oauth.txt` | `<package>\data\oauth.txt` |
| watch history | `%LOCALAPPDATA%\VolvoYouTube\history.txt` | `<package>\data\history.txt` |
| thumbnail cache | `%LOCALAPPDATA%\VolvoYouTube\cache\` | `<package>\data\cache\` |
| log | `%LOCALAPPDATA%\VolvoYouTube\VolvoYouTube.log` | `\HDD3\homebrew\logs\VolvoYouTube\VolvoYouTube.log` |

`settings.txt` has `lang=en`, `country=US`, `visitor=<visitorData>`.
`oauth.txt` has `refresh_token=...`, `access_token=...` (the Windows file is
also written with mode 0600). No password is stored.

## Playback: what each build does

### Windows: real video and sound

1. `CMD_PLAY` sends a VISIONOS `player` request; if needed it falls back to
   ANDROID_VR.
2. The chosen URL (HLS manifest preferred, muxed MP4 fallback) is rewritten
   through the local proxy. `QMediaPlayer` is pointed at the proxy URL and the
   `VideoOutput` sink from QML is attached.
3. Qt's bundled FFmpeg decodes H.264 + AAC. Position/duration are synced back
   to the backend every 100 ms; seek, pause, resume and stop go through the
   pending-action queue to the player. `EndOfMedia` sets "Finished"; a decode
   or network error shows a message on the player page and in the log.
4. The proxy picks one 720p H.264 variant + matching audio to avoid FFmpeg
   probing 20+ variants and keeps URL extensions so HLS segment URLs pass
   FFmpeg's checks. Live streams use the same HLS path when YouTube returns a
   live manifest.
5. **Original audio:** the HLS master lists several audio renditions in one
   group; YouTube puts dubbed tracks first (for example "American English -
   dubbed-auto") and marks the original with "- original" in its name. The
   proxy chooses the audio rendition whose name contains "original", else one
   with `DEFAULT=YES`, else the first one in the group. This keeps the video
   in its original language instead of the dubbed track.
6. **Subtitles:** `captions.playerCaptionsTracklistRenderer.captionTracks[]`
   from the player reply gives each track's `baseUrl`, name and
   `languageCode` (`kind: "asr"` marks auto-generated tracks). The app fetches
   the track with `&fmt=json3` and turns `events[]` (`tStartMs`, `dDurationMs`,
   `segs[].utf8`) into timed cues. Each cue is shown while the player position
   is inside its time range.

### Sensus: transport/clock only

The Sensus build calls the same player API, records quality/live/stream and
shows them, runs the seek bar and transport controls against a local clock,
and advances position with `GetTickCount()`. It does **not** decode audio or
video. Sensus Qt 5.1 in this toolchain has no usable media pipeline for
YouTube's HLS/mp4, and hardware decoding in the unit is tied to Volvo's own
media stack. The player page says so. This is a known gap (see
`docs/VERIFY_ON_CAR.md`); use the Windows build to watch videos.

## Building and running

Requirements: Python 3.9+, and `python build.py setup` installs `ziglang`,
`pillow`, `cryptography` and `PySide6`. `package` and `car` also need
`gcc`/`g++` only for host tests (the car compile uses zig's clang); on Windows
tests need `gcc`/`g++` in PATH.

```sh
python build.py setup        # one time: install PySide6, ziglang, pillow, cryptography
python build.py win          # start the Windows app (same QML as the car)
python build.py check-win    # headless syntax + QML load check
python platform/windows/app.py --selftest   # live API + player + proxy check, no window
python build.py test         # build/run tests/core_test.cpp
python build.py package      # build/pkg: app folder for the car unit
python build.py car AA       # package + build/car/VolvoYou_v0.1.0.vbf
python build.py clean        # delete build/
```

`run-windows.bat` starts the Windows app by double-click.

### How the Windows build works

`platform/windows/app.py` is started with the Python interpreter and PySide6.
It loads `qml/main.qml` in a `QQuickView`, sets `videoView = "VideoView.qml"`,
starts the backend worker and connects the QML `command` signal. The app icon
is `assets/tile_icon.png`; the in-app header shows `qml/logo.png`. Both come
from the project logo `logo.png` - run `python tools/make-icons.py` after
changing it. `--shots <dir>` saves live screenshots of Home,
Detail, Player and Settings to a folder (useful for UI checks);
`--check` loads the QML headlessly and exits; `--selftest` runs the real API
flow without a window.

### How the Volvo XC90 (Sensus IHU 3.2) build works

This is the same scheme as VolvoJelly and OpenIHU; the example docs for the
platform are in `../VolvoJelly/example/docs` (`DETAILS.md`) and
`ihu/openihu/README.md`.

**The target.** The XC90 Sensus IHU 3.2 head unit runs Windows CE 7 on an ARM
Cortex-A15 (R-Car H2), with Qt 5.1 for its HMI. Homebrew apps are installed
through the SPAppstore/Homebrew deployment route. Apps get full access to the
unit; only install apps from people you trust.

**Toolchain.** `ihu/toolchain.py` drives `zig cc` (clang + lld) to build Thumb-2
Windows CE binaries (`-target thumb-windows-msvc -mcpu=cortex_a9 -nostdlib`;
Cortex-A9 code also runs on the A15 and avoids VFPv4/sdiv instructions that a
3.0/A9 cannot run). Windows APIs and Qt are imported through generated
import thunks (`dlltool`) from the OpenIHU SDK `spec` files plus
`ihu/coredll_auto.spec` (which adds `GetSystemTime`, `CeGenRandom`, etc.).
`ihu/libc` supplies the small C runtime headers for the IHU target.
`build.py` compiles:

* `third_party/bearssl/src/**/*.c` with BearSSL config flags
  (`BR_USE_WIN32_RAND=0`, `BR_USE_WIN32_TIME=0`, `BR_USE_UNIX_TIME=0`,
  `BR_USE_URANDOM=0`, `BR_USE_GETENTROPY=0`, unaligned access off) - the OS
  calls are replaced by our own time/entropy functions in `sensus_net.c`;
* `core/*.c` with `-DVU_IHU=1 -Wall -Wextra`;
* `src/*.c` (including the generated `src/trust_anchors.c`);
* `src/*.cpp` with the Qt import flags from `src/qt.imports` and
  `qml/qt_min.h`.

It then links everything with `ihu/toolchain.py` against `coredll` and `qt`
into `build/pkg/VolvoYouTube.exe` (about 340 kB).

**HTTPS on the unit.** `src/sensus_net.c` parses `http://` and `https://` URLs,
connects with Winsock, and for HTTPS performs a BearSSL client handshake with:

* `br_ssl_client_init_full` with the 113 Mozilla trust anchors in
  `src/trust_anchors.c` (generated from `tools/cacert.pem` by
  `tools/make-trust-anchors.py`);
* `br_x509_minimal_set_time` using the unit's clock (certificate validity
  needs the correct date; check the unit clock if TLS fails);
* `br_ssl_client_reset(..., 1)` to verify the hostname;
* a CeGenRandom-seeded PRNG (via `ihu/coredll_auto.spec`).

Responses support `Content-Length` and chunked bodies; a reply cap protects
the fixed buffers. Requests send `Connection: close`.

**Package folder (`build/pkg`).** `python build.py package` copies
`build/pkg/VolvoYouTube.exe`, `qml/`, the icon PNGs from `assets/`
(`app_pane.png`, `icon.png`, `mini.png`, `tile_icon.png`) and writes
`ManifestFile.ini` from `app.conf`:

* `ApplicationName = VolvoYouTube`
* `PackageID = 0x000000E2` (an ID known to start on a unit)
* `Category = 1` (media app, like the radio)
* `AudioPriority = 0`
* `Version = 1`, `VersionName = 0.1.0`
* `ViewProcess = VolvoYouTube.exe`, `MemoryKB = 32768`, `MaximizedTile = 1`
* icon paths `app_pane.png`, `icon.png`, `mini.png`, `tile_icon.png` (all
  generated from `logo.png` by `tools/make-icons.py`, together with
  `qml/icons/app.png` and the in-app `qml/logo.png`)

Raise `Version` in `app.conf` for every release; the unit compares it.

**VBF (`build/car`).** `python build.py car <XX>` builds the package, builds
`tools/lzss.c` into a host tool with zig, and runs
`tools/deploy-vbf.py pack build/pkg build/car --lzss --sw-version <XX>
--app-version 0.1.0`. The result is a file-deployment VBF named
`VolvoYou_v0.1.0.vbf` (8.3-safe name): one module for the app folder
(`\HDD3\Qt\0x<PackageID>\app\...`) and one for the icons
(`\SD\Qt\APPICON`, `\SD\Qt\OTAICON`). `<XX>` is the software version letters
- use new letters for each build, because the unit skips a part whose version
it already has. The VBF layout follows the Homebrew
`tools/deploy-vbf.py` (by madboydwg, MIT), plus LZSS compression here.

**Install.** Copy the VBF from `build/car/` to a USB stick and install it
through the car's software update / Homebrew flow described by
SPAppstore/Homebrew. Open VolvoYouTube from the media tile. Logs are written
to `\HDD3\homebrew\logs\VolvoYouTube\VolvoYouTube.log`; settings, tokens,
history and cache are under the package's `data` folder (outside `app\`).

**Memory and limits.** The Sensus build uses fixed buffers: 900 KB reply
buffer, 900 KB JSON string arena, 26,000 JSON nodes, 200 KB image buffer,
40 list items, 20 suggestions, 12 comments, 20 history items. `app_view` holds
24 KB home JSON, 24 KB detail JSON, 2.4 KB player JSON and 1 KB settings JSON.
Keep these in mind before adding large replies or lists.

**Sensus gaps.** No video/audio decoding (clock/transport only), sign-in
works through the same device-code flow (the code and URL show in Settings;
there is no browser on the car, so open google.com/device on a phone), and
live streams use the same HLS player call but are not decoded. The package has
not been run on a car in this repository; see `docs/VERIFY_ON_CAR.md`.

## Visual Studio

Open `VolvoYouTube.sln` in Visual Studio (2022 or newer, Desktop development
with C++ workload not strictly required since the project is a Makefile-style
outer build). The solution has one project, **VolvoYouTube**, whose
configurations are the build presets. Pick the configuration in the toolbar
and press Build:

| Solution configuration | Runs | Output |
| --- | --- | --- |
| `Windows` | `python build.py check-win` | checks the Python app and loads the QML headlessly |
| `Sensus Package` | `python build.py package` | `build\pkg\VolvoYouTube.exe` + package folder |
| `Sensus VBF` | `python build.py car AA` | `build\car\VolvoYou_v0.1.0.vbf` (USB install) |
| `Core Tests` | `python build.py test` | `build\host\core_test.exe` and its test run |

Clean runs `python build.py clean`. To start the Windows app itself use
`run-windows.bat` or `python build.py win` in a terminal. Python, PySide6 and
ziglang must be installed (`python build.py setup`) before building from
Visual Studio.

## Testing

* `python build.py test` compiles the shared C core on the host and runs
  `tests/core_test.cpp`: request builders (search/home/next/comments/player/
  VISIONOS), URL/form encoding, visitor parsing, search/home/watch/player/
  comments parsing (including LIVE items, dedupe, HLS-only and muxed MP4
  replies, unplayable videos), time formatting and ID checks.
* `python build.py check-win` checks Python syntax and loads `qml/main.qml`
  headlessly.
* `python platform/windows/app.py --selftest` runs the live flow: visitor,
  home recommendations, search, watch page + suggestions + comments, player,
  proxy fetch of the HLS master.
* `python platform/windows/app.py --shots build/shots` renders Home, Detail,
  Player and Settings with live data to PNG files.
* `python build.py package` verifies the Sensus compile/link; `python
  build.py car AA` verifies the VBF packer.
