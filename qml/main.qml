// VolvoYouTube - YouTube client for Volvo Sensus IHU 3.2 and Windows.
// The C++ shell (src/shell.cpp) and the Windows build (platform/windows/app.py)
// set the properties below and send "command()" after reading cmdWhat/cmdValue.
// Only QtQuick 2.0 items are used so the same file runs on Sensus Qt 5.1 and
// on the Windows build.
import QtQuick 2.0

Item {
    id: plane
    width: rootWidth; height: rootHeight

    // ---- set by the program ----
    property int safeX: 0
    property int safeY: 0
    property int safeWidth: 0
    property int safeHeight: 0
    property int freeY: 0
    property int rootWidth: 768
    property int rootHeight: 1024
    property int layoutState: 0
    property int screen: 0                  // 0 home, 1 detail, 2 player, 3 settings
    property int settingsReturnScreen: 0
    property int connected: 0
    property int playing: 0
    property int paused: 0
    property string statusText: ""
    property string warningText: ""
    property string serverText: ""
    property string userText: ""
    property string passText: ""
    property string searchText: ""
    property string homeJson: "[]"
    property string detailJson: "{}"
    property string playerJson: "{}"
    property string settingsJson: "{}"
    property string coverUrl: ""
    property string logText: ""
    property int cmdWhat: 0
    property int cmdValue: 0
    property string cmdText: ""
    property string videoView: ""           // Windows only: "VideoView.qml"
    property int videoActive: 0             // Windows only: 1 while a video plays
    property string keyName: ""             // Windows only: PC keyboard input
    property string keyText: ""
    property int keySeq: 0
    property int fullscreenMode: 0         // 1 while the player is fullscreen
    property int appFullscreen: 0          // Windows: 1 makes the window fullscreen
    property string fsHint: ""             // short overlay text (Paused, -15s, +15s)
    property string downloadId: ""          // video id of the current download
    property string downloadState: ""       // "" none, "downloading", "done", "error"
    property int downloadProgress: 0
    property string downloadMessage: ""
    signal command()

    // ---- colours (Material Design 3, dark) ----
    property color back: "#101112"
    property color card: "#1c1d1f"
    property color raised: "#2a2c2f"
    property color line: "#313438"
    property color ink: "#e6e7e9"
    property color soft: "#b3b8bd"
    property color primary: "#a8c7fa"
    property color overPrimary: "#062e6f"
    property color tonal: "#303a48"
    property color overTonal: "#d7e3f8"
    property color chosen: "#1f4d7a"
    property color overChosen: "#d6ebff"
    property color wrong: "#f2b8b5"

    // ---- parsed state ----
    property variant homeItems: []
    property variant detail: ({ "id": "", "title": "", "author": "", "views": "", "date": "",
                                "duration": "", "quality": "", "isLive": 0, "hasStream": 0,
                                "playReason": "", "description": "", "suggestions": [], "comments": [],
                        "likes": "", "dislikes": "", "commentsTotal": "",
                        "downloaded": 0, "downloadSize": "" })
    property variant player: ({ "title": "", "author": "", "meta": "", "url": "", "pos": "0:00",
                                "dur": "0:00", "playing": 0, "paused": 0, "hasStream": 0,
                                "ccAvailable": 0, "ccOn": 0, "ccLabel": "", "subtitle": "" })
    property variant settings: ({ "cacheKb": 0, "connected": 0, "lang": "en",
                                  "country": "US", "history": 0, "logPath": "",
                                  "signedIn": 0, "signinActive": 0, "signinCode": "",
                                  "signinUrl": "", "authError": "",
                                  "storageText": "", "downloads": 0, "downloadsSize": "" })
    property int homeTab: 0                 // 0 home, 1 history, 2 downloads

    // ---- safe place on the screen ----
    property int areaX: safeX
    property int areaY: safeY
    property int areaW: safeWidth > 0 ? safeWidth : width
    property int areaH: safeHeight > 0 ? safeHeight : height
    property int margin: 20
    property int innerW: areaW - 2 * margin

    function parseJson(s, fallback) {
        try {
            var v = JSON.parse(s);
            return v !== null && v !== undefined ? v : fallback;
        } catch (e) {
            return fallback;
        }
    }
    function refreshHome() {
        var v = parseJson(homeJson, []);
        homeItems = v instanceof Array ? v : [];
    }
    function refreshDetail() {
        var v = parseJson(detailJson, {});
        detail = v;
        if (!(detail.suggestions instanceof Array)) detail.suggestions = [];
        if (!(detail.comments instanceof Array)) detail.comments = [];
    }
    function refreshPlayer() {
        player = parseJson(playerJson, {});
    }
    function refreshSettings() {
        settings = parseJson(settingsJson, {});
    }
    Component.onCompleted: {
        refreshHome(); refreshDetail(); refreshPlayer(); refreshSettings();
    }
    onHomeJsonChanged: refreshHome()
    onDetailJsonChanged: refreshDetail()
    onPlayerJsonChanged: refreshPlayer()
    onSettingsJsonChanged: refreshSettings()
    onKeySeqChanged: handleHardwareKey(keyName, keyText)
    onScreenChanged: {
        if (screen !== 2) {
            if (fullscreenMode === 1) exitFullscreen();
            if (playing === 1) stopPlay();
        }
    }
    onPlayingChanged: if (playing === 0 && fullscreenMode === 1) exitFullscreen()

    // ---- commands to the worker (same numbers as src/app.h) ----
    function send(what, value, text) {
        cmdWhat = what;
        cmdValue = value === undefined ? 0 : value;
        cmdText = text === undefined ? "" : ("" + text);
        if (what !== 15) statusText = "Loading...";
        command();
    }
    function navigateTo(s) {
        if (s === 3 && screen !== 3) settingsReturnScreen = screen;
        screen = s;
        send(15, s);
    }
    function goHome(tab) {
        homeTab = tab === 1 ? 1 : (tab === 2 ? 2 : 0);
        if (homeTab === 1) send(4, 0);
        else if (homeTab === 2) send(27, 0);
        else send(2, 0);
    }
    function searchNow() {
        if (searchText.length === 0) return;
        homeTab = 0;
        send(3, 0);
    }
    function openItem(i) { if (i >= 0) send(5, i); }
    function openSuggestion(i) { if (i >= 0) send(6, i); }
    function goBack() {
        var target = screen === 3 ? settingsReturnScreen : (screen === 2 ? 1 : 0);
        if (target < 0 || target > 3 || target === 3) target = 0;
        screen = target;
        send(15, target);
    }
    function play() { send(8, 0); }
    function togglePause() { send(9, 0); }
    function stopPlay() { send(10, 0); }
    function clearCache() { send(12, 0); }
    function refreshLog() { send(14, 0); }
    function clearHistory() { send(16, 0); }
    function retry() { send(17, 0); }
    function downloadCurrent() { send(23, 0); }
    function cancelDownload() { send(24, 0); }
    function deleteDownload() { send(25, 0); }
    function seekMs(ms) {
        if (!playing) return;
        var d = secondsOf(player.dur) * 1000;
        if (d <= 0 && !player.meta) return;
        if (ms < 0) ms = 0;
        if (d > 0 && ms > d) ms = d;
        send(11, Math.round(ms));
    }
    function seekSeconds(sec) { seekMs(sec * 1000); }
    function nudge(sec) { seekMs(secondsOf(player.pos) * 1000 + sec * 1000); }
    function enterFullscreen() {
        if (screen !== 2 || videoView === "") return;
        fullscreenMode = 1;
        appFullscreen = 1;
        showFsHint("");
    }
    function exitFullscreen() {
        fullscreenMode = 0;
        appFullscreen = 0;
        fsHint = "";
    }
    function toggleFullscreen() {
        if (fullscreenMode === 1) exitFullscreen(); else enterFullscreen();
    }
    function cycleCC() { send(22, 0); }
    function showFsHint(t) {
        fsHint = t;
        if (t !== "") fsHintTimer.restart(); else fsHintTimer.stop();
    }
    function tapAction() {
        if (playing === 1) {
            togglePause();
            showFsHint(paused === 1 ? "Playing" : "Paused");
        } else {
            play();
            showFsHint("Playing");
        }
    }
    function doubleTapAction(x, w) {
        if (x < w * 0.35) { nudge(-15); showFsHint("-15s"); }
        else if (x > w * 0.65) { nudge(15); showFsHint("+15s"); }
        else { tapAction(); }
    }

    Timer {
        id: tapTimer
        interval: 330; repeat: false
        onTriggered: plane.tapAction()
    }
    Timer {
        id: fsHintTimer
        interval: 900; repeat: false
        onTriggered: plane.fsHint = ""
    }

    function secondsOf(s) {
        if (!s) return 0;
        var p = ("" + s).split(":");
        var t = 0;
        for (var i = 0; i < p.length; i++) t = t * 60 + (parseInt(p[i], 10) || 0);
        return t;
    }
    function partOf(pos, dur) {
        var d = secondsOf(dur);
        if (d <= 0) return 0;
        var f = secondsOf(pos) / d;
        return Math.max(0, Math.min(1, f));
    }
    function initial(name) {
        if (!name) return "?";
        return ("" + name).charAt(0).toUpperCase();
    }
    function tintOf(id) {
        var h = 0, s = "" + (id ? id : "x");
        for (var i = 0; i < s.length; i++) h = (h * 31 + s.charCodeAt(i)) % 360;
        var c = ["#3c4d6e", "#4a3c6e", "#2f5050", "#5e3c4d", "#3c5c4c", "#39424f", "#4d4030", "#404a5e"];
        return c[Math.floor(h / 45) % c.length];
    }
    function snippet(t) {
        if (!t) return "";
        var s = ("" + t).replace(/\s+/g, " ");
        return s.length > 140 ? s.substring(0, 140) + "..." : s;
    }

    // ---- PC keyboard (Windows) ----
    function handleHardwareKey(name, ch) {
        if (keyboard.visible) { keyboard.handleKey(name, ch); return; }
        if (name === "Escape") {
            if (plane.fullscreenMode === 1) plane.exitFullscreen();
            else if (screen !== 0) plane.goBack();
        } else if (name === "Left" || name === "Right") {
            if (screen === 2 && playing) plane.nudge(name === "Left" ? -15 : 15);
        } else if ((name === "Space" || ch === " ") && (screen === 2 || playing)) {
            plane.togglePause();
        }
    }

    Rectangle {
        x: plane.safeWidth > 0 ? plane.safeX : 0
        y: plane.safeHeight > 0 ? plane.safeY : 0
        width: plane.safeWidth > 0 ? plane.safeWidth : parent.width
        height: plane.safeHeight > 0 ? plane.safeHeight : parent.height
        color: plane.fullscreenMode === 1 ? "#000000" : plane.back
    }


    // =====================================================================
    // Pages
    // =====================================================================
    Item {
        id: page
        x: areaX; y: areaY; width: areaW; height: areaH
        visible: plane.fullscreenMode !== 1

        // ---- top bar (all screens) ----
        Item {
            id: topBar
            x: margin; y: 8; width: innerW; height: 62
            Image {
                id: brandLogo
                anchors { left: parent.left; verticalCenter: parent.verticalCenter }
                height: 44
                width: Math.round(height * 159 / 110)
                source: "logo.png"
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
            }
            Text {
                anchors { left: brandLogo.right; leftMargin: 14; verticalCenter: parent.verticalCenter }
                text: "VolvoYouTube"
                color: plane.ink; font.pixelSize: 31; font.weight: Font.DemiBold
            }
            Row {
                anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                spacing: 10
                Press {
                    width: 150; height: 54; small: true; quiet: true; label: "Refresh"
                    visible: screen === 0
                    onHit: {
                        if (homeTab === 1) send(4, 0);
                        else if (homeTab === 2) send(27, 0);
                        else plane.retry();
                    }
                }
                Press {
                    width: 132; height: 54; small: true; quiet: true; label: "Settings"
                    visible: screen !== 3
                    onHit: plane.navigateTo(3)
                }
            }
        }

        HomePage {
            id: homePage
            visible: plane.screen === 0
            anchors { left: parent.left; right: parent.right; top: topBar.bottom; bottom: parent.bottom }
            anchors.leftMargin: plane.margin; anchors.rightMargin: plane.margin; anchors.topMargin: 10
        }

        DetailPage {
            id: detailPage
            visible: plane.screen === 1
            anchors { left: parent.left; right: parent.right; top: topBar.bottom; bottom: parent.bottom }
            anchors.leftMargin: plane.margin; anchors.rightMargin: plane.margin; anchors.topMargin: 8
        }

        PlayerPage {
            id: playerPage
            visible: plane.screen === 2
            anchors { left: parent.left; right: parent.right; top: topBar.bottom; bottom: parent.bottom }
            anchors.leftMargin: plane.margin; anchors.rightMargin: plane.margin; anchors.topMargin: 8
        }

        SettingsPage {
            id: settingsPage
            visible: plane.screen === 3
            anchors { left: parent.left; right: parent.right; top: topBar.bottom; bottom: parent.bottom }
            anchors.leftMargin: plane.margin; anchors.rightMargin: plane.margin; anchors.topMargin: 8
        }
    }

    // the video surface sits above the pages; its host box comes from PlayerPage
    VideoLayer { host: playerPage.videoBox }

    // fullscreen close button, progress bar and transport buttons
    FullscreenUI { }

    // =====================================================================
    // On-screen keyboard (search)
    // =====================================================================
    KeyBoard {
        id: keyboard
        anchors.fill: parent
        z: 50
    }
}
