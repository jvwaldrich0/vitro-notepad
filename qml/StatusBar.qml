// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Item {
    id: bar
    required property var app
    readonly property var doc: app.doc
    height: 30
    function number(n) { return (n ?? 0).toLocaleString(Qt.locale(), "f", 0); }

    component Word: Rectangle {
        id: word
        property string text
        property string label
        signal clicked(point at)
        width: name.implicitWidth + 16
        height: 22
        radius: 11
        color: area.containsMouse ? Theme.hover : "transparent"
        border.width: activeFocus ? 2 : 0
        border.color: Theme.accent
        activeFocusOnTab: true
        Behavior on color { ColorAnimation { duration: Theme.quick } }
        Accessible.role: Accessible.Button
        Accessible.name: label + ": " + text
        Accessible.onPressAction: clicked(mapToItem(null, 0, -8))
        Keys.onSpacePressed: clicked(mapToItem(null, 0, -8))
        Keys.onReturnPressed: clicked(mapToItem(null, 0, -8))
        Text { id: name; anchors.centerIn: parent; text: word.text; textFormat: Text.PlainText; color: area.containsMouse ? Theme.text : Theme.dim; font { pixelSize: 12; features: ({ "tnum": 1 }) } }
        MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: { tip.hide(); word.clicked(word.mapToItem(null, 0, -8)); } }
        Tip { id: tip; shown: area.containsMouse; text: word.label; above: true }
    }

    Row {
        x: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
        Word { label: qsTr("Go to a line"); text: qsTr("Line %1, column %2").arg(bar.number(bar.doc?.line)).arg(bar.number(bar.doc?.column)); onClicked: bar.app.goToLine() }
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: bar.doc?.selected ? qsTr("%1 selected").arg(bar.number(bar.doc.selected)) : bar.doc?.saving ? qsTr("Saving…") : bar.doc?.modified && !bar.app.pad.unprotected && bar.width > 640 ? qsTr("Not saved, kept for you") : ""
            color: Theme.faint
            font.pixelSize: 12
        }
    }
    Row {
        anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
        spacing: 2
        Word { visible: bar.width > 520; label: qsTr("Language"); text: bar.app.editor.languageName || qsTr("Plain text"); onClicked: at => bar.app.languageMenu() }
        Word { visible: bar.width > 460; label: qsTr("Line endings"); text: bar.app.endingName(bar.doc?.ending); onClicked: at => bar.app.endingMenu(at) }
        Word { label: qsTr("Encoding"); text: bar.app.codecName(bar.doc?.codec, bar.doc?.bom); onClicked: at => bar.app.codecMenu(false, at) }
    }
}
