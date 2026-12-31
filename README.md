# VolvoYouTube

YouTube client for Volvo cars with Sensus IHU 3.2 (Qt 5.1, Windows CE 7,
SPAppstore/Homebrew) and a Windows version that runs the same QML UI on a PC
for testing without the car.

It uses YouTube's Innertube API directly (no web view, no JavaScript):

- **Home** recommendations (ANDROID_VR `browse FEwhat_to_watch`); personalized
  when signed in with Google device-code sign-in (OAuth token stored on the
  device), stable between sessions through stored visitor data.
- **Search** (MWEB `search`), **History** (local watch history, last 20).
- **Watch page**: title, channel, views/date, duration, cover (cached),
  likes and dislikes, description, "Up next" recommendations and comments.
- **Player**: Windows plays real H.264/AAC video and sound through Qt
  Multimedia via a local HLS proxy; seek, pause, stop and +-15 s work. It
  plays the original audio track (not a dubbed one), shows subtitles when
  the video has them, and has a fullscreen mode (best fit, no crop) with
  tap-to-pause, double-tap -15 s / +15 s, a semi-transparent close button
  and on-screen controls. The Sensus build has the same transport page but is
  clock/transport only (no video decode in this toolchain).
- **Settings**: Google sign-in/sign-out, clear thumbnail cache, clear history,
  log viewer.

## Docs

- [`docs/DETAILS.md`](docs/DETAILS.md) - how the app works, both builds, data
  storage, and how the Volvo XC90/Sensus package and VBF are built.
- [`docs/YOUTUBE_API.md`](docs/YOUTUBE_API.md) - every Innertube/OAuth call,
  client, parser path, playback/HLS proxy details and why VISIONOS is used.
- [`docs/VERIFY_ON_CAR.md`](docs/VERIFY_ON_CAR.md) - what to check on a real
  IHU 3.2 and known gaps.

## Requirements and quick start

Need Python 3.9+ and (for the car build) `ziglang`; `setup` installs the
Python helpers. Tests need `gcc`/`g++` in PATH on Windows.

```sh
python build.py setup        # one time: PySide6, ziglang, pillow, cryptography
python build.py win          # start the Windows app
python build.py test         # shared core unit tests
python build.py package      # build/pkg (folder for the car unit)
python build.py car AA       # package + build/car/VolvoYou_v0.1.0.vbf
python build.py check-win    # headless Python + QML check
python build.py clean        # delete build/
```

On Windows, double-click `run-windows.bat` to start the app. For the live API
and player self-test without a window:

```sh
python platform/windows/app.py --selftest
python platform/windows/app.py --shots build/shots
```

## Visual Studio

Open `VolvoYouTube.sln` in Visual Studio, pick a configuration in the toolbar
and press Build:

- `Windows` -> `python build.py check-win`
- `Sensus Package` -> `python build.py package` -> `build\pkg\VolvoYouTube.exe`
- `Sensus VBF` -> `python build.py car AA` -> `build\car\VolvoYou_v0.1.0.vbf`
- `Core Tests` -> `python build.py test` -> test run

## Data on Windows

`%LOCALAPPDATA%\VolvoYouTube`: `settings.txt` (language, country, visitor data),
`oauth.txt` (Google refresh/access token, mode 0600), `history.txt`,
`VolvoYouTube.log`, and `cache\` (32 MB thumbnail cache). On the car the same
files live under the package's `data\` folder and the log is at
`\HDD3\homebrew\logs\VolvoYouTube\VolvoYouTube.log`.

## Install on the car

Copy the VBF from `build/car/` to a USB stick and install it with the car's
software update / Homebrew flow described by SPAppstore/Homebrew. Use new
software version letters for every build (see `python build.py car <XX>`).
Open VolvoYouTube from the media tile. Raise `Version` in `app.conf` for every
package release.

## Credits and licences

- API/parser reference: [FourthTube](https://github.com/erievs/FourthTube) by
  erievs (request shapes, visitor data, OAuth device flow, parsers).
- Platform and build scheme: VolvoJelly (`../VolvoJelly`) and
  [OpenIHU](https://github.com/x119/OpenIHU).
- TLS: [BearSSL](https://bearssl.org) by Thomas Pornin; trust anchors from
  Mozilla's CA bundle (`tools/cacert.pem`).
- VBF packing: Homebrew `tools/deploy-vbf.py` (madboydwg, MIT), extended with
  LZSS here.
- UI: Qt Quick / PySide6 (LGPL).

VolvoYouTube is not affiliated with Volvo or Google. "YouTube" is a trademark
of Google.
