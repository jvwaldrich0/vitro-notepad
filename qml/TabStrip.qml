// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick

ListView {
    id: strip
    required property var app
    readonly property real each: Math.max(104, Math.min(210, (width - spacing * (count - 1)) / Math.max(1, count)))
    readonly property real wanted: count * 210 + spacing * (count - 1)
    orientation: ListView.Horizontal
    spacing: 4
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    acceptedButtons: Qt.NoButton
    model: app.pad
    currentIndex: app.pad.current
    highlightMoveDuration: Theme.calm
    function follow() { positionViewAtIndex(currentIndex, ListView.Contain); }
    onCurrentIndexChanged: Qt.callLater(follow)
    onCountChanged: Qt.callLater(follow)
    onEachChanged: Qt.callLater(follow)
    onWidthChanged: Qt.callLater(follow)
    add: Transition { NumberAnimation { properties: "opacity"; from: 0; to: 1; duration: Theme.calm } NumberAnimation { property: "scale"; from: 0.9; to: 1; duration: Theme.calm; easing.type: Easing.OutCubic } }
    remove: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Theme.quick } }
    displaced: Transition { NumberAnimation { properties: "x"; duration: Theme.calm; easing.type: Easing.OutCubic } NumberAnimation { properties: "opacity,scale"; to: 1; duration: Theme.quick } }
    move: Transition { NumberAnimation { properties: "x"; duration: Theme.calm; easing.type: Easing.OutCubic } }
    Accessible.role: Accessible.PageTabList
    WheelHandler {
        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
        onWheel: event => {
            const by = event.angleDelta.x || event.angleDelta.y;
            strip.contentX = Math.max(0, Math.min(Math.max(0, strip.contentWidth - strip.width), strip.contentX - by));
        }
    }

    delegate: Rectangle {
        id: tab
        required property int index
        required property var doc
        readonly property bool on: strip.app.pad.current === index
        readonly property string name: doc?.title || qsTr("Untitled")
        width: strip.each
        height: strip.height
        radius: 10
        color: on ? Theme.tab : area.containsMouse ? Theme.hover : "transparent"
        border.width: on ? 1 : 0
        border.color: Theme.line
        Behavior on color { ColorAnimation { duration: Theme.quick } }
        Accessible.role: Accessible.PageTab
        Accessible.name: doc?.modified ? qsTr("%1, not saved").arg(name) : name
        Accessible.selected: on
        Accessible.onPressAction: strip.app.pad.current = index
        Text {
            anchors { left: parent.left; leftMargin: 12; right: end.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
            text: tab.name
            textFormat: Text.PlainText
            elide: Text.ElideRight
            color: tab.on ? Theme.text : Theme.dim
            font.pixelSize: 13
            font.italic: !tab.doc?.path
        }
        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
            onPressed: mouse => { if (mouse.button === Qt.LeftButton) strip.app.pad.current = tab.index; }
            onClicked: mouse => {
                if (mouse.button === Qt.MiddleButton)
                    strip.app.closeTab(tab.index);
                else if (mouse.button === Qt.RightButton)
                    strip.app.tabMenu(tab.index, tab.mapToItem(null, mouse.x, mouse.y));
            }
            onPositionChanged: mouse => {
                if (!(pressedButtons & Qt.LeftButton))
                    return;
                const to = strip.indexAt(tab.x + mouse.x, 4), over = strip.itemAtIndex(to);
                // past the middle of the other one, or it would jump back at once
                if (to >= 0 && to !== tab.index && over && (to > tab.index ? tab.x + mouse.x > over.x + over.width / 2 : tab.x + mouse.x < over.x + over.width / 2))
                    strip.app.pad.move(tab.index, to);
            }
        }
        Item {
            id: end
            anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
            width: 20
            height: 20
            Rectangle { // not saved
                anchors.centerIn: parent
                visible: (tab.doc?.modified ?? false) && !cross.containsMouse && !(area.containsMouse && tab.on)
                width: 7
                height: 7
                radius: 3.5
                color: tab.on ? Theme.accent : Theme.dim
            }
            Rectangle { anchors.fill: parent; radius: 10; color: Theme.hover; visible: cross.containsMouse }
            Glyph { anchors.centerIn: parent; name: "close"; size: 13; color: cross.containsMouse ? Theme.text : Theme.dim; visible: cross.containsMouse || (area.containsMouse && tab.on) || (tab.on && !tab.doc?.modified) }
            MouseArea { id: cross; anchors.fill: parent; hoverEnabled: true; Accessible.role: Accessible.Button; Accessible.name: qsTr("Close"); onClicked: strip.app.closeTab(tab.index) }
        }
    }
}
