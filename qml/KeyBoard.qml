import QtQuick 2.0

// On-screen keyboard. The car has no keyboard of its own, so it is used for
// the server address, user name, password and search text. On Windows the
// user can also type on the PC keyboard while this is open.
Rectangle {
    id: kb
    visible: false
    color: plane.back
    property string target: "search"
    property string text: ""
    property bool shift: false
    property bool symbols: false
    property variant letterRows: [
        ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
        ["a", "s", "d", "f", "g", "h", "j", "k", "l"],
        ["Shift", "z", "x", "c", "v", "b", "n", "m", "Del"],
        ["?123", "Space", "Clear", "Cancel", "Done"]
    ]
    property variant symbolRows: [
        ["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"],
        ["-", "_", ".", "/", ":", "@", "#", "%", "+"],
        ["?", "!", ",", ";", "(", ")", "=", "&", "Del"],
        ["ABC", "Space", "Clear", "Cancel", "Done"]
    ]

    function open(t, v) {
        target = t;
        text = v ? v : "";
        shift = false;
        symbols = false;
        visible = true;
    }
    function title() {
        if (target === "server") return "Server address";
        if (target === "user") return "User name";
        if (target === "pass") return "Password";
        return "Search";
    }
    function shown() {
        var s = "";
        for (var i = 0; i < text.length; i++) s += target === "pass" ? "*" : text.charAt(i);
        return s;
    }
    function keyLabel(k) {
        if (shift && k.length === 1 && k >= "a" && k <= "z") return k.toUpperCase();
        return k;
    }
    function put(k) {
        if (k === "Shift") { shift = !shift; return; }
        if (k === "?123") { symbols = true; return; }
        if (k === "ABC") { symbols = false; return; }
        if (k === "Del") { text = text.slice(0, text.length - 1); return; }
        if (k === "Clear") { text = ""; return; }
        if (k === "Space") { text += " "; return; }
        if (k === "Cancel") { visible = false; return; }
        if (k === "Done") { apply(); return; }
        if (shift && k.length === 1 && k >= "a" && k <= "z") { text += k.toUpperCase(); shift = false; }
        else text += k;
    }
    function apply() {
        if (target === "server") plane.serverText = text;
        else if (target === "user") plane.userText = text;
        else if (target === "pass") plane.passText = text;
        else if (target === "search") { plane.searchText = text; visible = false; if (text.length > 0) plane.searchNow(); return; }
        visible = false;
    }
    // Keys from a PC keyboard (Windows build). Returns true if it used the key.
    function handleKey(name, ch) {
        if (!visible) return false;
        if (name === "Backspace") { text = text.slice(0, text.length - 1); return true; }
        if (name === "Enter") { apply(); return true; }
        if (name === "Escape") { visible = false; return true; }
        if (name === "Left" || name === "Right" || name === "Up" || name === "Down") return true;
        if (ch && ch.length > 0) { text += ch; return true; }
        return true;
    }

    MouseArea { anchors.fill: parent }      // nothing leaks through to the page behind

    Rectangle { anchors.fill: parent; color: "#000000"; opacity: 0.35 }

    Item {
        x: 20; y: 20
        width: kb.width - 40; height: kb.height - 40

        Rectangle {
            id: head
            width: parent.width; height: 96; radius: 20
            color: plane.card; border.width: 1; border.color: plane.line
            Text {
                anchors { left: parent.left; leftMargin: 22; verticalCenter: parent.verticalCenter }
                text: kb.title(); color: plane.ink; font.pixelSize: 28
            }
            Rectangle {
                anchors { left: parent.left; leftMargin: 280; right: parent.right; rightMargin: 18; verticalCenter: parent.verticalCenter }
                height: 60; radius: 14; color: plane.back
                border.width: 1; border.color: plane.line
                Text {
                    anchors.fill: parent; anchors.leftMargin: 16; anchors.rightMargin: 16
                    verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight
                    text: kb.shown() !== "" ? kb.shown() : "(empty)"
                    color: kb.shown() !== "" ? plane.ink : plane.line
                    font.pixelSize: 26
                }
            }
        }

        Item {
            id: keys
            anchors { top: head.bottom; topMargin: 18; left: parent.left; right: parent.right; bottom: parent.bottom }
            Repeater {
                model: kb.symbols ? kb.symbolRows : kb.letterRows
                Row {
                    property variant rowKeys: modelData
                    y: index * (keys.height / 4)
                    height: keys.height / 4
                    spacing: 8
                    Repeater {
                        model: parent.rowKeys
                        Rectangle {
                            width: (keys.width - 8 * (parent.rowKeys.length - 1)) / parent.rowKeys.length
                            height: parent.height - 8
                            radius: 14
                            color: modelData === "Done" ? plane.primary
                                 : modelData === "Cancel" ? plane.raised
                                 : modelData === "Shift" && kb.shift ? plane.chosen
                                 : plane.card
                            border.width: modelData === "Shift" ? 0 : 1
                            border.color: plane.line
                            Rectangle {
                                anchors.fill: parent; radius: 14; color: plane.overTonal
                                opacity: hit.pressed ? 0.18 : 0
                                Behavior on opacity { NumberAnimation { duration: 100 } }
                            }
                            Text {
                                anchors.centerIn: parent
                                text: kb.keyLabel(modelData)
                                color: modelData === "Done" ? plane.overPrimary : (modelData === "Shift" && kb.shift ? plane.overChosen : plane.ink)
                                font.pixelSize: modelData.length > 1 ? (modelData === "Space" ? 23 : 21) : 31
                                font.weight: modelData === "Done" ? Font.DemiBold : Font.Normal
                            }
                            MouseArea { id: hit; anchors.fill: parent; onClicked: kb.put(modelData) }
                        }
                    }
                }
            }
        }
    }
}
