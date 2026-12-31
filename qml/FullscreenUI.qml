// Fullscreen controls: close button, bottom bar (seek, buttons, time).
// Shown over VideoLayer.qml while plane.fullscreenMode === 1.
import QtQuick 2.0

Item {
    id: fullscreenUI
    anchors.fill: parent
    z: 40
    visible: plane.fullscreenMode === 1

    // semi-transparent close button
    Rectangle {
        id: fsClose
        anchors { top: parent.top; right: parent.right; topMargin: 22; rightMargin: 24 }
        width: 136; height: 56; radius: 28
        color: fsCloseArea.pressed ? "#cc26282b" : "#80000000"
        border.width: 1; border.color: "#55ffffff"
        Text {
            anchors.centerIn: parent
            text: "Close"; color: "#ffffff"
            font.pixelSize: 23; font.weight: Font.DemiBold
        }
        MouseArea { id: fsCloseArea; anchors.fill: parent; onClicked: plane.exitFullscreen() }
    }

    // bottom bar: progress track, buttons, time
    Rectangle {
        id: fsBar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom
                  leftMargin: 24; rightMargin: 24; bottomMargin: 24 }
        height: 148; radius: 26
        color: "#99000000"; border.width: 1; border.color: "#33ffffff"
        MouseArea { anchors.fill: parent }

        Item {
            id: fsTrackWrap
            x: 24; y: 22; width: parent.width - 48; height: 40
            property real part: plane.partOf(plane.player.pos, plane.player.dur)
            function seekAt(px) {
                var p = Math.max(0, Math.min(1, px / fsTrack.width));
                var d = plane.secondsOf(plane.player.dur);
                if (d > 0) plane.seekSeconds(p * d);
            }
            Rectangle {
                id: fsTrack
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                height: 12; radius: 6; color: "#66ffffff"
                Rectangle {
                    width: parent.width * fsTrackWrap.part
                    height: parent.height; radius: 6; color: plane.primary
                }
            }
            MouseArea {
                anchors.fill: parent
                onClicked: fsTrackWrap.seekAt(mouse.x)
            }
        }

        Row {
            anchors { left: parent.left; leftMargin: 24; bottom: parent.bottom; bottomMargin: 20 }
            spacing: 10
            Press {
                width: 132; height: 56; small: true; quiet: true; label: "-15s"
                onHit: { plane.nudge(-15); plane.showFsHint("-15s"); }
            }
            Press {
                width: 150; height: 56; small: true; strong: true
                label: plane.playing === 1 && plane.paused !== 1 ? "Pause" : "Play"
                onHit: plane.playing === 1 ? plane.togglePause() : plane.play()
            }
            Press {
                width: 132; height: 56; small: true; quiet: true; label: "+15s"
                onHit: { plane.nudge(15); plane.showFsHint("+15s"); }
            }
            Press {
                width: 180; height: 56; small: true; quiet: true
                visible: plane.player.ccAvailable === 1
                label: plane.player.ccLabel || "CC Off"
                onHit: plane.cycleCC()
            }
            Press {
                width: 120; height: 56; small: true; quiet: true; label: "Stop"
                onHit: plane.stopPlay()
            }
        }

        Text {
            anchors { right: parent.right; rightMargin: 28; bottom: parent.bottom; bottomMargin: 30 }
            text: (plane.player.pos || "0:00") + " / " + (plane.player.dur || "0:00")
            color: "#ffffff"; font.pixelSize: 22
        }
    }
}
