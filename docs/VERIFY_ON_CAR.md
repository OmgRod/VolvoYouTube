# VolvoYouTube on the car: what to verify

The Sensus package builds and links with the IHU toolchain, the core tests
pass on the host, and the Windows build with the same QML works live. These
items still need a check on a real IHU 3.2:

1. **Install and start** - install `build/car/VolvoYou_v0.1.0.vbf` from a USB
   stick with the Homebrew/SPAppstore flow, open the VolvoYouTube media tile,
   and check that `\HDD3\homebrew\logs\VolvoYouTube\VolvoYouTube.log` has the
   `[log]`, `[view]` and `[net]` lines.
2. **QML on Qt 5.1** - `qml/main.qml` uses only QtQuick 2.0 items. Check that
   Home, Detail, Player, Settings, the on-screen keyboard and the sign-in card
   load. If QML fails, the app shows `Rescue.qml`; `[qt]` lines in the log say
   why.
3. **TLS and clock** - HTTPS uses BearSSL with 113 Mozilla trust anchors and
   hostname verification. Certificate checks fail if the unit clock is wrong;
   check the date/time in the car. Verify that `[net] POST browse -> 200` and
   `[yt] visitor data stored` appear.
4. **Home recommendations** - the first Home load should show cards with
   thumbnails (cached in `<package>\data\cache`). Refresh should load a new
   list. Check the cache size and history count on Settings.
5. **Search** - typing on the on-screen keyboard and searching should show
   results; the status line says `Search "...": N videos`.
6. **Watch page and comments** - open a video: title, channel, views/date,
   Play button, description, suggestions and the first page of comments.
   Tapping a suggestion opens it and adds it to history.
7. **Google sign-in** - Settings -> "Sign in with Google" shows a code and
   `https://www.google.com/device`. Open that address on a phone, enter the
   code, wait for the app to poll (5 s interval, `authorization_pending` is
   normal), and check that Settings changes to "Signed in" and that Home
   reloads with the account's recommendations. The token files are
   `<package>\data\oauth.txt` and must not contain passwords. "Sign out" must
   clear the file and reload the anonymous home.
8. **Transport page** - Play opens the Player page with quality/HLS info and
   the seek bar. Left/Right seek 15 s, Space toggles pause. **Sensus does not
   decode audio or video**: the clock advances and the page says so. Use the
   Windows build to watch videos.
9. **History and cache** - play a few videos, open History, then Clear history
   and Clear cache in Settings and check the files/folders under
   `<package>\data\`.
10. **Logs** - `Refresh log` in Settings and the log file path in item 1.

Known gaps of the Sensus build:

* No audio/video decoding; playback is transport/clock only.
* Live streams are recognized (`LIVE` badge, HLS manifest) but not decoded.
* The sign-in device-code flow needs a second device with a browser
  (google.com/device). There is no "Open browser" button on the car.
* The package has not been run on a car in this repository yet.
* The Windows build's local HLS proxy and Qt Multimedia playback are not part
  of the Sensus package.
