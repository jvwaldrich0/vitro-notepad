// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// What the person should know about the open file.
Item {
    id: bar
    required property var app
    readonly property var doc: app.doc
    readonly property string what: app.pad.unprotected ? "unprotected" : doc?.notice ?? ""
    readonly property var all: ({
        unprotected: { text: qsTr("Unsaved text can't be kept safe at the moment: %1").arg(app.pad.unprotected), glyph: "warning", serious: true, yes: qsTr("Save"), run: () => app.save(doc) },
        changed: { text: doc?.modified ? qsTr("Another program changed this file, and you did too.") : qsTr("Another program changed this file."), glyph: "history", yes: qsTr("Load theirs"), run: () => doc.reload(), no: qsTr("Keep mine"), not: () => doc.keepMine() },
        gone: { text: qsTr("The file isn't there any more. This is the only copy."), glyph: "warning", serious: true, yes: qsTr("Save it again"), run: () => doc.save(doc.path) },
        binary: { text: qsTr("This isn't plain text, so it is only shown."), glyph: "lock", yes: qsTr("Edit anyway"), run: () => doc.unlock() },
        strange: { text: qsTr("Some bytes mean nothing in %1. They are shown as � and stay as they are.").arg(doc?.codec ?? ""), glyph: "info", yes: qsTr("Encoding…"), run: () => app.codecMenu(true) },
        "new": { text: qsTr("This file doesn't exist yet. It is made when you save."), glyph: "note-add" }
    })
    property var now: ({})
    onWhatChanged: if (what) now = all[what] ?? {}
    onAllChanged: if (what) now = all[what] ?? {}
    property real shown: what ? 1 : 0
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    height: shown * (card.height + 6)
    visible: shown > 0
    opacity: shown
    clip: true
    Rectangle {
        id: card
        x: 12
        width: parent.width - 24
        height: flow.height + 14
        radius: 12
        readonly property color tint: bar.now.serious ? Theme.danger : Theme.warning
        color: Qt.alpha(tint, Theme.dark ? 0.16 : 0.12)
        border.color: Qt.alpha(tint, 0.35)
        Accessible.role: Accessible.AlertMessage
        Accessible.name: bar.now.text ?? ""
        Glyph { id: sign; x: 12; y: 7 + 6; size: 16; name: bar.now.glyph ?? ""; color: card.tint }
        Flow {
            id: flow
            x: 36
            y: 7
            width: parent.width - x - 8
            spacing: 6
            Text {
                // beside the buttons when there is room, else above them
                readonly property real rest: flow.width - buttons.width - 6
                width: rest > 220 ? rest : flow.width
                height: Math.max(28, implicitHeight)
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: bar.now.text ?? ""
                textFormat: Text.PlainText
                color: Theme.text
                font.pixelSize: 13
            }
            Row {
                id: buttons
                spacing: 6
                PillButton { visible: !!bar.now.no; implicitHeight: 28; text: bar.now.no ?? ""; onClicked: bar.now.not() }
                PillButton { visible: !!bar.now.yes; implicitHeight: 28; text: bar.now.yes ?? ""; onClicked: bar.now.run() }
                GlyphButton { visible: ["gone", "strange", "new", "binary"].includes(bar.what); glyph: "close"; label: qsTr("Close"); onClicked: bar.doc.dismissNotice() }
            }
        }
    }
}
