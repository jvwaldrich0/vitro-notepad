// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// A question with up to three answers.
Sheet {
    id: sheet
    property string text
    property string warning
    property string yes
    property string other
    property bool harmful: false // yes loses something
    property bool otherHarmful: false
    property var done: null
    property var otherwise: null
    cardWidth: 440
    light: true
    glyph: "warning"
    tint: Theme.warning
    first: harmful ? no : end
    // answers: { yes, done, harmful, other, otherwise, otherHarmful }
    function show(title, text, answers, warning) {
        sheet.title = title;
        sheet.text = text;
        sheet.warning = warning ?? "";
        sheet.yes = answers.yes;
        sheet.done = answers.done;
        sheet.harmful = answers.harmful ?? false;
        sheet.other = answers.other ?? "";
        sheet.otherHarmful = answers.otherHarmful ?? false;
        sheet.otherwise = answers.otherwise ?? null;
        open = true;
    }
    component Words: Text {
        visible: text !== ""
        width: parent.width
        wrapMode: Text.Wrap
        lineHeight: 1.12
        textFormat: Text.PlainText
        color: Theme.text
        font.pixelSize: 13
    }
    Words { text: sheet.text }
    Words { text: sheet.warning; color: Theme.warning }
    buttons: [
        PillButton { id: no; text: qsTr("Cancel"); onClicked: sheet.dismiss(); KeyNavigation.right: third.visible ? third : end },
        PillButton { id: third; visible: sheet.other !== ""; danger: sheet.otherHarmful; text: sheet.other; onClicked: { sheet.open = false; sheet.otherwise(); } KeyNavigation.left: no; KeyNavigation.right: end },
        PillButton { id: end; text: sheet.yes; primary: true; danger: sheet.harmful; onClicked: { sheet.open = false; sheet.done(); } KeyNavigation.left: third.visible ? third : no }
    ]
}
