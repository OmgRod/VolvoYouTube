// Settings page: Google sign-in, status, cache/history/log.
// Instantiated by main.qml; uses the root item "plane" for state and commands.
import QtQuick 2.0

Item {
    id: settingsPage

    Row {
        id: settingsHead
        width: parent.width; height: 58; spacing: 14
        Press {
            width: 138; height: 54; small: true; quiet: true; label: "Back"
            onHit: plane.goBack()
        }
        Text {
            height: 54; verticalAlignment: Text.AlignVCenter
            text: "Settings"; color: plane.soft; font.pixelSize: 23
        }
    }

    Flickable {
        id: setFlick
        anchors { left: parent.left; right: parent.right; top: settingsHead.bottom; bottom: parent.bottom }
        clip: true
        contentWidth: width
        contentHeight: setCol.height + 20
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: setCol
            width: setFlick.width
            spacing: 14

            Card {
                width: parent.width; height: accountCol.height + 32
                Column {
                    id: accountCol
                    x: 22; y: 16; width: parent.width - 44; spacing: 8
                    Text { text: "Google account"; color: plane.primary; font.pixelSize: 22; font.weight: Font.DemiBold }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        visible: plane.settings.signedIn === 1 && plane.settings.signinActive !== 1
                        text: "Signed in. Home shows the recommendations from your YouTube account."
                        color: plane.ink; font.pixelSize: 21
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        visible: plane.settings.signinActive === 1
                        text: "Open google.com/device in a browser and enter this code:"
                        color: plane.ink; font.pixelSize: 21
                    }
                    Text {
                        visible: plane.settings.signinActive === 1
                        text: plane.settings.signinCode || ""
                        color: plane.primary; font.pixelSize: 40; font.weight: Font.DemiBold
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        visible: plane.settings.signinActive === 1
                        text: (plane.settings.signinUrl || "https://www.google.com/device") + "  (the app checks automatically)"
                        color: plane.soft; font.pixelSize: 19
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        visible: plane.settings.signedIn !== 1 && plane.settings.signinActive !== 1
                        text: "Sign in to get personalized recommendations on Home, like the YouTube website. The token is stored on this device only."
                        color: plane.soft; font.pixelSize: 20
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        visible: (plane.settings.authError || "") !== ""
                        text: plane.settings.authError || ""
                        color: plane.wrong; font.pixelSize: 20
                    }
                    Row {
                        spacing: 12
                        Press {
                            width: 250; height: 58; small: true; strong: true; label: "Sign in with Google"
                            visible: plane.settings.signedIn !== 1 && plane.settings.signinActive !== 1
                            onHit: plane.send(18, 0)
                        }
                        Press {
                            width: 200; height: 58; small: true; quiet: true; label: "Open browser"
                            visible: plane.settings.signinActive === 1 && plane.videoView !== ""
                            onHit: plane.send(21, 0)
                        }
                        Press {
                            width: 150; height: 58; small: true; quiet: true; label: "Cancel"
                            visible: plane.settings.signinActive === 1
                            onHit: plane.send(20, 0)
                        }
                        Press {
                            width: 170; height: 58; small: true; quiet: true; label: "Sign out"
                            visible: plane.settings.signedIn === 1 && plane.settings.signinActive !== 1
                            onHit: plane.send(19, 0)
                        }
                    }
                }
            }

            Card {
                width: parent.width; height: statusCol.height + 32
                Column {
                    id: statusCol
                    x: 22; y: 16; width: parent.width - 44; spacing: 8
                    Text { text: "Status"; color: plane.primary; font.pixelSize: 22; font.weight: Font.DemiBold }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: plane.settings.connected === 1 ? "Connected to YouTube" : "Not connected"
                        color: plane.ink; font.pixelSize: 22
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: "Region: " + (plane.settings.country || "US") + "   |   Language: " + (plane.settings.lang || "en")
                        color: plane.soft; font.pixelSize: 20
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: "Thumbnail cache: " + (plane.settings.cacheKb || 0) + " kB   |   History: " + (plane.settings.history || 0) + " videos"
                        color: plane.soft; font.pixelSize: 20
                    }
                }
            }

            Card {
                width: parent.width; height: prefsCol.height + 32
                Column {
                    id: prefsCol
                    x: 22; y: 16; width: parent.width - 44; spacing: 10
                    Text { text: "Preferences"; color: plane.primary; font.pixelSize: 22; font.weight: Font.DemiBold }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: "Playback, region, and quick maintenance"
                        color: plane.soft; font.pixelSize: 19
                    }
                    Row {
                        spacing: 12
                        Press {
                            width: 210; height: 54; small: true; quiet: true
                            label: "Refresh Home"
                            onHit: { plane.send(1, 0); plane.goBack(); }
                        }
                        Press {
                            width: 210; height: 54; small: true; quiet: true
                            label: "Clear Cache"
                            onHit: plane.send(12, 0)
                        }
                        Press {
                            width: 210; height: 54; small: true; quiet: true
                            label: "Clear History"
                            onHit: plane.send(16, 0)
                        }
                    }
                }
            }

            Card {
                width: parent.width; height: storageCol.height + 32
                Column {
                    id: storageCol
                    x: 22; y: 16; width: parent.width - 44; spacing: 6
                    Text { text: "Storage"; color: plane.primary; font.pixelSize: 22; font.weight: Font.DemiBold }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: plane.settings.storageText !== "" && plane.settings.storageText !== undefined
                              ? plane.settings.storageText
                              : "Storage space is not available"
                        color: plane.ink; font.pixelSize: 22
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: plane.settings.downloads > 0
                              ? ("Downloads: " + plane.settings.downloads
                                 + (plane.settings.downloads === 1 ? " video" : " videos")
                                 + (plane.settings.downloadsSize ? " (" + plane.settings.downloadsSize + ")" : ""))
                              : "Downloads: none"
                        color: plane.soft; font.pixelSize: 20
                    }
                    Text {
                        width: parent.width; wrapMode: Text.WordWrap
                        text: plane.videoView !== ""
                              ? "Downloads keep at least 500 MB free so the device always has space."
                              : "Video downloads are not available on this unit. Storage is only read, never changed."
                        color: plane.soft; font.pixelSize: 18
                    }
                }
            }

            Row {
                width: parent.width; spacing: 10
                Press {
                    width: (parent.width - 20) / 3; height: 62; small: true; quiet: true; label: "Clear cache"
                    onHit: plane.clearCache()
                }
                Press {
                    width: (parent.width - 20) / 3; height: 62; small: true; quiet: true; label: "Clear history"
                    onHit: plane.clearHistory()
                }
                Press {
                    width: (parent.width - 20) / 3; height: 62; small: true; quiet: true; label: "Refresh log"
                    onHit: plane.refreshLog()
                }
            }

            Text {
                width: parent.width; elide: Text.ElideMiddle
                text: "Log file: " + (plane.settings.logPath || "")
                color: plane.soft; font.pixelSize: 18
            }
            Card {
                width: parent.width; height: logText.height + 32
                Text {
                    id: logText
                    x: 16; y: 16; width: parent.width - 32
                    wrapMode: Text.WrapAnywhere
                    text: plane.logText !== "" ? plane.logText : "(empty log)"
                    color: plane.ink; font.pixelSize: 16
                    font.family: "monospace"
                }
            }
            Item { width: 1; height: 10 }
        }
    }
}
