// SPDX-License-Identifier: GPL-3.0-or-later
#include "access.h"
#include "editor.h"

#include <QAccessible>
#include <QAccessibleObject>
#include <QQuickWindow>

namespace
{
class Access : public QAccessibleObject, public QAccessibleTextInterface, public QAccessibleEditableTextInterface
{
public:
    explicit Access(Editor *editor)
        : QAccessibleObject(editor)
    {
    }
    Editor *editor() const { return static_cast<Editor *>(object()); }
    Document *doc() const { return editor()->document(); }

    QAccessibleInterface *parent() const override { return QAccessible::queryAccessibleInterface(editor()->parentItem()); }
    QAccessibleInterface *child(int) const override { return nullptr; }
    int childCount() const override { return 0; }
    int indexOfChild(const QAccessibleInterface *) const override { return -1; }
    QWindow *window() const override { return editor()->window(); }
    QRect rect() const override
    {
        const QRectF r = editor()->mapRectToScene(editor()->boundingRect());
        return window() ? QRect(window()->mapToGlobal(r.topLeft().toPoint()), r.size().toSize()) : QRect();
    }
    QAccessible::Role role() const override { return QAccessible::EditableText; }
    QAccessible::State state() const override
    {
        QAccessible::State state;
        state.focusable = state.multiLine = state.selectableText = true;
        state.focused = editor()->hasActiveFocus();
        state.editable = doc() && !doc()->locked();
        state.readOnly = !state.editable;
        return state;
    }
    QString text(QAccessible::Text what) const override
    {
        if (what == QAccessible::Name && doc())
            return doc()->title();
        return what == QAccessible::Value && doc() ? doc()->text().mid(0, 100'000) : QString();
    }
    void *interface_cast(QAccessible::InterfaceType type) override
    {
        if (type == QAccessible::TextInterface)
            return static_cast<QAccessibleTextInterface *>(this);
        if (type == QAccessible::EditableTextInterface)
            return static_cast<QAccessibleEditableTextInterface *>(this);
        return nullptr;
    }

    // shortcut: the interface counts in int, so what is after 2,147,483,647 letters can't be reached
    void selection(int, int *start, int *end) const override
    {
        *start = doc() ? int(doc()->selectionStart()) : 0;
        *end = doc() ? int(doc()->selectionEnd()) : 0;
    }
    int selectionCount() const override { return doc() && doc()->selected() ? 1 : 0; }
    void addSelection(int start, int end) override { setSelection(0, start, end); }
    void removeSelection(int) override
    {
        if (doc())
            doc()->setCursor(doc()->cursor());
    }
    void setSelection(int, int start, int end) override
    {
        if (doc())
            doc()->show(start, end - start);
    }
    int cursorPosition() const override { return doc() ? int(doc()->cursor()) : 0; }
    void setCursorPosition(int position) override
    {
        if (doc())
            doc()->show(position);
    }
    QString text(int start, int end) const override { return doc() ? doc()->text().mid(start, qMax(0, end - start)) : QString(); }
    int characterCount() const override { return doc() ? int(doc()->text().size()) : 0; }
    QRect characterRect(int offset) const override
    {
        const QRectF r = editor()->mapRectToScene(editor()->boxOf(offset));
        return window() && !r.isEmpty() ? QRect(window()->mapToGlobal(r.topLeft().toPoint()), r.size().toSize()) : QRect();
    }
    int offsetAtPoint(const QPoint &point) const override { return window() ? int(editor()->positionAt(editor()->mapFromScene(window()->mapFromGlobal(point)))) : 0; }
    void scrollToSubstring(int start, int) override { setCursorPosition(start); }
    QString attributes(int offset, int *start, int *end) const override
    {
        *start = offset;
        *end = characterCount();
        return {};
    }
    void deleteText(int start, int end) override { replaceText(start, end, {}); }
    void insertText(int offset, const QString &text) override { replaceText(offset, offset, text); }
    void replaceText(int start, int end, const QString &text) override
    {
        if (doc())
            doc()->edit(start, end - start, text);
    }
};

QAccessibleInterface *make(const QString &, QObject *object)
{
    auto *editor = qobject_cast<Editor *>(object);
    if (!editor)
        return nullptr;
    // tell a reader that is running of what happens; once for each editor, as the interface is made once
    const auto follow = [editor](QObject *context) {
        Document *doc = editor->document();
        if (!doc)
            return;
        QObject::connect(doc, &Document::cursorChanged, context, [editor] {
            QAccessibleTextCursorEvent event(editor, int(editor->document() ? editor->document()->cursor() : 0));
            QAccessible::updateAccessibility(&event);
        });
        QObject::connect(doc, &Document::edited, context, [editor](qint64 at, qint64 out, qint64 in) {
            if (!editor->document() || out > 100'000 || in > 100'000)
                return;
            if (in) {
                QAccessibleTextInsertEvent event(editor, int(at), editor->document()->text().mid(at, in));
                QAccessible::updateAccessibility(&event);
            } else {
                QAccessibleTextRemoveEvent event(editor, int(at), QString(out, u' '));
                QAccessible::updateAccessibility(&event);
            }
        });
    };
    auto *context = new QObject(editor);
    follow(context);
    QObject::connect(editor, &Editor::documentChanged, editor, [editor, follow, context]() mutable {
        delete context;
        context = new QObject(editor);
        follow(context);
    });
    return new Access(editor);
}
}

void installAccess()
{
    QAccessible::installFactory(make);
}
