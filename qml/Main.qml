// SPDX-License-Identifier: GPL-3.0-or-later
import QtCore
import QtQuick
import QtQuick.Dialogs
import QtQuick.Window

Window {
    id: window
    required property Notepad pad
    readonly property Document doc: pad.document
    readonly property alias editor: editor
    property bool wrap: true
    property bool numbers: true
    property bool colored: true
    property bool spaces: false
    property int tabSize: 4
    property int fontSize: 14
    property var waiting: null // { doc, run }: after this one is saved
    readonly property bool filled: visibility === Window.Maximized || visibility === Window.FullScreen
    readonly property bool full: visibility === Window.FullScreen
    readonly property bool sheetOpen: [ask, lineSheet, preferences, picker].some(s => s.open)
    property int was: Window.Windowed // before it was the full screen

    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"
    title: nameOf(doc) + " — Vitro Notepad"
    visible: true
    width: 960
    height: 680
    minimumWidth: 380
    minimumHeight: 320

    Settings {
        property alias wrap: window.wrap
        property alias numbers: window.numbers
        property alias colored: window.colored
        property alias spaces: window.spaces
        property alias tabSize: window.tabSize
        property alias fontSize: window.fontSize
    }

    function nameOf(doc) { return doc?.title || qsTr("Untitled"); }
    function validExpression(what) { return pad.validExpression(what); }
    function zoom(by) { fontSize = by ? Math.max(8, Math.min(48, fontSize + by)) : 14; }
    function toFull(on) {
        if (on === full)
            return;
        if (on) {
            was = visibility;
            showFullScreen();
        } else {
            was === Window.Maximized ? showMaximized() : showNormal();
        }
    }
    function goToLine() { lineSheet.show(); }

    function save(doc, then) {
        if (!doc || doc.busy)
            return;
        waiting = then ? { doc: doc, run: then } : null;
        if (doc.path)
            doc.save(doc.path);
        else
            saveAs(doc, then);
    }
    function saveAs(doc, then) {
        waiting = then ? { doc: doc, run: then } : null;
        dialog.save(doc);
    }
    function closeTab(index) {
        const doc = pad.data(pad.index(index, 0), Qt.UserRole);
        if (!doc)
            return;
        if (doc.saving) {
            waiting = { doc: doc, run: () => pad.close(pad.find(doc)) };
            return;
        }
        if (!doc.modified) {
            pad.close(index);
            return;
        }
        pad.current = index;
        ask.show(qsTr("Save %1?").arg(nameOf(doc)), qsTr("It has text that isn't saved in a file."), {
            yes: doc.path ? qsTr("Save") : qsTr("Save…"), done: () => save(doc, () => pad.close(pad.find(doc))),
            other: qsTr("Don't save"), otherHarmful: true, otherwise: () => pad.close(pad.find(doc))
        });
    }
    function why(what, system) {
        const all = {
            missing: qsTr("The folder isn't there any more."), notfile: qsTr("This isn't a file that holds text."), unreadable: qsTr("You aren't allowed to read this file."),
            memory: qsTr("The file needs more memory than there is."), remote: qsTr("Only files on this computer can be opened."), kept: qsTr("What was kept of it is damaged. It is still in the folder “damaged” of the unsaved texts."),
            misfit: qsTr("The file doesn't fit this encoding, so it stays as it was."), open: qsTr("This file is open in another tab.")
        };
        return all[what] ?? (system ? qsTr("The system says: %1").arg(system) : qsTr("It didn't work."));
    }
    function failed(doc, what, system, at) {
        waiting = null;
        const name = nameOf(doc), elsewhere = { yes: qsTr("Save elsewhere…"), done: () => saveAs(doc) };
        if (what === "changed")
            ask.show(qsTr("Replace the file?"), qsTr("Another program changed %1 after it was opened here. Nothing was written.").arg(name), { yes: qsTr("Replace"), harmful: true, done: () => doc.save(doc.path, true), other: qsTr("Load theirs"), otherwise: () => doc.reload() });
        else if (what === "letter")
            ask.show(qsTr("%1 doesn't exist in %2").arg(doc.letter(at)).arg(codecName(doc.codec, false)), qsTr("Nothing was written. UTF-8 holds every letter, but a program that expects %1 may show some of them wrong.").arg(codecName(doc.codec, false)), { yes: qsTr("Save in UTF-8"), done: () => { doc.setFormat("UTF-8", false); save(doc); }, other: qsTr("Show it"), otherwise: () => doc.show(at, 1) });
        else if (what === "readonly")
            ask.show(qsTr("%1 can't be written").arg(name), qsTr("The file or its folder is read-only for you. Your text is still here."), elsewhere);
        else if (what === "space")
            ask.show(qsTr("There is no room"), qsTr("The disk is full, so nothing was written. The old file is whole, and your text is still here."), elsewhere);
        else if (what === "partial")
            ask.show(qsTr("The file may be damaged"), qsTr("Writing over %1 stopped in the middle. Your text is still here: save it elsewhere.").arg(name), elsewhere);
        else if (what === "missing" || what === "failed")
            ask.show(qsTr("%1 couldn't be saved").arg(name), why(what, system) + " " + qsTr("Your text is still here."), elsewhere);
        else
            note.show(why(what, system), "error");
    }

    function codecName(codec, bom) {
        const names = { "UTF-16LE": "UTF-16 LE", "UTF-16BE": "UTF-16 BE", "windows-1252": "Windows-1252", "IBM850": "CP850", "IBM437": "CP437", "macintosh": "Mac Roman", "Shift_JIS": "Shift JIS" };
        return codec ? (names[codec] ?? codec.replace(/^windows/, "Windows")) + (bom && codec === "UTF-8" ? " BOM" : "") : "";
    }
    function endingName(ending) { return ending === "mixed" ? qsTr("Mixed") : ending ?? ""; }
    function codecMenu(again, at) { // again: read the file in another one; else it is for saving
        const all = pad.codecs(), items = all.map(c => ({ name: codecName(c, false) }));
        if (again)
            return picker.show(items, all.indexOf(doc.codec), i => doc.reload(all[i]), undefined, qsTr("Read the file again in"));
        items.splice(1, 0, { name: "UTF-8 BOM" });
        all.splice(1, 0, "bom");
        if (doc.path)
            items.push({ name: qsTr("Read the file again in…"), glyph: "restore-page", line: true });
        const now = doc.codec === "UTF-8" && doc.bom ? 1 : all.indexOf(doc.codec);
        picker.show(items, now, i => i === all.length ? Qt.callLater(codecMenu, true) : all[i] === "bom" ? doc.setFormat("UTF-8", true) : doc.setFormat(all[i], all[i].startsWith("UTF-16")), undefined, qsTr("Save in"));
    }
    function endingMenu(at) {
        const all = ["LF", "CRLF", "CR"];
        picker.show([{ name: qsTr("LF, of Linux and macOS") }, { name: qsTr("CRLF, of Windows") }, { name: qsTr("CR, of old Macs") }], all.indexOf(doc.ending), i => doc.setEnding(all[i]), at, qsTr("Line endings"));
    }
    function languageMenu() {
        const all = editor.languages();
        picker.show([{ name: qsTr("By the name of the file") }, { name: qsTr("Plain text") }].concat(all.map((name, i) => ({ name: name, line: i === 0 }))), doc.language === "" ? 0 : doc.language === "-" ? 1 : all.indexOf(doc.language) + 2, i => doc.language = i === 0 ? "" : i === 1 ? "-" : all[i - 2], undefined, qsTr("Language"));
    }
    function recentMenu(at) {
        const all = pad.recent;
        picker.show(all.map(p => ({ name: p.split("/").pop(), symbol: p.split("/").slice(-2, -1)[0] })).concat([{ name: qsTr("Forget these"), glyph: "delete", line: true }]), -1, i => i < all.length ? pad.open("file://" + all[i].split("/").map(encodeURIComponent).join("/")) : pad.forgetRecent(), at, qsTr("Recent files"));
    }
    function tabMenu(index, at) {
        const one = pad.data(pad.index(index, 0), Qt.UserRole), all = [
            { name: qsTr("Close"), symbol: "Ctrl+W", glyph: "close", act: () => closeTab(index) },
            { name: qsTr("Copy the path"), glyph: "content-copy", off: !one.path, act: () => { pad.copyPath(one); note.show(qsTr("Path copied")); } },
            { name: qsTr("Show in the folder"), glyph: "folder-open", off: !one.path, act: () => pad.showFolder(one) }
        ];
        picker.show(all, -1, i => all[i].act(), at);
    }
    function textMenu(at) {
        const none = !doc.selected, all = [
            { name: qsTr("Cut"), symbol: "Ctrl+X", glyph: "remove", off: none || doc.locked, act: () => editor.cut() },
            { name: qsTr("Copy"), symbol: "Ctrl+C", glyph: "content-copy", off: none, act: () => editor.copy() },
            { name: qsTr("Paste"), symbol: "Ctrl+V", glyph: "description", off: doc.locked, act: () => editor.paste() },
            { name: qsTr("Undo"), symbol: "Ctrl+Z", glyph: "undo", line: true, off: !doc.canUndo, act: () => doc.undo() },
            { name: qsTr("Redo"), symbol: "Ctrl+Shift+Z", glyph: "redo", off: !doc.canRedo, act: () => doc.redo() },
            { name: qsTr("Select everything"), symbol: "Ctrl+A", line: true, glyph: "check", act: () => editor.selectAll() }
        ];
        picker.show(all, -1, i => all[i].act(), at);
    }
    function menu(at) {
        const all = [
            { name: qsTr("New tab"), symbol: "Ctrl+N", glyph: "note-add", act: () => pad.add() },
            { name: qsTr("New window"), symbol: "Ctrl+Shift+N", glyph: "open-in-new", act: () => pad.newWindow() },
            { name: qsTr("Open…"), symbol: "Ctrl+O", glyph: "folder-open", act: () => dialog.open() },
            { name: qsTr("Recent files…"), symbol: "Ctrl+R", glyph: "history", off: !pad.recent.length, act: () => Qt.callLater(recentMenu, at) },
            { name: qsTr("Save"), symbol: "Ctrl+S", glyph: "save", line: true, act: () => save(doc) },
            { name: qsTr("Save as…"), symbol: "Ctrl+Shift+S", glyph: "save-as", act: () => saveAs(doc) },
            { name: qsTr("Load the file again"), symbol: "Ctrl+Shift+R", glyph: "restore-page", off: !doc.path, act: () => doc.reload() },
            { name: qsTr("Find"), symbol: "Ctrl+F", glyph: "search", line: true, act: () => find.show(false) },
            { name: qsTr("Find and replace"), symbol: "Ctrl+H", glyph: "find-replace", act: () => find.show(true) },
            { name: qsTr("Go to a line…"), symbol: "Ctrl+I", glyph: "format-list-numbered", act: () => lineSheet.show() },
            { name: qsTr("Language…"), glyph: "code", line: true, act: () => Qt.callLater(languageMenu) },
            { name: qsTr("Line endings…"), glyph: "wrap-text", act: () => Qt.callLater(endingMenu, at) },
            { name: qsTr("Encoding…"), glyph: "translate", act: () => Qt.callLater(codecMenu, false) },
            { name: qsTr("Preferences"), symbol: "Ctrl+,", glyph: "settings", line: true, act: () => preferences.open = true }
        ];
        picker.show(all, -1, i => all[i].act(), at);
    }

    onClosing: close => {
        // nothing is asked: what isn't saved comes back at the next start
        const why = pad.flush();
        if (why && pad.unsaved) {
            close.accepted = false;
            ask.show(qsTr("Close and lose text?"), qsTr("What isn't saved can't be kept for the next time: %1").arg(why), { yes: qsTr("Close"), harmful: true, done: () => Qt.quit() });
        }
    }
    onSheetOpenChanged: if (!sheetOpen) Qt.callLater(() => { if (!sheetOpen) editor.forceActiveFocus(); })
    onDocChanged: editor.forceActiveFocus()
    Component.onCompleted: editor.forceActiveFocus()

    Connections {
        target: window.pad
        function onFailed(doc, what, why, at) { window.failed(doc, what, why, at); }
        function onUnopened(name, what, why) { note.show((name ? name + ": " : "") + (what === "missing" ? qsTr("There is no such file.") : window.why(what, why)), "error"); }
        function onSaved(doc, path) {
            const next = window.waiting;
            window.waiting = null;
            if (next?.doc === doc)
                next.run();
        }
        function onReplaced(count) { note.show(count === 1 ? qsTr("1 replaced") : qsTr("%1 replaced").arg(count.toLocaleString(Qt.locale(), "f", 0)), "check-circle", count ? qsTr("Undo") : "", () => window.doc.undo()); }
        function onCameBack(count) { note.show(count === 1 ? qsTr("Your unsaved text is back") : qsTr("%1 unsaved texts are back").arg(count), "restore-page"); }
        function onNoted() { note.show(qsTr("A new note"), "note-add"); }
    }
    Frame { id: frame; window: window; radius: 12 }
    Loader {
        id: dialog
        property var target: null
        active: false
        sourceComponent: target ? askWhere : askWhich
        function open() { active = false; target = null; active = true; item.open(); }
        function save(doc) { active = false; target = doc; active = true; item.open(); }
        Component { id: askWhich; FileDialog { title: qsTr("Open files"); fileMode: FileDialog.OpenFiles; currentFolder: window.pad.folder(); onAccepted: selectedFiles.forEach(file => window.pad.open(file)) } }
        Component {
            id: askWhere
            FileDialog {
                title: qsTr("Save %1").arg(window.nameOf(dialog.target))
                fileMode: FileDialog.SaveFile
                currentFolder: window.pad.folder()
                Component.onCompleted: selectedFile = window.pad.folder() + "/" + encodeURIComponent(dialog.target.path ? dialog.target.title : window.nameOf(dialog.target).replace(/[\/…]/g, " ").trim() + ".txt")
                onAccepted: window.pad.saveAs(dialog.target, selectedFile)
                onRejected: window.waiting = null
            }
        }
    }

    component Key: Shortcut { enabled: !window.sheetOpen }
    Shortcut { sequences: ["Ctrl+Q"]; onActivated: window.close() }
    Key { sequences: ["Ctrl+N", "Ctrl+T"]; onActivated: window.pad.add() }
    Key { sequence: "Ctrl+Shift+N"; onActivated: window.pad.newWindow() }
    Key { sequences: ["Ctrl+O"]; onActivated: dialog.open() }
    Key { sequence: "Ctrl+R"; onActivated: if (window.pad.recent.length) window.recentMenu() }
    Key { sequence: "Ctrl+S"; onActivated: window.save(window.doc) }
    Key { sequence: "Ctrl+Shift+S"; onActivated: window.saveAs(window.doc) }
    Key { sequence: "Ctrl+Shift+R"; onActivated: window.doc.reload() }
    Key { sequence: "Ctrl+W"; onActivated: window.closeTab(window.pad.current) }
    Key { sequence: "Ctrl+Shift+T"; onActivated: window.pad.reopen() }
    Key { sequences: ["Ctrl+Tab", "Ctrl+PgDown"]; onActivated: window.pad.current = (window.pad.current + 1) % window.pad.count }
    Key { sequences: ["Ctrl+Shift+Tab", "Ctrl+Backtab", "Ctrl+PgUp"]; onActivated: window.pad.current = (window.pad.current + window.pad.count - 1) % window.pad.count }
    Key { sequence: "Ctrl+Shift+PgDown"; onActivated: window.pad.move(window.pad.current, window.pad.current + 1) }
    Key { sequence: "Ctrl+Shift+PgUp"; onActivated: window.pad.move(window.pad.current, window.pad.current - 1) }
    Instantiator { model: 9; Shortcut { required property int index; enabled: !window.sheetOpen && index < window.pad.count; sequence: "Alt+" + (index + 1); onActivated: window.pad.current = index } }
    Key { sequence: "Ctrl+F"; onActivated: find.show(false) }
    Key { sequence: "Ctrl+H"; onActivated: find.show(true) }
    Key { sequences: ["F3", "Ctrl+G"]; onActivated: find.step(1) }
    Key { sequences: ["Shift+F3", "Ctrl+Shift+G"]; onActivated: find.step(-1) }
    Key { sequence: "Ctrl+I"; onActivated: lineSheet.show() }
    Key { sequences: ["Ctrl++", "Ctrl+="]; onActivated: window.zoom(1) }
    Key { sequence: "Ctrl+-"; onActivated: window.zoom(-1) }
    Key { sequence: "Ctrl+0"; onActivated: window.zoom(0) }
    Key { sequence: "Alt+Z"; onActivated: window.wrap = !window.wrap }
    Key { sequence: "Ctrl+,"; onActivated: preferences.open = true }
    Key { sequence: "F11"; onActivated: window.toFull(!window.full) }
    Key { sequence: "F10"; onActivated: window.menu(Qt.point(window.width, 44)) }
    Key { sequence: "Escape"; enabled: !window.sheetOpen && (find.open || window.full); onActivated: find.open ? find.hide() : window.toFull(false) }

    Rectangle {
        anchors.fill: parent
        radius: window.filled ? 0 : 12
        color: Theme.glass(frame.blur)
        border.width: window.filled ? 0 : 1
        border.color: Theme.dark ? Qt.rgba(1, 1, 1, 0.13) : Qt.rgba(0, 0, 0, 0.1)
    }
    MouseArea { // any empty spot moves the window
        anchors.fill: parent
        property point from
        onPressed: mouse => { from = Qt.point(mouse.x, mouse.y); }
        onPositionChanged: mouse => {
            if (pressed && Math.hypot(mouse.x - from.x, mouse.y - from.y) > 5)
                window.startSystemMove();
        }
        onDoubleClicked: mouse => {
            if (mouse.y < 48 && !window.full)
                window.filled ? window.showNormal() : window.showMaximized();
        }
    }

    WindowButtons { x: 18; y: 17.5; window: window; visible: !window.full }
    TabStrip {
        id: tabs
        app: window
        x: window.full ? 12 : 92
        y: 9
        height: 30
        width: Math.min(wanted, window.width - x - tools.width - 24)
    }
    GlyphButton { x: tabs.x + tabs.width + 4; y: 10; glyph: "add"; label: qsTr("New tab"); onClicked: window.pad.add() }
    Row {
        id: tools
        // the button of a new tab is beside the tabs, and has its room here
        anchors { right: parent.right; rightMargin: 12 }
        y: 10
        width: 28 + 28 + 2 + 32
        layoutDirection: Qt.RightToLeft
        spacing: 2
        GlyphButton { id: more; glyph: "more-horiz"; label: qsTr("More"); onClicked: window.menu(mapToItem(null, width - 240, height + 4)) }
        GlyphButton { glyph: "search"; label: qsTr("Find"); active: find.open; onClicked: find.open ? find.hide() : find.show(false) }
    }

    FindBar { id: find; app: window; y: 46; width: window.width }
    NoticeBar { id: notice; app: window; y: find.y + find.height; width: window.width }

    Rectangle {
        id: paper
        x: 8
        y: notice.y + notice.height + 1
        width: window.width - 16
        height: status.y - y
        radius: 10
        color: Theme.paper
        border.color: Theme.line
        Editor {
            id: editor
            anchors { fill: parent; margins: 1 }
            clip: true
            document: window.doc
            wrap: window.wrap
            numbers: window.numbers
            colored: window.colored
            spaces: window.spaces
            tabSize: window.tabSize
            fontSize: window.fontSize
            dark: Theme.dark
            ink: Theme.text
            accent: Theme.accent
            still: Theme.pace === 0
            opacity: window.doc?.busy && slow.on ? 0.4 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.calm } }
            onMenuAsked: at => window.textMenu(editor.mapToItem(null, at.x, at.y))
            onZoomed: by => window.zoom(by)
            onRefused: note.show(qsTr("This isn't plain text, so it is only shown."), "lock", qsTr("Edit anyway"), () => window.doc.unlock())
            onTyped: caret.wake()
            Rectangle { // it stops blinking after a while, so that nothing is drawn while nobody writes
                id: caret
                property int blinks: 0
                readonly property bool there: editor.activeFocus && editor.cursorBox.height > 0 && window.active
                function wake() { blinks = 0; opacity = 1; blink.restart(); }
                x: Math.round(editor.cursorBox.x) - 1
                y: editor.cursorBox.y + 2
                width: 2
                height: editor.cursorBox.height - 4
                radius: 1
                color: Theme.accent
                visible: there
                Timer {
                    id: blink
                    interval: Qt.styleHints.cursorFlashTime / 2
                    repeat: true
                    running: caret.there && interval > 0 && caret.blinks < 20
                    onTriggered: { ++caret.blinks; caret.opacity = caret.opacity || caret.blinks >= 20 ? (caret.blinks >= 20 ? 1 : 0) : 1; }
                }
            }
        }
        Text {
            anchors.centerIn: parent
            visible: window.doc?.busy ?? false
            opacity: slow.on ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.calm } }
            text: qsTr("One moment…")
            color: Theme.dim
            font.pixelSize: 14
            Timer { id: slow; property bool on: false; interval: 250; running: window.doc?.busy ?? false; onTriggered: on = true; onRunningChanged: if (running) on = false }
        }
        Bar { anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 2 } position: editor.position; part: editor.part; onAsked: at => editor.scrollTo(at) }
        Bar { across: true; anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 2; rightMargin: 14 } position: editor.sideways; part: editor.sidePart; onAsked: at => editor.scrollSideways(at) }
    }
    StatusBar { id: status; app: window; y: window.height - height; width: window.width }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: ["text/uri-list"]
        onEntered: drag => { drag.accepted = drag.hasUrls && !window.sheetOpen; }
        onDropped: drop => { for (const url of drop.urls) window.pad.open(url); }
        Rectangle { anchors { fill: parent; margins: 8 } visible: drop.containsDrag; radius: 10; color: Qt.alpha(Theme.accent, 0.16); border { width: 2; color: Theme.accent } }
    }

    Toast { id: note; z: 30; lift: 44 }
    LineSheet { id: lineSheet; app: window }
    PreferencesSheet { id: preferences; app: window }
    AskSheet { id: ask; onDismissed: window.waiting = null }
    Picker { id: picker }

    Repeater { // the edges resize the window
        model: window.filled ? [] : [Qt.TopEdge, Qt.BottomEdge, Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge, Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
        MouseArea {
            required property int modelData
            readonly property bool atLeft: modelData & Qt.LeftEdge
            readonly property bool atRight: modelData & Qt.RightEdge
            readonly property bool atTop: modelData & Qt.TopEdge
            readonly property bool atBottom: modelData & Qt.BottomEdge
            readonly property bool corner: (atLeft || atRight) && (atTop || atBottom)
            readonly property int thick: corner ? 10 : 5
            x: atRight ? window.width - thick : atLeft ? 0 : 10
            y: atBottom ? window.height - thick : atTop ? 0 : 10
            width: atLeft || atRight ? thick : window.width - 20
            height: atTop || atBottom ? thick : window.height - 20
            cursorShape: !corner ? (atLeft || atRight ? Qt.SizeHorCursor : Qt.SizeVerCursor) : atLeft === atTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            onPressed: window.startSystemResize(modelData)
        }
    }
}
