// Detail page: cover, title, badges, Play, description, Up next and comments.
// Instantiated by main.qml; uses the root item "plane" for state and commands.
import QtQuick 2.0

Item {
    id: detailPage

    Row {
        id: detailHead
        width: parent.width; height: 58; spacing: 12
        Press {
            width: 138; height: 54; small: true; quiet: true; label: "Back"
            onHit: plane.goBack()
        }
        Text {
            height: 54; verticalAlignment: Text.AlignVCenter
            text: "Video"; color: plane.soft; font.pixelSize: 23
        }
    }

    Flickable {
        id: detailFlick
        anchors { left: parent.left; right: parent.right; top: detailHead.bottom; bottom: parent.bottom }
        clip: true
        contentWidth: width
        contentHeight: detailCol.height + 24
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: detailCol
            width: detailFlick.width
            spacing: 14

            // cover
            Rectangle {
                width: parent.width; height: 230; radius: 20
                color: plane.tintOf(plane.detail.id); clip: true
                Text {
                    anchors.centerIn: parent
                    visible: coverImg.status !== Image.Ready || plane.coverUrl === ""
                    text: plane.initial(plane.detail.title)
                    color: plane.overTonal; font.pixelSize: 72; font.weight: Font.DemiBold
                }
                Image {
                    id: coverImg
                    anchors.fill: parent; asynchronous: true
                    fillMode: Image.PreserveAspectCrop; source: plane.coverUrl
                    visible: status === Image.Ready && plane.coverUrl !== ""
                }
            }

            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: plane.detail.title || "Video"
                color: plane.ink; font.pixelSize: 30; font.weight: Font.DemiBold
            }
            Row {
                spacing: 10
                Rectangle {
                    visible: plane.detail.duration !== ""
                    height: 34; radius: 10; width: dText.width + 22; color: plane.raised
                    Text { id: dText; anchors.centerIn: parent; text: plane.detail.duration || ""; color: plane.ink; font.pixelSize: 19 }
                }
                Rectangle {
                    visible: plane.detail.quality !== ""
                    height: 34; radius: 10; width: qText.width + 22; color: plane.tonal
                    Text { id: qText; anchors.centerIn: parent; text: plane.detail.quality || ""; color: plane.overTonal; font.pixelSize: 19 }
                }
                Rectangle {
                    visible: plane.detail.isLive === 1
                    height: 34; radius: 10; width: liveText.width + 22; color: "#7a2626"
                    Text { id: liveText; anchors.centerIn: parent; text: "LIVE"; color: "#ffffff"; font.pixelSize: 19; font.weight: Font.DemiBold }
                }
                Rectangle {
                    visible: (plane.detail.views || "") !== ""
                    height: 34; radius: 10; width: viewsText.width + 22; color: plane.raised
                    Text { id: viewsText; anchors.centerIn: parent; text: plane.detail.views || ""; color: plane.ink; font.pixelSize: 19 }
                }
                Rectangle {
                    visible: (plane.detail.date || "") !== ""
                    height: 34; radius: 10; width: dateText.width + 22; color: plane.raised
                    Text { id: dateText; anchors.centerIn: parent; text: plane.detail.date || ""; color: plane.ink; font.pixelSize: 19 }
                }
                Rectangle {
                    visible: plane.detail.likes !== undefined && plane.detail.likes !== ""
                    height: 34; radius: 10; width: likeText.width + 22; color: plane.raised
                    Text { id: likeText; anchors.centerIn: parent; text: "Likes  " + (plane.detail.likes || ""); color: plane.ink; font.pixelSize: 19 }
                }
            }
            Press {
                visible: (plane.detail.author || "") !== ""
                width: Math.min(parent.width, authorLabel.width + 44); height: 46; small: true; quiet: true
                label: ""
                onHit: {
                    if ((plane.detail.channelId || "") !== "") plane.send(28, 0, plane.detail.channelId);
                    else plane.send(3, 0, plane.detail.author);
                }
                Text {
                    id: authorLabel
                    anchors.centerIn: parent
                    text: (plane.detail.author || "Unknown channel") + "  ›"
                    color: plane.primary; font.pixelSize: 20; font.weight: Font.DemiBold
                }
            }
            Press {
                width: parent.width; height: 68; strong: true
                label: "Play"
                onHit: plane.play()
            }

            // download for offline play (Windows only)
            Row {
                id: downloadRow
                visible: plane.videoView !== ""
                width: parent.width; spacing: 10
                property bool busy: plane.downloadId === plane.detail.id && plane.downloadState === "downloading"
                property bool failed: plane.downloadId === plane.detail.id && plane.downloadState === "error"
                Press {
                    width: 250; height: 60; small: true; quiet: true
                    label: downloadRow.busy ? ("Cancel  " + plane.downloadProgress + "%")
                           : (plane.detail.downloaded === 1 ? "Remove download" : "Download")
                    onHit: {
                        if (downloadRow.busy) plane.cancelDownload();
                        else if (plane.detail.downloaded === 1) plane.deleteDownload();
                        else plane.downloadCurrent();
                    }
                }
                Text {
                    width: parent.width - 260; height: 60
                    verticalAlignment: Text.AlignVCenter; wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    text: downloadRow.busy
                          ? ("Downloading " + plane.downloadProgress + "%. Keep the app open.")
                          : (downloadRow.failed
                             ? plane.downloadMessage
                             : (plane.detail.downloaded === 1
                                ? "Saved offline (" + (plane.detail.downloadSize || "") + "). Play uses this copy."
                                : "Saves a 720p copy to this device. Free storage: " + (plane.settings.storageText || "unknown")))
                    color: downloadRow.failed ? plane.wrong : plane.soft
                    font.pixelSize: 18
                }
            }

            Rectangle {
                visible: (plane.detail.playReason !== undefined && plane.detail.playReason !== "") || plane.warningText !== ""
                width: parent.width; height: reasonText.height + 28; radius: 16
                color: "#2b1d1d"; border.width: 1; border.color: "#5a3434"
                Text {
                    id: reasonText
                    x: 18; y: 14; width: parent.width - 36
                    wrapMode: Text.WordWrap
                    text: (plane.detail.playReason !== undefined && plane.detail.playReason !== "") ? plane.detail.playReason : plane.warningText
                    color: plane.wrong; font.pixelSize: 21
                }
            }

            // description
            Card {
                width: parent.width; height: descCol.height + 32
                Column {
                    id: descCol
                    x: 18; y: 16; width: parent.width - 36; spacing: 8
                    Text { text: "Description"; color: plane.primary; font.pixelSize: 22; font.weight: Font.DemiBold }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: plane.detail.description && plane.detail.description !== "" ? plane.detail.description : "(no description)"
                        color: plane.ink; font.pixelSize: 21
                    }
                }
            }

            // suggestions
            Text {
                visible: plane.detail.suggestions !== undefined && plane.detail.suggestions.length > 0
                text: "Up next  (" + (plane.detail.suggestions ? plane.detail.suggestions.length : 0) + ")"
                color: plane.primary; font.pixelSize: 23; font.weight: Font.DemiBold
            }
            Repeater {
                model: plane.detail.suggestions
                Rectangle {
                    width: detailCol.width; height: 112; radius: 18
                    color: plane.card; border.width: 1; border.color: plane.line
                    Rectangle {
                        anchors.fill: parent; radius: 18; color: plane.overTonal
                        opacity: sHit.pressed ? 0.10 : 0
                    }
                    Item {
                        x: 10; anchors.verticalCenter: parent.verticalCenter
                        width: 152; height: 90
                        Rectangle {
                            anchors.fill: parent; radius: 12; color: plane.tintOf(modelData.id)
                            visible: !(sImg.status === Image.Ready && sImg.source !== "")
                            Text { anchors.centerIn: parent; text: plane.initial(modelData.title); color: plane.overTonal; font.pixelSize: 36; font.weight: Font.DemiBold }
                        }
                        Image {
                            id: sImg; anchors.fill: parent; asynchronous: true
                            fillMode: Image.PreserveAspectCrop
                            source: modelData.cover ? modelData.cover : ""
                            visible: status === Image.Ready && source !== ""
                        }
                        Rectangle {
                            visible: modelData.duration !== ""
                            anchors { right: parent.right; bottom: parent.bottom; rightMargin: 5; bottomMargin: 5 }
                            height: 24; radius: 6; width: sDur.width + 12; color: "#b0000000"
                            Text { id: sDur; anchors.centerIn: parent; text: modelData.duration || ""; color: "#ffffff"; font.pixelSize: 15 }
                        }
                    }
                    Column {
                        anchors { left: parent.left; leftMargin: 174; right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                        spacing: 3
                        Text {
                            width: parent.width; height: 58; clip: true
                            wrapMode: Text.WordWrap
                            text: modelData.title || modelData.name || ""
                            color: plane.ink; font.pixelSize: 22; font.weight: Font.DemiBold
                        }
                        Text {
                            width: parent.width; elide: Text.ElideRight
                            text: (modelData.author || "") + (modelData.views ? "  |  " + modelData.views : "")
                            color: plane.soft; font.pixelSize: 18
                        }
                    }
                    MouseArea {
                        id: sHit; anchors.fill: parent
                        onClicked: plane.openSuggestion(index)
                    }
                }
            }

            // comments
            Text {
                visible: (plane.detail.comments !== undefined && plane.detail.comments.length > 0) || (plane.detail.commentsTotal !== undefined && plane.detail.commentsTotal !== "")
                text: "Comments  (" + (plane.detail.comments ? plane.detail.comments.length : 0)
                      + (plane.detail.commentsTotal !== undefined && plane.detail.commentsTotal !== "" ? " of " + plane.detail.commentsTotal : "")
                      + ")"
                color: plane.primary; font.pixelSize: 23; font.weight: Font.DemiBold
            }
            Text {
                visible: plane.detail.commentsTotal !== undefined && plane.detail.commentsTotal !== ""
                      && (plane.detail.comments === undefined || plane.detail.comments.length === 0)
                text: "Comment count: " + (plane.detail.commentsTotal || "")
                color: plane.soft; font.pixelSize: 20
            }
            Repeater {
                model: plane.detail.comments
                Card {
                    width: detailCol.width; height: cmCol.height + 28
                    Column {
                        id: cmCol
                        x: 16; y: 14; width: parent.width - 32; spacing: 5
                        Row {
                            width: parent.width; spacing: 10
                            Text { text: modelData.author || ""; color: plane.primary; font.pixelSize: 20; font.weight: Font.DemiBold }
                            Text { text: modelData.date || ""; color: plane.soft; font.pixelSize: 18 }
                            Text {
                                visible: (modelData.likes || "") !== ""
                                text: (modelData.likes || "") + " likes"; color: plane.soft; font.pixelSize: 18
                            }
                        }
                        Text {
                            width: parent.width; wrapMode: Text.WordWrap
                            text: modelData.text || ""
                            color: plane.ink; font.pixelSize: 21
                        }
                    }
                }
            }
            Item { width: 1; height: 10 }
        }
    }
}
