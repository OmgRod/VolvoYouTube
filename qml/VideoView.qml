// Video surface for the Windows preview build. Only loaded when the program
// sets plane.videoView and plane.videoActive; the car never loads this file
// because Sensus Qt does not have the QtMultimedia module here.
import QtQuick 2.0
import QtMultimedia

VideoOutput {
    anchors.fill: parent
    fillMode: VideoOutput.PreserveAspectFit
}
