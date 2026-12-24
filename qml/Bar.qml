// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// A scroll bar for what isn't a Flickable.
Item {
    id: bar
    property bool across: false
    property real position: 0 // 0 to 1
    property real part: 1
    signal asked(real position)
    readonly property real track: (across ? width : height) - 4
    readonly property real thumb: Math.max(28, track * part)
    visible: part < 1
    implicitWidth: 12
    implicitHeight: 12
    Rectangle {
        property real thick: area.containsMouse || area.pressed ? 7 : 4
        readonly property real along: 2 + (bar.track - bar.thumb) * bar.position
        x: bar.across ? along : bar.width - thick - 2
        y: bar.across ? bar.height - thick - 2 : along
        width: bar.across ? bar.thumb : thick
        height: bar.across ? thick : bar.thumb
        radius: thick / 2
        color: Qt.alpha(Theme.text, area.pressed ? 0.5 : area.containsMouse ? 0.38 : 0.22)
        Behavior on thick { NumberAnimation { duration: Theme.quick } }
        Behavior on color { ColorAnimation { duration: Theme.quick } }
    }
    MouseArea {
        id: area
        property real grip: 0
        anchors.fill: parent
        hoverEnabled: true
        preventStealing: true
        function at(mouse) { return bar.across ? mouse.x : mouse.y; }
        function ask(mouse) { bar.asked(Math.max(0, Math.min(1, (at(mouse) - grip - 2) / Math.max(1, bar.track - bar.thumb)))); }
        onPressed: mouse => {
            const start = 2 + (bar.track - bar.thumb) * bar.position, offset = at(mouse) - start;
            grip = offset >= 0 && offset <= bar.thumb ? offset : bar.thumb / 2;
            ask(mouse);
        }
        onPositionChanged: mouse => { if (pressed) ask(mouse); }
    }
}
