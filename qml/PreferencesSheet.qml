// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Sheet {
    id: sheet
    required property var app
    glyph: "settings"
    light: true
    title: qsTr("Preferences")
    subtitle: "Vitro Notepad " + Qt.application.version
    component Choice: Item {
        property string text
        default property alias content: end.data
        width: parent.width
        height: 34
        Text { anchors { left: parent.left; right: end.left; rightMargin: 12; verticalCenter: parent.verticalCenter } elide: Text.ElideRight; text: parent.text; color: Theme.text; font.pixelSize: 13 }
        Row { id: end; spacing: 6; anchors { right: parent.right; verticalCenter: parent.verticalCenter } }
    }
    Choice { text: qsTr("Wrap long lines"); Toggle { label: parent.parent.text; on: sheet.app.wrap; onToggled: on => sheet.app.wrap = on } }
    Choice { text: qsTr("Line numbers"); Toggle { label: parent.parent.text; on: sheet.app.numbers; onToggled: on => sheet.app.numbers = on } }
    Choice { text: qsTr("Colors for code"); Toggle { label: parent.parent.text; on: sheet.app.colored; onToggled: on => sheet.app.colored = on } }
    Choice { text: qsTr("The Tab key writes spaces"); Toggle { label: parent.parent.text; on: sheet.app.spaces; onToggled: on => sheet.app.spaces = on } }
    Choice {
        text: qsTr("Width of a tab")
        Repeater {
            model: [2, 4, 8]
            Chip { required property int modelData; text: modelData; set: sheet.app.tabSize === modelData; tint: Theme.accent; onClicked: sheet.app.tabSize = modelData }
        }
    }
    Choice {
        text: qsTr("Size of the letters")
        GlyphButton { glyph: "remove"; label: qsTr("Smaller"); onClicked: sheet.app.zoom(-1) }
        Text { width: 24; height: 28; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; text: sheet.app.fontSize; color: Theme.text; font.pixelSize: 13 }
        GlyphButton { glyph: "add"; label: qsTr("Larger"); onClicked: sheet.app.zoom(1) }
    }
    buttons: PillButton { primary: true; text: qsTr("Done"); onClicked: sheet.open = false }
}
