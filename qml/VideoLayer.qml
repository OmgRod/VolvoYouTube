// The one video surface. In windowed mode it sits over the player page's
// 16:9 box (host); in fullscreen mode it fills the whole window.
// VideoView.qml keeps the aspect ratio (PreserveAspectFit), so it fits
// the screen without cropping. Also draws subtitles and tap hints.
import QtQuick 2.0

Item {
    id: videoLayer
    property Item host: null     // the player page's 16:9 video box
    z: 30
    visible: plane.screen === 2 && plane.videoView !== "" && plane.videoActive === 1
    property point slotPos: {
        if (host === null) return Qt.point(0, 0);
        // mapToItem is not a reactive binding, so touch layout values that
        // change when the player page opens or the window is resized.
        var t = plane.screen + host.x + host.y + host.width + host.height;
        return host.mapToItem(plane, 0, 0);
    }
    x: plane.fullscreenMode === 1 ? 0 : slotPos.x
    y: plane.fullscreenMode === 1 ? 0 : slotPos.y
    width: plane.fullscreenMode === 1 ? plane.width : (host !== null ? host.width : 0)
    height: plane.fullscreenMode === 1 ? plane.height : (host !== null ? host.height : 0)

    Loader {
        objectName: "videoSlot"
        anchors.fill: parent
        active: plane.videoView !== "" && plane.videoActive === 1
        source: plane.videoView !== "" ? plane.videoView : ""
    }

    // subtitles (shown in windowed and fullscreen mode)
    Text {
        visible: text !== ""
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom
                  bottomMargin: plane.fullscreenMode === 1 ? 196 : 12 }
        width: Math.min(parent.width - 48, 1200)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: plane.player.subtitle || ""
        color: "#ffffff"
        font.pixelSize: plane.fullscreenMode === 1 ? 30 : 19
        font.weight: Font.DemiBold
        style: Text.Outline; styleColor: "#000000"
    }

    // short hint: Paused, Playing, -15s, +15s
    Text {
        visible: plane.fsHint !== ""
        anchors.centerIn: parent
        text: plane.fsHint
        color: "#ffffff"
        font.pixelSize: plane.fullscreenMode === 1 ? 46 : 30
        font.weight: Font.DemiBold
        style: Text.Outline; styleColor: "#000000"
    }

    // tap: pause or resume. Double tap on the left or right side: -15s / +15s.
    MouseArea {
        id: videoGesture
        anchors.fill: parent
        property real lastTap: 0
        property real lastX: 0
        onReleased: {
            var now = Date.now();
            if (now - lastTap < 330 && Math.abs(mouse.x - lastX) < 140) {
                tapTimer.stop();
                lastTap = 0;
                plane.doubleTapAction(mouse.x, width);
            } else {
                lastTap = now;
                lastX = mouse.x;
                tapTimer.restart();
            }
        }
    }
}
