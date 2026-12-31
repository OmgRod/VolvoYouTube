import QtQuick 2.0

// A labelled text field. Tapping it opens the on-screen keyboard (or, on
// Windows, the hardware keyboard also works while the on-screen one is open).
Item {
    id: me
    property string label: ""
    property string text: ""
    property string placeholder: ""
    property bool secret: false
    signal tapped()
    height: 96
    Text {
        y: 0; text: me.label; color: plane.soft; font.pixelSize: 20
    }
    Rectangle {
        y: 30; width: parent.width; height: 66; radius: 16
        color: plane.card
        border.width: 1; border.color: area.containsMouse ? plane.primary : plane.line
        Behavior on border.color { ColorAnimation { duration: 120 } }
        Text {
            anchors.fill: parent; anchors.leftMargin: 22; anchors.rightMargin: 22
            verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
            text: me.text.length > 0 ? (me.secret ? plane.stars(me.text.length) : me.text) : me.placeholder
            color: me.text.length > 0 ? plane.ink : plane.line
            font.pixelSize: 27
        }
        MouseArea {
            id: area; anchors.fill: parent; hoverEnabled: true
            onClicked: me.tapped()
        }
    }
}
