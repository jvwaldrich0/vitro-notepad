// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "colors.h"
#include "document.h"

#include <QCache>
#include <QFont>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QVariantAnimation>

class QMimeData;

// Shows a document and takes the keyboard and the mouse. Only what is seen is laid out, so the size of the text doesn't matter.
// It works in paragraphs: a line of the file, or a part of 8000 letters of a longer one.
class Editor : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(Document *document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(int fontSize MEMBER m_fontSize NOTIFY styleChanged)
    Q_PROPERTY(bool wrap MEMBER m_wrap NOTIFY styleChanged)
    Q_PROPERTY(bool numbers MEMBER m_numbers NOTIFY styleChanged)
    Q_PROPERTY(bool colored MEMBER m_colored NOTIFY styleChanged)
    Q_PROPERTY(int tabSize MEMBER m_tabSize NOTIFY styleChanged)
    Q_PROPERTY(bool spaces MEMBER m_spaces NOTIFY styleChanged) // the Tab key writes spaces
    Q_PROPERTY(bool dark MEMBER m_dark NOTIFY styleChanged)
    Q_PROPERTY(QColor ink MEMBER m_ink NOTIFY styleChanged)
    Q_PROPERTY(QColor accent MEMBER m_accent NOTIFY styleChanged)
    Q_PROPERTY(bool still MEMBER m_still NOTIFY styleChanged) // without animations
    Q_PROPERTY(QRectF cursorBox READ cursorBox NOTIFY cursorBoxChanged)
    Q_PROPERTY(qreal position READ position NOTIFY scrolled) // of the scroll bar, 0 to 1
    Q_PROPERTY(qreal part READ part NOTIFY scrolled) // of the text that is seen
    Q_PROPERTY(qreal sideways READ sideways NOTIFY scrolled)
    Q_PROPERTY(qreal sidePart READ sidePart NOTIFY scrolled)
    Q_PROPERTY(QString languageName READ languageName NOTIFY languageChanged)

public:
    explicit Editor(QQuickItem *parent = nullptr);
    ~Editor() override;

    Document *document() const { return m_doc; }
    void setDocument(Document *document);
    QRectF cursorBox() const { return m_cursorBox; }
    qreal position() const { return m_position; }
    qreal part() const { return m_part; }
    qreal sideways() const;
    qreal sidePart() const;
    QString languageName() const { return m_languageName; }

    Q_INVOKABLE void scrollTo(qreal position);
    Q_INVOKABLE void scrollSideways(qreal position);
    Q_INVOKABLE void scrollBy(qreal dy);
    Q_INVOKABLE void copy();
    Q_INVOKABLE void cut();
    Q_INVOKABLE void paste();
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void remove();
    Q_INVOKABLE QString selectedText(int most) const;
    Q_INVOKABLE QStringList languages() const;

    void paint(QPainter *painter) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    QRectF boxOf(qint64 pos) const; // in the item, empty when it isn't seen
    qint64 positionAt(QPointF point) const;

Q_SIGNALS:
    void documentChanged();
    void styleChanged();
    void cursorBoxChanged();
    void scrolled();
    void languageChanged();
    void menuAsked(QPointF at);
    void typed(); // the caret stays on for a moment
    void refused(); // the text is locked
    void zoomed(int by);

protected:
    void updatePolish() override;
    void geometryChange(const QRectF &now, const QRectF &was) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void timerEvent(QTimerEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;

private:
    struct Part { // a paragraph
        qint64 at = 0, size = 0, line = 0;
        bool first = true, last = true; // of its line
        qint64 end() const { return at + size; }
    };
    struct Laid {
        QTextLayout layout;
        qreal height = 0, width = 0, above = 0;
        QList<std::pair<int, int>> found;
    };
    struct Seen {
        Part part;
        std::shared_ptr<Laid> laid;
        qreal y;
    };

    Part partAt(qint64 pos) const;
    bool next(Part *part) const;
    bool previous(Part *part) const;
    std::shared_ptr<Laid> lay(const Part &part) const;
    void restyle();
    void refresh(bool all = true); // lay out what is seen, all of it again
    void normalize(); // top and topY inside of the text
    void reveal(); // the cursor
    void setLanguage();
    void updateCursorBox();
    void updateBar();
    qreal room() const { return qMax<qreal>(20, width() - m_gutter - 2 * Side); } // for the letters
    qreal weightAt(qint64 pos, qint64 line) const;

    void moveTo(qint64 pos, bool select);
    void vertical(int rows, bool select);
    qint64 letterBy(qint64 pos, int by) const;
    qint64 wordBy(qint64 pos, int by) const;
    void wordAround(qint64 pos, qint64 *start, qint64 *end) const;
    void write(const QString &text, Document::Kind kind);
    void indent(bool back);
    QString selection() const;
    void toPrimary() const;
    void insert(const QMimeData *data);
    void extendTo(qint64 pos);
    qint64 nextLine(qint64 pos) const;

    static constexpr qreal Side = 10, Above = 8, Below = 12;

    QPointer<Document> m_doc;
    int m_fontSize = 14, m_tabSize = 4;
    bool m_wrap = true, m_numbers = true, m_colored = true, m_spaces = false, m_dark = true, m_still = false;
    QColor m_ink = Qt::white, m_accent = Qt::blue;
    QFont m_font;
    qreal m_ascent = 0, m_row = 20, m_letter = 8, m_gutter = 0, m_widest = 0;

    mutable Colors m_colors;
    QString m_languageName;
    mutable QCache<qint64, std::shared_ptr<Laid>> m_laid{400};
    QList<Seen> m_seen;
    QRectF m_cursorBox;
    qreal m_position = 0, m_part = 1;
    qint64 m_end = -1; // the first paragraph seen when the text is scrolled to its end
    qreal m_endY = 0;

    QString m_preedit;
    QList<QTextLayout::FormatRange> m_preeditFormats;
    int m_preeditCursor = 0;

    qreal m_goal = -1; // the column that up and down keep
    enum { Letters, Words, Lines } m_by = Letters;
    qint64 m_from = 0, m_fromEnd = 0; // what the mouse selected first
    bool m_dragging = false, m_reveal = false;
    QPointF m_mouse, m_pressed;
    qint64 m_clicked = 0; // when it was double clicked
    int m_auto = 0, m_coloring = 0; // timers
    QVariantAnimation m_glide;
    qreal m_glided = 0;
};
