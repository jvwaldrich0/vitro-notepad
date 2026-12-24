// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Sheet {
    id: sheet
    required property var app
    readonly property real lines: app.doc?.lines ?? 1
    title: qsTr("Go to a line")
    subtitle: qsTr("From 1 to %1").arg(lines.toLocaleString(Qt.locale(), "f", 0))
    glyph: "format-list-numbered"
    light: true
    cardWidth: 340
    first: box.input
    function show() {
        box.text = app.doc.line;
        open = true;
    }
    function go() {
        const n = parseInt(box.text);
        open = false;
        if (n > 0)
            app.doc.goTo(n);
    }
    TextBox { id: box; width: parent.width; label: qsTr("Line"); numeric: true; onAccepted: sheet.go() }
    buttons: [
        PillButton { text: qsTr("Cancel"); onClicked: sheet.dismiss() },
        PillButton { primary: true; text: qsTr("Go"); enabled: box.text !== ""; onClicked: sheet.go() }
    ]
}
