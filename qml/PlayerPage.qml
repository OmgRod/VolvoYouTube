// Player page: 16:9 video box, title/meta, seek bar, transport, subtitles row.
// Instantiated by main.qml; uses the root item "plane" for state and commands.
// The video surface itself is VideoLayer.qml, placed over videoBox.
import QtQuick 2.0

Item {
    id: playerPage
    property alias videoBox: screenBox     // the 16:9 surface, used by VideoLayer

    Flickable {
        id: playerScroll
        anchors.fill: parent
        contentWidth: width
        contentHeight: playerCol.height + 24
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        Column {
            id: playerCol
            width: playerScroll.width
            spacing: 12

    Row {
        id: playerHead
        width: parent.width; height: 58; spacing: 14
        Press {
            width: 138; height: 54; small: true; quiet: true; label: "Back"
            onHit: plane.goBack()
        }
        Text {
            height: 54; verticalAlignment: Text.AlignVCenter
            text: "Now playing"; color: plane.soft; font.pixelSize: 23
        }
    }

    // video surface (capped height so controls below remain accessible & scrollable)
    Item {
        width: parent.width
        height: Math.min(Math.round(width * 9 / 16), Math.max(220, Math.round(playerPage.height * 0.46)))
        Rectangle {
            id: screenBox
            anchors.centerIn: parent
            height: parent.height
            width: Math.min(parent.width, Math.round(height * 16 / 9))
            radius: 20; color: "#000000"; clip: true
        Rectangle {
            anchors.fill: parent; radius: 20
            visible: !(plane.videoView !== "" && plane.videoActive === 1)
            color: plane.tintOf(plane.player.id)
            Column {
                anchors.centerIn: parent; spacing: 10
                width: parent.width - 60
                Text {
                    width: parent.width; horizontalAlignment: Text.AlignHCenter
                    text: plane.playing === 1 ? (plane.paused === 1 ? "Paused" : "Playing") : "Not playing"
                    color: plane.overTonal; font.pixelSize: 27; font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                    visible: plane.videoView === ""
                    text: "Video output is not available in this build.\nTransport controls still work."
                    color: plane.overTonal; font.pixelSize: 20
                }
                Text {
                    width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                    visible: plane.videoView !== ""
                    text: plane.player.meta || ""
                    color: plane.overTonal; opacity: 0.85; font.pixelSize: 19
                }
            }
        }
        }
    }

    // title and meta
    Column {
        id: playerInfo
        width: parent.width
        spacing: 4
        Text {
            width: parent.width; height: 68; clip: true; wrapMode: Text.WordWrap
            text: plane.player.title || "Nothing playing"
            color: plane.ink; font.pixelSize: 27; font.weight: Font.DemiBold
        }
        Text {
            width: parent.width; elide: Text.ElideRight
            text: plane.player.author || ""
            color: plane.soft; font.pixelSize: 20
        }
        Text {
            width: parent.width; wrapMode: Text.WordWrap
            text: plane.player.meta || ""
            color: plane.player.meta && plane.player.meta.indexOf("Cannot play") === 0 ? plane.wrong : plane.soft
            font.pixelSize: 19
        }
    }

    // progress track: tap or drag to seek
    Item {
        id: trackWrap
        width: parent.width
        height: 62
        property real part: plane.partOf(plane.player.pos, plane.player.dur)
        property real dragPart: 0
        property bool dragging: false
        function seekAt(x) {
            var p = Math.max(0, Math.min(1, x / track.width));
            var d = plane.secondsOf(plane.player.dur);
            if (d > 0) plane.seekSeconds(p * d);
        }
        Rectangle {
            id: track
            x: 12; width: parent.width - 24; y: 18; height: 14; radius: 7; color: plane.line
            Rectangle {
                width: parent.width * (trackWrap.dragging ? trackWrap.dragPart : trackWrap.part)
                height: parent.height; radius: 7; color: plane.primary
            }
            Rectangle {
                x: parent.width * (trackWrap.dragging ? trackWrap.dragPart : trackWrap.part) - width / 2
                anchors.verticalCenter: parent.verticalCenter
                width: 32; height: 32; radius: 16; color: plane.primary
            }
            MouseArea {
                id: trackArea
                anchors.fill: parent; anchors.leftMargin: -14; anchors.rightMargin: -14
                onPressed: function(mouse) { trackWrap.dragging = true; trackWrap.dragPart = Math.max(0, Math.min(1, mouse.x / width)); }
                onPositionChanged: function(mouse) { if (trackWrap.dragging) trackWrap.dragPart = Math.max(0, Math.min(1, mouse.x / width)); }
                onReleased: function(mouse) { if (trackWrap.dragging) { trackWrap.dragging = false; trackWrap.seekAt(mouse.x); } }
            }
        }
        Text {
            anchors { left: parent.left; leftMargin: 12; top: track.bottom; topMargin: 4 }
            text: plane.player.pos || "0:00"; color: plane.soft; font.pixelSize: 20
        }
        Text {
            anchors { right: parent.right; rightMargin: 12; top: track.bottom; topMargin: 4 }
            text: plane.player.dur || "0:00"; color: plane.soft; font.pixelSize: 20
        }
    }

    // transport controls
    Row {
        id: controls
        width: parent.width
        spacing: 10
        property real btnW: (parent.width - (plane.videoView !== "" ? 40 : 30)) / (plane.videoView !== "" ? 5 : 4)
        Press {
            width: controls.btnW; height: 64; quiet: true; small: true; label: "-15s"
            onHit: plane.nudge(-15)
        }
        Press {
            width: controls.btnW; height: 64; strong: true; small: true
            label: plane.playing === 1 && plane.paused !== 1 ? "Pause" : "Play"
            onHit: plane.playing === 1 ? plane.togglePause() : plane.play()
        }
        Press {
            width: controls.btnW; height: 64; quiet: true; small: true; label: "+15s"
            onHit: plane.nudge(15)
        }
        Press {
            width: controls.btnW; height: 64; quiet: true; small: true; label: "Fullscreen"
            visible: plane.videoView !== ""
            onHit: plane.enterFullscreen()
        }
        Press {
            width: controls.btnW; height: 64; quiet: true; small: true; label: "Stop"
            onHit: plane.stopPlay()
        }
    }

    // subtitles on/off and track picker
    Row {
        id: ccRow
        visible: plane.player.ccAvailable === 1
        width: parent.width
        spacing: 12
        Press {
            width: 240; height: 56; small: true
            quiet: plane.player.ccOn !== 1; strong: plane.player.ccOn === 1
            label: plane.player.ccLabel || "CC Off"
            onHit: plane.cycleCC()
        }
        Text {
            height: 56; verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            width: parent.width - 252
            text: plane.player.ccOn === 1 ? "Subtitles on. Tap to change the language or turn them off."
                                     : "Subtitles off. Tap to turn them on."
            color: plane.soft; font.pixelSize: 19
        }
    }

    Text {
        width: parent.width
        wrapMode: Text.WordWrap
        text: plane.warningText !== "" ? plane.warningText : plane.statusText
        color: plane.warningText !== "" ? plane.wrong : plane.soft
        font.pixelSize: 21
    }
        }
    }
}
