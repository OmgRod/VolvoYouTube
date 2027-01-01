"""QML + QtMultimedia host for sensus_sim.dll (no Python app logic; all logic runs in C)."""
import ctypes
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
DLL_PATH = os.path.join(ROOT, "build", "sensus_sim", "sensus_sim.dll")


class AppView(ctypes.Structure):
    _fields_ = [
        ("screen", ctypes.c_int),
        ("connected", ctypes.c_int),
        ("playing", ctypes.c_int),
        ("paused", ctypes.c_int),
        ("media_seq", ctypes.c_int),
        ("seek_seq", ctypes.c_int),
        ("seek_ms", ctypes.c_int64),
        ("status", ctypes.c_char * 300),
        ("warning", ctypes.c_char * 300),
        ("server", ctypes.c_char * 64),
        ("username", ctypes.c_char * 64),
        ("home_json", ctypes.c_char * 48000),
        ("detail_json", ctypes.c_char * 48000),
        ("player_json", ctypes.c_char * 2400),
        ("settings_json", ctypes.c_char * 1400),
        ("cover_url", ctypes.c_char * 420),
        ("log_text", ctypes.c_char * 2800),
    ]


def main():
    from PySide6.QtCore import QObject, Qt, QTimer, QUrl
    from PySide6.QtGui import QGuiApplication, QIcon
    from PySide6.QtQuick import QQuickView
    try:
        from PySide6.QtMultimedia import QAudioOutput, QMediaDevices, QMediaPlayer
    except ImportError:
        QAudioOutput = QMediaDevices = QMediaPlayer = None

    lib = ctypes.CDLL(DLL_PATH)
    lib.net_init_main()
    lib.settings_load()
    lib.log_start()
    lib.app_start()

    lib.app_view_copy.argtypes = [ctypes.POINTER(AppView)]
    lib.app_submit.argtypes = [
        ctypes.c_int, ctypes.c_int,
        ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p,
    ]
    lib.app_media_progress.argtypes = [
        ctypes.c_int64, ctypes.c_int64, ctypes.c_int, ctypes.c_char_p,
    ]

    app = QGuiApplication(sys.argv)
    app.setApplicationName("VolvoYouTube")

    class SimWindow(QQuickView):
        def __init__(self):
            super().__init__()
            self.key_seq = 0
            self.app_fullscreen = False
            self.normal_geom = None
            self.setResizeMode(QQuickView.ResizeMode.SizeRootObjectToView)
            self.resize(768, 1024)
            self.setTitle("VolvoYouTube - Sensus C Simulator (768x1024)")
            icon_path = os.path.join(ROOT, "assets", "tile_icon.png")
            if os.path.exists(icon_path):
                self.setIcon(QIcon(icon_path))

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

    view = SimWindow()
    view.setSource(QUrl.fromLocalFile(os.path.join(ROOT, "qml", "main.qml")))
    root = view.rootObject()
    if root is None:
        sys.exit("Failed to load qml/main.qml")

    root.setProperty("safeX", 0)
    root.setProperty("safeY", 0)
    root.setProperty("safeWidth", 768)
    root.setProperty("safeHeight", 1024)
    root.setProperty("freeY", 0)
    root.setProperty("layoutState", 4)
    root.setProperty("rootWidth", 768)
    root.setProperty("rootHeight", 1024)
    if QMediaPlayer is not None:
        root.setProperty("videoView", "VideoView.qml")

    player = None
    audio_out = None
    if QMediaPlayer is not None:
        player = QMediaPlayer(view)
        audio_out = QAudioOutput(view)
        audio_out.setDevice(QMediaDevices.defaultAudioOutput())
        audio_out.setMuted(False)
        audio_out.setVolume(0.9)
        player.setAudioOutput(audio_out)

        def set_video(on):
            root.setProperty("videoActive", 1 if on else 0)
            if on:
                slot = root.findChild(QObject, "videoSlot")
                item = slot.property("item") if slot is not None else None
                sink = item.property("videoSink") if item is not None else None
                if sink is not None:
                    player.setVideoSink(sink)
            else:
                player.setVideoSink(None)

        def on_media_status(status):
            if status == QMediaPlayer.MediaStatus.EndOfMedia:
                set_video(False)
                lib.app_media_progress(-1, -1, 1, None)
            elif status == QMediaPlayer.MediaStatus.InvalidMedia:
                set_video(False)
                lib.app_media_progress(-1, -1, 0, b"Playback error: invalid stream")

        def on_media_error(err, text):
            if err != QMediaPlayer.Error.NoError:
                set_video(False)
                msg = ("Playback error: " + (text or "stream failed")).encode("utf-8", "replace")
                lib.app_media_progress(-1, -1, 0, msg)

        player.mediaStatusChanged.connect(on_media_status)
        player.errorOccurred.connect(on_media_error)
    else:
        def set_video(on):
            pass

    v = AppView()
    last = {}
    media_state = {"seq": 0, "paused": 0, "seek_seq": 0, "active": False}

    def sync_media():
        if player is None:
            return
        if v.media_seq != media_state["seq"]:
            media_state["seq"] = v.media_seq
            media_state["paused"] = v.paused
            if v.playing:
                try:
                    pj = json.loads(v.player_json.decode("utf-8", "replace"))
                    url = pj.get("url") or ""
                except ValueError:
                    url = ""
                if url:
                    set_video(True)
                    player.stop()
                    player.setSource(QUrl(url))
                    player.play()
                    media_state["active"] = True
                else:
                    set_video(False)
                    player.stop()
                    media_state["active"] = False
            else:
                player.stop()
                set_video(False)
                media_state["active"] = False
        elif media_state["active"] and not v.playing:
            player.stop()
            set_video(False)
            media_state["active"] = False
        if media_state["active"] and v.paused != media_state["paused"]:
            media_state["paused"] = v.paused
            if v.paused:
                player.pause()
            else:
                player.play()
        if media_state["active"] and v.seek_seq != media_state["seek_seq"]:
            media_state["seek_seq"] = v.seek_seq
            player.setPosition(int(v.seek_ms))
        if media_state["active"] and v.playing:
            pos = player.position()
            dur = player.duration()
            if pos >= 0:
                lib.app_media_progress(int(pos), int(dur) if dur > 0 else -1, 0, None)

    def sync_fullscreen():
        want = bool(root.property("appFullscreen"))
        if want != view.app_fullscreen:
            view.app_fullscreen = want
            if want:
                view.normal_geom = view.geometry()
                view.showFullScreen()
            else:
                view.showNormal()
                if view.normal_geom is not None:
                    view.setGeometry(view.normal_geom)

    def push():
        lib.app_view_copy(ctypes.byref(v))
        sync_media()
        lib.app_view_copy(ctypes.byref(v))
        updates = {
            "screen": v.screen,
            "connected": v.connected,
            "playing": v.playing,
            "paused": v.paused,
            "statusText": v.status.decode("utf-8", "replace"),
            "warningText": v.warning.decode("utf-8", "replace"),
            "serverText": v.server.decode("utf-8", "replace"),
            "userText": v.username.decode("utf-8", "replace"),
            "homeJson": v.home_json.decode("utf-8", "replace"),
            "detailJson": v.detail_json.decode("utf-8", "replace"),
            "playerJson": v.player_json.decode("utf-8", "replace"),
            "settingsJson": v.settings_json.decode("utf-8", "replace"),
            "coverUrl": v.cover_url.decode("utf-8", "replace"),
            "logText": v.log_text.decode("utf-8", "replace"),
        }
        for k, val in updates.items():
            if last.get(k) != val:
                last[k] = val
                root.setProperty(k, val)
        sync_fullscreen()

    def on_command():
        what = int(root.property("cmdWhat") or 0)
        val = int(root.property("cmdValue") or 0)
        srv = str(root.property("serverText") or "").encode("utf-8")
        usr = str(root.property("userText") or "").encode("utf-8")
        pwd = str(root.property("passText") or "").encode("utf-8")
        ctext = str(root.property("cmdText") or "")
        q = (ctext if ctext else str(root.property("searchText") or "")).encode("utf-8")
        lib.app_submit(what, val, srv, usr, pwd, q)
        push()

    root.command.connect(on_command)
    timer = QTimer()
    timer.timeout.connect(push)
    timer.start(100)

    push()
    view.show()
    rc = app.exec()
    if player is not None:
        player.stop()
    lib.app_stop()
    sys.exit(rc)


if __name__ == "__main__":
    main()
