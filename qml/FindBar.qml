// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Item {
    id: bar
    required property var app
    readonly property var doc: app.doc
    property bool open: false
    property bool replacing: false
    property bool cased: false
    property bool words: false
    property bool expression: false
    readonly property bool wrong: open && what.text !== "" && expression && !doc?.searching && !valid
    property bool valid: true
    height: shown * (replacing ? 88 : 48)
    property real shown: open ? 1 : 0
    visible: shown > 0
    enabled: open
    clip: true
    opacity: shown
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    Behavior on height { enabled: bar.open && bar.shown === 1; NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }

    function show(replace) {
        const picked = app.editor.selectedText(200);
        replacing = replace;
        open = true;
        if (picked)
            what.text = picked;
        what.input.forceActiveFocus();
        what.input.selectAll();
        look(false);
    }
    function hide() {
        open = false;
        doc?.stopLooking();
        app.editor.forceActiveFocus();
    }
    function look(jump) {
        if (!open || !doc)
            return;
        valid = !expression || app.validExpression(what.text);
        doc.look(what.text, cased, words, expression, jump);
    }
    function step(by) {
        if (!open)
            return show(false);
        look(false);
        doc.step(by);
    }
    onDocChanged: Qt.callLater(look, false)
    onCasedChanged: look(true)
    onWordsChanged: look(true)
    onExpressionChanged: look(true)

    Keys.onEscapePressed: hide()
    Column {
        anchors { left: parent.left; right: parent.right; margins: 12 }
        y: 4
        spacing: 6
        Row {
            width: parent.width
            spacing: 4
            TextBox {
                id: what
                width: parent.width - options.width - 4
                implicitHeight: 34
                radius: 10
                hint: qsTr("Find")
                atRight: false
                room: count.visible ? count.width + 8 : 0
                border.color: bar.wrong ? Theme.danger : input.activeFocus ? Theme.accent : Theme.line
                onEdited: bar.look(true)
                input.Keys.onReturnPressed: event => bar.step(event.modifiers & Qt.ShiftModifier ? -1 : 1)
                input.Keys.onEnterPressed: bar.step(1)
                input.Keys.onDownPressed: bar.step(1)
                input.Keys.onUpPressed: bar.step(-1)
                Text {
                    id: count
                    visible: what.text !== "" && bar.width > 420
                    anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                    color: bar.wrong || (!bar.doc?.searching && !bar.doc?.matches) ? Theme.danger : Theme.dim
                    font { pixelSize: 11; features: ({ "tnum": 1 }) }
                    readonly property string total: (bar.doc?.matches ?? 0).toLocaleString(Qt.locale(), "f", 0)
                    text: bar.wrong ? qsTr("not an expression") : bar.doc?.searching ? "…" : !bar.doc?.matches ? qsTr("not found") : bar.doc.match ? qsTr("%1 of %2").arg(bar.doc.match.toLocaleString(Qt.locale(), "f", 0)).arg(total) : total
                    Accessible.role: Accessible.StaticText
                    Accessible.name: text
                }
            }
            Row {
                id: options
                spacing: 1
                anchors.verticalCenter: parent.verticalCenter
                GlyphButton { glyph: "match-case"; label: qsTr("Capital letters matter"); active: bar.cased; onClicked: bar.cased = !bar.cased }
                GlyphButton { glyph: "match-word"; label: qsTr("Whole words"); active: bar.words; onClicked: bar.words = !bar.words }
                GlyphButton { glyph: "regular-expression"; label: qsTr("Regular expression"); active: bar.expression; onClicked: bar.expression = !bar.expression }
                GlyphButton { glyph: "arrow-upward"; label: qsTr("The one before"); onClicked: bar.step(-1) }
                GlyphButton { glyph: "arrow-downward"; label: qsTr("The next one"); onClicked: bar.step(1) }
                GlyphButton { glyph: "close"; label: qsTr("Close"); onClicked: bar.hide() }
            }
        }
        Row {
            visible: bar.replacing
            width: parent.width
            spacing: 6
            TextBox { id: with_; width: parent.width - one.width - all.width - 12; implicitHeight: 34; radius: 10; hint: qsTr("Replace with"); atRight: false; onAccepted: one.clicked() }
            PillButton { id: one; anchors.verticalCenter: parent.verticalCenter; text: qsTr("Replace"); enabled: !!bar.doc?.matches; onClicked: bar.doc.replaceOne(with_.text) }
            PillButton { id: all; anchors.verticalCenter: parent.verticalCenter; text: qsTr("All"); enabled: !!bar.doc?.matches; onClicked: bar.doc.replaceAll(with_.text) }
        }
    }
}
