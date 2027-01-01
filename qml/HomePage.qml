// Home page: search box, Home/History tabs and the video list.
// Instantiated by main.qml; uses the root item "plane" for state and commands.
import QtQuick 2.0

Item {
    id: homePage

    // search row
    Rectangle {
        id: searchBox
        x: 0; y: 0; width: parent.width; height: 68; radius: 34
        color: plane.card; border.width: 1; border.color: searchArea.containsMouse ? plane.primary : plane.line
        Text {
            anchors { left: parent.left; leftMargin: 26; right: searchBtn.left; rightMargin: 16; verticalCenter: parent.verticalCenter }
            elide: Text.ElideRight
            text: plane.searchText.length > 0 ? plane.searchText : "Search YouTube"
            color: plane.searchText.length > 0 ? plane.ink : plane.soft
            font.pixelSize: 25
        }
        MouseArea {
            id: searchArea; anchors.fill: parent; hoverEnabled: true
            onClicked: keyboard.open("search", plane.searchText)
        }
        Press {
            id: searchBtn
            anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
            width: 132; height: 56; small: true; strong: true; label: "Search"
            onHit: { if (plane.searchText.length > 0) plane.searchNow(); else keyboard.open("search", plane.searchText); }
        }
    }

    // tabs
    Row {
        id: tabs
        y: 80; spacing: 10
        Press {
            width: 182; height: 56; small: true; strong: plane.homeTab === 0; quiet: plane.homeTab !== 0
            label: "Home"
            onHit: plane.goHome(0)
        }
        Press {
            width: 182; height: 56; small: true; strong: plane.homeTab === 1; quiet: plane.homeTab !== 1
            label: "History"
            onHit: plane.goHome(1)
        }
        Press {
            width: 182; height: 56; small: true; strong: plane.homeTab === 2; quiet: plane.homeTab !== 2
            label: "Downloads"
            visible: plane.videoView !== ""
            onHit: plane.goHome(2)
        }
        Rectangle {
            y: 8; width: 12; height: 40; radius: 6; color: plane.line
        }
        Text {
            y: 8; height: 40; verticalAlignment: Text.AlignVCenter
            text: plane.homeItems.length + (plane.homeItems.length === 1 ? " video" : " videos")
            color: plane.soft; font.pixelSize: 22
        }
    }

    // status line
    Text {
        id: homeStatus
        y: 144; width: parent.width; height: 34
        elide: Text.ElideRight
        text: plane.statusText
        color: plane.soft; font.pixelSize: 21
    }

    // empty state / offline helper
    Column {
        visible: plane.homeItems.length === 0
        anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 230 }
        width: parent.width - 60; spacing: 18
        Text {
            width: parent.width; horizontalAlignment: Text.AlignHCenter
            text: plane.homeTab === 1 ? "No watch history yet"
                  : (plane.homeTab === 2 ? "No downloads yet" : "No videos yet")
            color: plane.ink; font.pixelSize: 30; font.weight: Font.DemiBold
        }
        Text {
            width: parent.width; horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: plane.homeTab === 2
                  ? "Open a video and tap Download to save it for offline play."
                  : (plane.connected === 1
                     ? "Tap Refresh to load YouTube, or use Search."
                     : "This unit cannot reach YouTube. Check the network and tap Refresh.")
            color: plane.soft; font.pixelSize: 23
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter; spacing: 14
            Press {
                width: 190; height: 60; strong: true; label: "Refresh"
                onHit: { if (plane.homeTab === 2) plane.goHome(2); else plane.retry(); }
            }
            Press {
                width: 190; height: 60; quiet: true; label: "Settings"
                onHit: plane.navigateTo(3)
            }
        }
    }

    // video list
    ListView {
        id: homeList
        property real savedY: 0
        visible: plane.homeItems.length > 0
        anchors { left: parent.left; right: parent.right; top: homeStatus.bottom; bottom: parent.bottom }
        clip: true
        spacing: 14
        model: plane.homeItems
        boundsBehavior: Flickable.StopAtBounds
        onModelChanged: {
            if (savedY > 0) {
                contentY = Math.min(savedY, Math.max(0, contentHeight - height))
                savedY = 0
            }
        }
        onAtYEndChanged: {
            if (atYEnd && plane.homeItems.length >= 20 && (plane.homeTab === 0 || plane.homeTab === 3)) {
                savedY = contentY
                plane.send(29, 0)
            }
        }
        footer: Item {
            width: homeList.width
            height: (plane.homeTab === 0 || plane.homeTab === 3) && plane.homeItems.length >= 20 ? 140 : 12
            Rectangle {
                visible: (plane.homeTab === 0 || plane.homeTab === 3) && plane.homeItems.length >= 20
                y: 14; width: parent.width; height: 112; radius: 20
                color: plane.card; border.width: 1; border.color: plane.line
                opacity: 0.65
                Rectangle {
                    x: 12; y: 12; width: 156; height: 88; radius: 14
                    color: plane.line
                }
                Column {
                    x: 184; y: 18; width: parent.width - 204; spacing: 10
                    Rectangle { width: parent.width * 0.75; height: 22; radius: 6; color: plane.line }
                    Rectangle { width: parent.width * 0.45; height: 16; radius: 6; color: plane.line }
                    Text { text: "Loading more videos..."; color: plane.soft; font.pixelSize: 17 }
                }
            }
        }
        delegate: Rectangle {
            width: homeList.width; height: 126; radius: 20
            color: plane.card; border.width: 1; border.color: plane.line
            Rectangle {
                anchors.fill: parent; radius: 20; color: plane.overTonal
                opacity: hit.pressed ? 0.10 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } }
            }
            Item {
                id: thumb
                x: 12; anchors.verticalCenter: parent.verticalCenter
                width: 176; height: 102
                Rectangle {
                    anchors.fill: parent; radius: 14; color: plane.tintOf(modelData.id)
                    visible: !(img.status === Image.Ready && img.source !== "")
                    Text {
                        anchors.centerIn: parent
                        text: plane.initial(modelData.title)
                        color: plane.overTonal; font.pixelSize: 42; font.weight: Font.DemiBold
                    }
                }
                Image {
                    id: img
                    anchors.fill: parent; asynchronous: true; fillMode: Image.PreserveAspectCrop
                    source: modelData.cover ? modelData.cover : ""
                    visible: status === Image.Ready && source !== ""
                }
                Rectangle {
                    visible: modelData.live === 1 || (modelData.duration !== undefined && modelData.duration !== "")
                    anchors { right: parent.right; bottom: parent.bottom; rightMargin: 6; bottomMargin: 6 }
                    height: 26; radius: 7; width: durText.width + 14
                    color: modelData.live === 1 ? "#a83232" : "#b0000000"
                    Text {
                        id: durText; anchors.centerIn: parent
                        text: modelData.live === 1 ? "LIVE" : (modelData.duration || "")
                        color: "#ffffff"; font.pixelSize: 16; font.weight: Font.DemiBold
                    }
                }
            }
            Column {
                anchors { left: thumb.right; leftMargin: 16; right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                spacing: 4
                Text {
                    width: parent.width; height: 64; clip: true
                    wrapMode: Text.WordWrap
                    text: modelData.title || modelData.name || ""
                    color: plane.ink; font.pixelSize: 24; font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width; elide: Text.ElideRight
                    text: (modelData.author || "Unknown channel") + (modelData.views ? "  |  " + modelData.views : "")
                    color: plane.soft; font.pixelSize: 19
                }
                Text {
                    width: parent.width; elide: Text.ElideRight
                    visible: text !== ""
                    text: modelData.date || ""
                    color: plane.soft; font.pixelSize: 18
                }
            }
            MouseArea {
                id: hit; anchors.fill: parent
                onClicked: plane.openItem(index)
            }
            Press {
                visible: modelData.offline === 1
                anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                width: 110; height: 48; small: true; quiet: true; label: "Delete"
                onHit: plane.send(25, 0, modelData.id)
            }
        }
    }
}
