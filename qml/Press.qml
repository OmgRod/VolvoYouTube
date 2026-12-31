import QtQuick 2.0

// A button with a label: filled when it is the main thing to do, quiet for a
// secondary action (card colour with a border), else tonal.
Rectangle {
    id: me
    property string label: ""
    property bool strong: false
    property bool quiet: false
    property bool small: false
    signal hit()
    height: 64; radius: height / 2
    color: strong ? plane.primary : (quiet ? plane.card : plane.tonal)
    border.width: quiet && !strong ? 1 : 0
    border.color: plane.line
    Rectangle {
        anchors.fill: parent; radius: parent.radius
        color: me.strong ? plane.overPrimary : plane.overTonal
        opacity: area.pressed ? 0.16 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }
    Text {
        anchors.centerIn: parent
        text: me.label; textFormat: Text.PlainText
        color: me.strong ? plane.overPrimary : (me.quiet ? plane.ink : plane.overTonal)
        font.pixelSize: me.small ? 20 : 24
        font.weight: me.strong ? Font.DemiBold : Font.Normal
    }
    MouseArea { id: area; anchors.fill: parent; onClicked: me.hit() }
}
