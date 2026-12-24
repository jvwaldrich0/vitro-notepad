// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor.h"

#include <KSyntaxHighlighting/Repository>
#include <QClipboard>
#include <QCursor>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QMimeData>
#include <QPainter>
#include <QStyleHints>
#include <cmath>
#include <cstring>

using namespace Qt::StringLiterals;

static constexpr qint64 Most = 8000; // letters laid out as one
static constexpr qint64 MostColored = 8'000'000;

// What is drawn: as long as the text, with a sign for what has no shape of its own.
static QString shown(QString s)
{
    for (qsizetype i = 0; i < s.size(); ++i) {
        const char16_t c = s.at(i).unicode();
        if (c >= 0x20 && c < 0x7F)
            continue;
        if (c < 0x20 && c != u'\t')
            s[i] = QChar(0x2400 + c);
        else if (c == 0x7F)
            s[i] = QChar(0x2421);
        else if (c == 0x2028 || c == 0x2029)
            s[i] = QChar(0x2424);
        else if (QChar(c).isHighSurrogate() && i + 1 < s.size() && s.at(i + 1).isLowSurrogate())
            ++i;
        else if (QChar(c).isSurrogate())
            s[i] = QChar::ReplacementCharacter;
    }
    return s;
}

static int kindOf(QChar c)
{
    return c.isSpace() ? 0 : c.isLetterOrNumber() || c.isMark() || c == u'_' || c.isSurrogate() ? 1 : 2;
}

Editor::Editor(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setFlag(ItemAcceptsInputMethod);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
    setCursor(Qt::IBeamCursor);
    setActiveFocusOnTab(true);
    connect(this, &Editor::styleChanged, this, &Editor::restyle);
    m_glide.setDuration(140);
    m_glide.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_glide, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        const qreal now = value.toReal();
        scrollBy(now - std::exchange(m_glided, now));
    });
    restyle();
}

Editor::~Editor() = default;

// ---- the text in paragraphs

Editor::Part Editor::partAt(qint64 pos) const
{
    const Text &text = m_doc->text();
    Part part;
    part.line = text.lineOf(pos);
    const qint64 start = text.lineStart(part.line), size = text.lineEnd(part.line) - start;
    if (size <= Most) {
        part.at = start;
        part.size = size;
        return part;
    }
    const auto border = [&](qint64 k) { // not between the halves of a letter
        const qint64 at = k * Most;
        return at >= size ? size : at && text.at(start + at).isLowSurrogate() && text.at(start + at - 1).isHighSurrogate() ? at - 1 : at;
    };
    const qint64 last = (size - 1) / Most;
    qint64 k = qBound<qint64>(0, (pos - start) / Most, last);
    if (k < last && pos - start >= border(k + 1))
        ++k;
    part.at = start + border(k);
    part.size = start + border(k + 1) - part.at;
    part.first = !k;
    part.last = k == last;
    return part;
}

qint64 Editor::nextLine(qint64 pos) const
{
    qint64 end, next;
    m_doc->text().scan(pos, &end, &next);
    return next;
}

bool Editor::next(Part *part) const
{
    if (!part->last) {
        *part = partAt(part->end());
        return true;
    }
    if (part->line + 1 >= m_doc->text().lines())
        return false;
    *part = partAt(nextLine(part->end()));
    return true;
}

bool Editor::previous(Part *part) const
{
    if (!part->first)
        *part = partAt(part->at - 1);
    else if (part->line > 0)
        *part = partAt(m_doc->text().lineEnd(part->line - 1));
    else
        return false;
    return true;
}

std::shared_ptr<Editor::Laid> Editor::lay(const Part &part) const
{
    if (const auto *known = m_laid.object(part.at))
        return *known;
    auto laid = std::make_shared<Laid>();
    const QString s = m_doc->text().mid(part.at, part.size);
    laid->layout.setText(shown(s));
    laid->layout.setFont(m_font);
    QTextOption option(Qt::AlignLeft | Qt::AlignAbsolute);
    option.setWrapMode(m_wrap || !(part.first && part.last) ? QTextOption::WrapAtWordBoundaryOrAnywhere : QTextOption::NoWrap);
    option.setTabStopDistance(m_letter * m_tabSize);
    laid->layout.setTextOption(option);
    const qint64 cursor = m_doc->cursor() - part.at;
    if (!m_preedit.isEmpty() && cursor >= 0 && (cursor < part.size || (cursor == part.size && part.last))) {
        laid->layout.setPreeditArea(cursor, m_preedit);
        QList<QTextLayout::FormatRange> formats = m_preeditFormats;
        for (auto &format : formats)
            format.start += cursor;
        laid->layout.setFormats(formats);
    } else if (part.first && part.last) {
        laid->layout.setFormats(m_colors.line(s, part.line));
    }
    if (m_doc->search().valid())
        m_doc->search().in(s, 0, [&](qint64 at, qint64 size, const QRegularExpressionMatch *) {
            laid->found.append({int(at), int(size)});
            return laid->found.size() < 2000;
        });
    laid->above = part.at == 0 ? Above : 0;
    qreal y = laid->above;
    laid->layout.beginLayout();
    for (QTextLine line = laid->layout.createLine(); line.isValid(); line = laid->layout.createLine()) {
        line.setLineWidth(option.wrapMode() == QTextOption::NoWrap ? 1e7 : room());
        const qreal row = qMax(m_row, std::ceil(line.height()));
        line.setPosition(QPointF(0, y + std::round((row - line.height()) / 2)));
        y += row;
        laid->width = qMax(laid->width, line.naturalTextWidth());
    }
    laid->layout.endLayout();
    laid->height = y + (part.end() == m_doc->text().size() ? Below : 0);
    m_laid.insert(part.at, new std::shared_ptr<Laid>(laid), 1 + part.size / 50);
    return laid;
}

// Row i of a paragraph, all of its height.
static QRectF rowOf(const QTextLayout &layout, int i, qreal row)
{
    const QTextLine line = layout.lineAt(i);
    const qreal h = qMax(row, std::ceil(line.height()));
    return {0, line.y() - std::round((h - line.height()) / 2), line.naturalTextWidth(), h};
}

// ---- what is seen

void Editor::setDocument(Document *document)
{
    if (document == m_doc)
        return;
    if (m_doc)
        m_doc->disconnect(this);
    m_glide.stop();
    m_doc = document;
    m_goal = -1;
    m_widest = 0;
    m_preedit.clear();
    m_dragging = false;
    if (document) {
        connect(document, &Document::edited, this, [this](qint64 at, qint64 out, qint64 in) {
            if (at + out <= m_doc->top && m_doc->top)
                m_doc->top += in - out;
            else if (at < m_doc->top)
                m_doc->top = at;
            m_colors.reset(m_doc->text().lineOf(at));
            m_goal = -1;
            refresh();
        });
        connect(document, &Document::cursorChanged, this, [this] {
            updateInputMethod(Qt::ImCursorRectangle | Qt::ImCursorPosition | Qt::ImAnchorPosition | Qt::ImSurroundingText | Qt::ImCurrentSelection);
            refresh(false);
        });
        connect(document, &Document::moved, this, [this] {
            m_reveal = true;
            refresh(false);
            Q_EMIT typed();
        });
        connect(document, &Document::searchChanged, this, [this] { refresh(); });
        connect(document, &Document::languageChanged, this, &Editor::setLanguage);
        connect(document, &Document::loaded, this, &Editor::setLanguage);
    }
    setLanguage();
    refresh();
    Q_EMIT documentChanged();
}

void Editor::setLanguage()
{
    KSyntaxHighlighting::Definition language;
    if (m_doc && m_colored && m_doc->size() <= MostColored)
        language = Colors::languageOf(m_doc->path(), m_doc->language(), m_doc->text());
    const QString name = language.isValid() && language.name() != "None"_L1 ? language.translatedName() : QString();
    if (!name.isEmpty())
        m_colors.setDark(m_dark);
    if (!name.isEmpty() || m_colors.on())
        m_colors.setLanguage(name.isEmpty() ? KSyntaxHighlighting::Definition() : language);
    if (name != m_languageName) {
        m_languageName = name;
        Q_EMIT languageChanged();
    }
    refresh();
}

QStringList Editor::languages() const
{
    QStringList names;
    for (const auto &definition : Colors::repository().definitions())
        if (!definition.isHidden() && definition.name() != "None"_L1)
            names << definition.name();
    names.sort(Qt::CaseInsensitive);
    return names;
}

void Editor::restyle()
{
    m_font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_font.setPixelSize(m_fontSize);
    const QFontMetricsF metrics(m_font);
    m_row = std::ceil(metrics.height() * 1.22);
    m_letter = metrics.horizontalAdvance(u' ');
    m_widest = 0;
    m_reveal = m_reveal || (m_doc && !m_cursorBox.isEmpty());
    setLanguage(); // on, off, dark or light
}

void Editor::refresh(bool all)
{
    if (all) {
        m_laid.clear();
        m_end = -1;
    }
    polish();
    update();
}

void Editor::geometryChange(const QRectF &now, const QRectF &was)
{
    QQuickPaintedItem::geometryChange(now, was);
    if (now.width() != was.width() && m_wrap)
        refresh();
    else if (now.size() != was.size()) {
        m_end = -1;
        refresh(false);
    }
}

void Editor::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickPaintedItem::itemChange(change, data);
    if (change == ItemDevicePixelRatioHasChanged)
        refresh();
}

void Editor::normalize()
{
    Part part = partAt(qBound<qint64>(0, m_doc->top, m_doc->text().size()));
    qreal y = m_doc->topY;
    if (part.at != m_doc->top && m_doc->top > 0)
        y = 0;
    while (y < 0 && previous(&part))
        y += lay(part)->height;
    for (qreal h; y > 0 && y >= (h = lay(part)->height) && next(&part);)
        y -= h;
    y = qMax<qreal>(0, y);
    if (m_end < 0) { // the last screen
        Part last = partAt(m_doc->text().size());
        qreal left = height() - lay(last)->height;
        while (left > 0 && previous(&last))
            left -= lay(last)->height;
        m_end = last.at;
        m_endY = qMax<qreal>(0, -left);
    }
    if (part.at > m_end || (part.at == m_end && y > m_endY)) {
        part.at = m_end;
        y = m_endY;
    }
    m_doc->top = part.at;
    m_doc->topY = y;
}

void Editor::reveal()
{
    const Part part = partAt(m_doc->cursor());
    const auto laid = lay(part);
    const QTextLine line = laid->layout.lineForTextPosition(int(m_doc->cursor() - part.at));
    const QRectF row = rowOf(laid->layout, line.isValid() ? line.lineNumber() : 0, m_row);
    const qreal margin = qMin(m_row, qMax<qreal>(0, (height() - 2 * m_row) / 2));
    // where it is now, if that isn't far
    std::optional<qreal> y;
    Part near = partAt(m_doc->top);
    if (part.at >= near.at) {
        for (qreal at = -m_doc->topY; at < 2 * height(); at += lay(near)->height, next(&near)) {
            if (near.at == part.at) {
                y = at;
                break;
            }
            if (near.at > part.at || near.end() == m_doc->text().size())
                break;
        }
    } else {
        for (qreal at = -m_doc->topY; at > -height() && previous(&near);) {
            at -= lay(near)->height;
            if (near.at == part.at) {
                y = at;
                break;
            }
        }
    }
    if (!y) {
        m_doc->top = part.at;
        m_doc->topY = row.top() - std::round(height() / 3);
    } else if (*y + row.top() < margin) {
        m_doc->topY -= margin - *y - row.top();
    } else if (*y + row.bottom() > height() - margin) {
        m_doc->topY += *y + row.bottom() - height() + margin;
    }
    normalize();
    if (!m_wrap && line.isValid()) {
        const qreal x = line.cursorToX(int(m_doc->cursor() - part.at));
        if (x < m_doc->left + 20)
            m_doc->left = qMax<qreal>(0, x - 60);
        else if (x > m_doc->left + room() - 20)
            m_doc->left = x - room() + 60;
    }
}

void Editor::updatePolish()
{
    if (!m_doc || width() <= 0 || height() <= 0)
        return;
    const qreal gutter = m_numbers ? std::ceil(m_letter * qMax<int>(3, QString::number(m_doc->text().lines()).size()) + 22) : 6;
    if (gutter != m_gutter) {
        m_gutter = gutter;
        m_laid.clear();
        m_end = -1;
    }
    normalize();
    if (std::exchange(m_reveal, false))
        reveal();
    if (m_colors.on()) { // up to the last line that can be in sight
        const qsizetype known = m_colors.known();
        const bool there = m_colors.reach(m_doc->text(), partAt(m_doc->top).line + qint64(height() / m_row) + 2, 6);
        if (!there && !m_coloring)
            m_coloring = startTimer(1);
        else if (there && m_coloring)
            killTimer(std::exchange(m_coloring, 0));
        if (there && m_colors.known() != known)
            m_laid.clear(); // now with their colors
    }
    m_seen.clear();
    Part part = partAt(m_doc->top);
    for (qreal y = -m_doc->topY; y < height();) {
        const auto laid = lay(part);
        m_seen.append({part, laid, y});
        m_widest = qMax(m_widest, laid->width);
        y += laid->height;
        if (!next(&part))
            break;
    }
    m_doc->left = m_wrap ? 0 : qBound<qreal>(0, m_doc->left, qMax<qreal>(0, m_widest + 60 - room()));
    updateCursorBox();
    updateBar();
}

qreal Editor::weightAt(qint64 pos, qint64 line) const // about how many rows are before it
{
    return line + pos / (m_wrap ? qMax<qreal>(10, room() / m_letter) : qreal(Most));
}

void Editor::updateBar()
{
    const Text &text = m_doc->text();
    const auto place = [&](qint64 at, qreal y) {
        Part part = partAt(at);
        const qreal here = weightAt(at, part.line), h = lay(part)->height;
        return here + (next(&part) ? weightAt(part.at, part.line) - here : 1) * y / h;
    };
    const qreal end = place(m_end, m_endY);
    m_part = end <= 0 ? 1 : qMin(0.98, height() / m_row / (weightAt(text.size(), text.lines()) + 1));
    m_position = end <= 0 ? 0 : qBound(0.0, place(m_doc->top, m_doc->topY) / end, 1.0);
    Q_EMIT scrolled();
}

void Editor::scrollTo(qreal position)
{
    if (!m_doc || m_end < 0)
        return;
    m_glide.stop();
    const Text &text = m_doc->text();
    Part part = partAt(m_end);
    const qreal end = weightAt(m_end, part.line);
    if (position >= 1) {
        m_doc->top = m_end;
        m_doc->topY = m_endY;
    } else {
        const qreal wanted = qMax(0.0, position) * (end + (part.at == m_end ? m_endY / m_row : 0));
        qint64 low = 0, high = m_end;
        while (low < high) {
            const qint64 middle = low + (high - low + 1) / 2;
            if (weightAt(middle, text.lineOf(middle)) <= wanted)
                low = middle;
            else
                high = middle - 1;
        }
        part = partAt(low);
        const qreal here = weightAt(part.at, part.line);
        Part after = part;
        const qreal there = next(&after) ? weightAt(after.at, after.line) : here + 1;
        m_doc->top = part.at;
        m_doc->topY = qBound(0.0, (wanted - here) / qMax(0.001, there - here), 0.999) * lay(part)->height;
    }
    refresh(false);
}

void Editor::scrollBy(qreal dy)
{
    if (!m_doc)
        return;
    m_doc->topY += dy;
    normalize();
    refresh(false);
}

qreal Editor::sidePart() const
{
    return m_wrap || !m_doc || m_widest + 60 <= room() ? 1 : room() / (m_widest + 60);
}

qreal Editor::sideways() const
{
    return sidePart() >= 1 ? 0 : m_doc->left / qMax<qreal>(1, m_widest + 60 - room());
}

void Editor::scrollSideways(qreal position)
{
    if (!m_doc || sidePart() >= 1)
        return;
    m_doc->left = qBound(0.0, position, 1.0) * (m_widest + 60 - room());
    refresh(false);
}

QRectF Editor::boxOf(qint64 pos) const
{
    for (const Seen &seen : m_seen) {
        if (pos < seen.part.at || pos > seen.part.end() || (pos == seen.part.end() && !seen.part.last))
            continue;
        int at = int(pos - seen.part.at);
        if (pos == m_doc->cursor() && !m_preedit.isEmpty())
            at += m_preeditCursor;
        const QTextLine line = seen.laid->layout.lineForTextPosition(at);
        if (!line.isValid())
            return {};
        const QRectF row = rowOf(seen.laid->layout, line.lineNumber(), m_row);
        return {m_gutter + Side - m_doc->left + line.cursorToX(at), seen.y + row.top(), 2, row.height()};
    }
    return {};
}

void Editor::updateCursorBox()
{
    QRectF box = boxOf(m_doc->cursor());
    if (box.left() < m_gutter + Side - 2 || box.bottom() < 0 || box.top() > height())
        box = {};
    if (box == m_cursorBox)
        return;
    m_cursorBox = box;
    Q_EMIT cursorBoxChanged();
}

qint64 Editor::positionAt(QPointF point) const
{
    if (!m_doc || m_seen.isEmpty())
        return 0;
    const Seen *seen = &m_seen.first();
    for (const Seen &other : m_seen)
        if (other.y <= point.y())
            seen = &other;
    const QTextLayout &layout = seen->laid->layout;
    int row = 0;
    while (row + 1 < layout.lineCount() && seen->y + rowOf(layout, row, m_row).bottom() <= point.y())
        ++row;
    const QTextLine line = layout.lineAt(row);
    int at = line.xToCursor(point.x() - m_gutter - Side + m_doc->left);
    if (row + 1 < layout.lineCount() && at >= line.textStart() + line.textLength())
        at = layout.previousCursorPosition(line.textStart() + line.textLength()); // its end is the start of the row below
    return seen->part.at + qMin<qint64>(at, seen->part.size);
}

void Editor::paint(QPainter *painter)
{
    if (!m_doc)
        return;
    const auto tint = [](QColor color, qreal alpha) {
        color.setAlphaF(alpha);
        return color;
    };
    const qint64 from = m_doc->selectionStart(), to = m_doc->selectionEnd(), cursorLine = m_doc->text().lineOf(m_doc->cursor());
    const qreal x0 = m_gutter + Side - m_doc->left;
    painter->setPen(Qt::NoPen);
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setFont(m_font);
    for (const Seen &seen : std::as_const(m_seen)) {
        const QTextLayout &layout = seen.laid->layout;
        const bool here = seen.part.line == cursorLine;
        const auto mark = [&](qint64 a, qint64 b, const QColor &color, qreal radius) { // shortcut: one box for each row, not exact where the direction of writing changes
            for (int i = 0; i < layout.lineCount(); ++i) {
                const QTextLine line = layout.lineAt(i);
                const qint64 start = qMax<qint64>(a, line.textStart()), end = qMin<qint64>(b, line.textStart() + line.textLength());
                const bool tail = b > line.textStart() + line.textLength() && a <= line.textStart() + line.textLength() && i + 1 == layout.lineCount() && seen.part.last;
                if (start >= end && !tail)
                    continue;
                const QRectF row = rowOf(layout, i, m_row);
                const qreal x1 = line.cursorToX(int(qMin<qint64>(start, line.textStart() + line.textLength()))), x2 = start < end ? line.cursorToX(int(end)) : x1;
                const QRectF box(x0 + qMin(x1, x2), seen.y + row.top(), std::abs(x2 - x1) + (tail ? m_letter / 2 : 0), row.height());
                painter->setBrush(color);
                radius > 0 ? painter->drawRoundedRect(box.adjusted(-1, 1, 1, -1), radius, radius) : painter->drawRect(box);
            }
        };
        if (here && from == to && hasActiveFocus()) {
            painter->setBrush(tint(m_ink, 0.05));
            const qreal top = seen.y + seen.laid->above, bottom = rowOf(layout, layout.lineCount() - 1, m_row).bottom() + seen.y;
            painter->drawRoundedRect(QRectF(4, top, width() - 8, bottom - top), 6, 6);
        }
        painter->save();
        painter->setClipRect(QRectF(m_gutter + 2, 0, width() - m_gutter - 2, height()));
        if (from < to && to > seen.part.at && from <= seen.part.end()) {
            painter->setRenderHint(QPainter::Antialiasing, false);
            mark(from - seen.part.at, to - seen.part.at, tint(m_accent, 0.36), 0);
            painter->setRenderHint(QPainter::Antialiasing);
        }
        for (const auto &[at, size] : std::as_const(seen.laid->found))
            mark(at, at + size, m_dark ? QColor(255, 196, 60, 82) : QColor(255, 190, 0, 110), 3);
        painter->setPen(m_ink);
        layout.draw(painter, QPointF(x0, seen.y));
        painter->restore();
        if (m_numbers && seen.part.first) {
            const QRectF row = rowOf(layout, 0, m_row);
            painter->setPen(tint(m_ink, here ? 0.8 : 0.32));
            painter->drawText(QRectF(0, seen.y + row.top(), m_gutter - 10, row.height()), Qt::AlignRight | Qt::AlignVCenter, QString::number(seen.part.line + 1));
        }
        painter->setPen(Qt::NoPen);
    }
}

// ---- moving

qint64 Editor::letterBy(qint64 pos, int by) const
{
    const Part part = partAt(pos);
    const int at = int(pos - part.at);
    if (by > 0) {
        if (pos == part.end())
            return part.last ? nextLine(pos) : pos + 1;
        return part.at + lay(part)->layout.nextCursorPosition(at);
    }
    if (at > 0)
        return part.at + lay(part)->layout.previousCursorPosition(at);
    Part before = part;
    if (!previous(&before))
        return pos;
    return part.first ? before.end() : before.at + lay(before)->layout.previousCursorPosition(int(before.size));
}

qint64 Editor::wordBy(qint64 pos, int by) const
{
    const Part part = partAt(pos);
    const int at = int(pos - part.at);
    if ((by > 0 && pos == part.end()) || (by < 0 && !at))
        return letterBy(pos, by);
    const QTextLayout &layout = lay(part)->layout;
    return part.at + (by > 0 ? layout.nextCursorPosition(at, QTextLayout::SkipWords) : layout.previousCursorPosition(at, QTextLayout::SkipWords));
}

void Editor::wordAround(qint64 pos, qint64 *start, qint64 *end) const
{
    const Part part = partAt(pos);
    const QString s = m_doc->text().mid(part.at, part.size);
    qsizetype a = qMin<qsizetype>(pos - part.at, s.size()), b = a;
    if (!s.isEmpty()) {
        const int kind = kindOf(s[qMin(a, s.size() - 1)]);
        while (a > 0 && kindOf(s[a - 1]) == kind)
            --a;
        while (b < s.size() && kindOf(s[b]) == kind)
            ++b;
    }
    *start = part.at + a;
    *end = part.at + b;
}

void Editor::moveTo(qint64 pos, bool select)
{
    m_goal = -1;
    m_doc->breakTyping();
    m_doc->setCursor(pos, select);
    Q_EMIT m_doc->moved();
}

void Editor::vertical(int rows, bool select)
{
    Part part = partAt(m_doc->cursor());
    auto laid = lay(part);
    const QTextLine line = laid->layout.lineForTextPosition(int(m_doc->cursor() - part.at));
    int row = line.isValid() ? line.lineNumber() : 0;
    const qreal goal = m_goal >= 0 ? m_goal : line.isValid() ? line.cursorToX(int(m_doc->cursor() - part.at)) : 0;
    qint64 pos = -1;
    for (int left = std::abs(rows); left > 0; --left) {
        if (rows > 0 ? row + 1 < laid->layout.lineCount() : row > 0) {
            row += rows > 0 ? 1 : -1;
        } else if (rows > 0 ? next(&part) : previous(&part)) {
            laid = lay(part);
            row = rows > 0 ? 0 : laid->layout.lineCount() - 1;
        } else {
            pos = rows > 0 ? m_doc->text().size() : 0;
            break;
        }
    }
    if (pos < 0) {
        const QTextLine to = laid->layout.lineAt(row);
        int at = to.xToCursor(goal);
        if (row + 1 < laid->layout.lineCount() && at >= to.textStart() + to.textLength())
            at = laid->layout.previousCursorPosition(to.textStart() + to.textLength());
        pos = part.at + at;
    }
    moveTo(pos, select);
    m_goal = goal;
}

// ---- writing

void Editor::write(const QString &text, Document::Kind kind)
{
    if (m_doc->locked()) {
        Q_EMIT refused();
        return;
    }
    const qint64 from = m_doc->selectionStart(), size = m_doc->selectionEnd() - from;
    m_doc->edit(from, size, text, size ? Document::Other : kind);
}

void Editor::remove()
{
    if (m_doc && m_doc->selected())
        write({}, Document::Other);
}

void Editor::indent(bool back)
{
    if (m_doc->locked()) {
        Q_EMIT refused();
        return;
    }
    const Text &text = m_doc->text();
    const qint64 cursor = m_doc->cursor(), from = m_doc->selectionStart(), to = m_doc->selectionEnd();
    const qint64 first = text.lineOf(from), start = text.lineStart(first);
    qint64 last = text.lineOf(to);
    if (last > first && text.lineStart(last) == to) // nothing of it is selected
        --last;
    const qint64 end = text.lineEnd(last);
    const QString one = m_spaces ? QString(m_tabSize, u' ') : u"\t"_s;
    QString out;
    qint64 change = 0; // in the first line
    for (qint64 pos = start; pos <= end;) {
        qint64 stop, after;
        text.scan(pos, &stop, &after);
        QString line = text.mid(pos, after - pos);
        const qsizetype was = line.size();
        if (!back) {
            if (stop > pos)
                line.prepend(one);
        } else if (line.startsWith(u'\t')) {
            line.remove(0, 1);
        } else {
            int n = 0;
            while (n < m_tabSize && n < stop - pos && line[n] == u' ')
                ++n;
            line.remove(0, n);
        }
        if (pos == start)
            change = line.size() - was;
        if (stop >= end)
            line.chop(after - stop);
        out += line;
        if (after == stop || stop >= end)
            break;
        pos = after;
    }
    if (out.size() == end - start && !change)
        return;
    m_doc->edit(start, end - start, out);
    if (from == to)
        m_doc->setCursor(qMax(start, cursor + change));
    else
        m_doc->setSelection(start, start + out.size());
}

QString Editor::selection() const
{
    return m_doc ? m_doc->text().mid(m_doc->selectionStart(), m_doc->selectionEnd() - m_doc->selectionStart()) : QString();
}

QString Editor::selectedText(int most) const // one line of it
{
    if (!m_doc || !m_doc->selected() || m_doc->selected() > most)
        return {};
    const QString s = selection();
    return s.contains(u'\n') || s.contains(u'\r') ? QString() : s;
}

static constexpr auto Raw = "application/x-vitro-notepad-utf16"_L1;

// Bytes that aren't valid would be lost in the usual kind of text, so they go along in one of our own.
static QMimeData *wrapped(const QString &s)
{
    auto *data = new QMimeData;
    data->setText(s);
    if (!s.isValidUtf16())
        data->setData(Raw, QByteArray(reinterpret_cast<const char *>(s.utf16()), s.size() * 2));
    return data;
}

void Editor::copy()
{
    if (m_doc && m_doc->selected())
        QGuiApplication::clipboard()->setMimeData(wrapped(selection()));
}

void Editor::cut()
{
    if (!m_doc || !m_doc->selected())
        return;
    if (!m_doc->locked())
        copy();
    write({}, Document::Other);
}

void Editor::toPrimary() const
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    if (clipboard->supportsSelection() && m_doc->selected() && m_doc->selected() < 1'000'000)
        clipboard->setMimeData(wrapped(selection()), QClipboard::Selection);
}

void Editor::insert(const QMimeData *data)
{
    if (!data || !data->hasText())
        return;
    const QByteArray raw = data->data(Raw);
    QString s = raw.isEmpty() ? data->text() : QString(raw.size() / 2, Qt::Uninitialized), out;
    if (!raw.isEmpty())
        std::memcpy(s.data(), raw.constData(), s.size() * 2);
    out.reserve(s.size());
    for (qsizetype i = 0; i < s.size(); ++i) {
        if (s[i] == u'\r' || s[i] == u'\n') { // with the line endings of this file
            i += s[i] == u'\r' && i + 1 < s.size() && s[i + 1] == u'\n';
            out += m_doc->newline();
        } else if (s[i].isHighSurrogate() && i + 1 < s.size() && s[i + 1].isLowSurrogate()) {
            out += s[i];
            out += s[++i];
        } else {
            out += s[i].isSurrogate() && raw.isEmpty() ? QChar(QChar::ReplacementCharacter) : s[i];
        }
    }
    write(out, Document::Other);
}

void Editor::paste()
{
    if (m_doc)
        insert(QGuiApplication::clipboard()->mimeData());
}

void Editor::selectAll()
{
    if (!m_doc)
        return;
    m_doc->setSelection(0, m_doc->text().size());
    toPrimary();
}

void Editor::keyPressEvent(QKeyEvent *event)
{
    if (!m_doc || m_doc->busy()) {
        event->ignore();
        return;
    }
    const qint64 cursor = m_doc->cursor();
    const Text &text = m_doc->text();
    const auto lineHome = [&] { // the first letter, then the first column
        const qint64 start = text.lineStart(text.lineOf(cursor));
        qint64 pos = start;
        const QString s = text.mid(start, 1000);
        for (const QChar c : s) {
            if (c != u' ' && c != u'\t')
                break;
            ++pos;
        }
        return cursor == pos ? start : pos;
    };
    const auto lineEnd = [&] { return text.lineEnd(text.lineOf(cursor)); };
    const int page = qMax(1, int(height() / m_row) - 2);
    const bool selected = m_doc->selected();
    using K = QKeySequence;
    const struct {
        K::StandardKey plain, select;
        std::function<void(bool)> run;
    } moves[] = {
        {K::MoveToNextChar, K::SelectNextChar, [&](bool s) { moveTo(selected && !s ? m_doc->selectionEnd() : letterBy(cursor, 1), s); }},
        {K::MoveToPreviousChar, K::SelectPreviousChar, [&](bool s) { moveTo(selected && !s ? m_doc->selectionStart() : letterBy(cursor, -1), s); }},
        {K::MoveToNextWord, K::SelectNextWord, [&](bool s) { moveTo(wordBy(cursor, 1), s); }},
        {K::MoveToPreviousWord, K::SelectPreviousWord, [&](bool s) { moveTo(wordBy(cursor, -1), s); }},
        {K::MoveToNextLine, K::SelectNextLine, [&](bool s) { vertical(1, s); }},
        {K::MoveToPreviousLine, K::SelectPreviousLine, [&](bool s) { vertical(-1, s); }},
        {K::MoveToNextPage, K::SelectNextPage, [&](bool s) { vertical(page, s); }},
        {K::MoveToPreviousPage, K::SelectPreviousPage, [&](bool s) { vertical(-page, s); }},
        {K::MoveToStartOfLine, K::SelectStartOfLine, [&](bool s) { moveTo(lineHome(), s); }},
        {K::MoveToEndOfLine, K::SelectEndOfLine, [&](bool s) { moveTo(lineEnd(), s); }},
        {K::MoveToStartOfDocument, K::SelectStartOfDocument, [&](bool s) { moveTo(0, s); }},
        {K::MoveToEndOfDocument, K::SelectEndOfDocument, [&](bool s) { moveTo(text.size(), s); }},
    };
    event->accept();
    for (const auto &move : moves) {
        const bool select = event->matches(move.select);
        if (select || event->matches(move.plain)) {
            move.run(select);
            if (select)
                toPrimary();
            return;
        }
    }
    const auto erase = [&](qint64 to) {
        if (m_doc->locked())
            Q_EMIT refused();
        else if (selected)
            write({}, Document::Other);
        else
            m_doc->edit(qMin(cursor, to), std::abs(to - cursor), {}, Document::Erasing);
    };
    const Qt::KeyboardModifiers held = event->modifiers() & ~Qt::KeypadModifier;
    if (event->matches(K::Undo))
        return m_doc->undo();
    if (event->matches(K::Redo) || (event->key() == Qt::Key_Y && held == Qt::ControlModifier))
        return m_doc->redo();
    if (event->matches(K::Copy))
        return copy();
    if (event->matches(K::Cut))
        return cut();
    if (event->matches(K::Paste))
        return paste();
    if (event->matches(K::SelectAll))
        return selectAll();
    if (event->matches(K::DeleteStartOfWord))
        return erase(wordBy(cursor, -1));
    if (event->matches(K::DeleteEndOfWord))
        return erase(wordBy(cursor, 1));
    if (event->matches(K::Delete))
        return erase(letterBy(cursor, 1));
    if (event->key() == Qt::Key_Backspace && !(held & ~Qt::ShiftModifier))
        return erase(letterBy(cursor, -1));
    if (event->key() == Qt::Key_D && held == Qt::ControlModifier) { // the lines of the selection
        const qint64 start = text.lineStart(text.lineOf(m_doc->selectionStart()));
        if (m_doc->locked())
            Q_EMIT refused();
        else
            m_doc->edit(start, nextLine(m_doc->selectionEnd()) - start, {});
        return;
    }
    if (event->key() == Qt::Key_Backtab || (event->key() == Qt::Key_Tab && held == Qt::ShiftModifier))
        return indent(true);
    if (event->key() == Qt::Key_Tab && !held) {
        if (text.lineOf(m_doc->selectionStart()) != text.lineOf(m_doc->selectionEnd()))
            return indent(false);
        const qint64 column = m_doc->selectionStart() - text.lineStart(text.lineOf(m_doc->selectionStart()));
        return write(m_spaces ? QString(m_tabSize - column % m_tabSize, u' ') : u"\t"_s, Document::Typing);
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !(held & ~Qt::ShiftModifier)) {
        const qint64 from = m_doc->selectionStart(), start = text.lineStart(text.lineOf(from));
        QString before;
        for (const QChar c : text.mid(start, qMin<qint64>(from - start, 1000))) { // as far in as the line above
            if (c != u' ' && c != u'\t')
                break;
            before += c;
        }
        return write(m_doc->newline() + before, Document::Other);
    }
    const QString s = event->text();
    if (!s.isEmpty() && !(held & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) && (s[0].isPrint() || s[0].isSurrogate()))
        return write(s, Document::Typing);
    event->ignore();
}

void Editor::inputMethodEvent(QInputMethodEvent *event)
{
    if (!m_doc || m_doc->busy())
        return;
    event->accept();
    if (m_doc->locked()) {
        if (!event->commitString().isEmpty())
            Q_EMIT refused();
        return;
    }
    if (!event->preeditString().isEmpty() && m_doc->selected())
        write({}, Document::Other);
    m_preedit = event->preeditString();
    m_preeditCursor = int(m_preedit.size());
    m_preeditFormats.clear();
    for (const QInputMethodEvent::Attribute &attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor)
            m_preeditCursor = qBound(0, attribute.start, int(m_preedit.size()));
        else if (attribute.type == QInputMethodEvent::TextFormat && attribute.length > 0)
            m_preeditFormats.append({attribute.start, attribute.length, attribute.value.value<QTextFormat>().toCharFormat()});
    }
    if (m_preeditFormats.isEmpty() && !m_preedit.isEmpty()) {
        QTextCharFormat under;
        under.setFontUnderline(true);
        m_preeditFormats.append({0, int(m_preedit.size()), under});
    }
    if (event->replacementLength() > 0) {
        const qint64 from = m_doc->cursor() + event->replacementStart();
        m_doc->edit(from, event->replacementLength(), event->commitString());
    } else if (!event->commitString().isEmpty()) {
        QString s = event->commitString();
        s.replace(u'\n', m_doc->newline());
        write(s, Document::Typing);
    }
    m_reveal = true;
    refresh();
    updateInputMethod();
}

QVariant Editor::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (!m_doc)
        return QQuickPaintedItem::inputMethodQuery(query);
    switch (query) {
    case Qt::ImEnabled:
        return !m_doc->busy();
    case Qt::ImCursorRectangle:
    case Qt::ImAnchorRectangle:
        return m_cursorBox;
    case Qt::ImFont:
        return m_font;
    case Qt::ImHints:
        return int(Qt::ImhMultiLine | Qt::ImhNoPredictiveText);
    case Qt::ImSurroundingText: {
        const Part part = partAt(m_doc->cursor());
        return m_doc->text().mid(part.at, part.size);
    }
    case Qt::ImCursorPosition:
        return int(m_doc->cursor() - partAt(m_doc->cursor()).at);
    case Qt::ImAnchorPosition: {
        const Part part = partAt(m_doc->cursor());
        return int(qBound<qint64>(0, m_doc->anchor() - part.at, part.size));
    }
    case Qt::ImCurrentSelection:
        return m_doc->selected() < 10'000 ? selection() : QString();
    default:
        return QQuickPaintedItem::inputMethodQuery(query);
    }
}

// ---- the mouse

void Editor::extendTo(qint64 pos)
{
    qint64 start = pos, end = pos;
    if (m_by == Words) {
        wordAround(pos, &start, &end);
    } else if (m_by == Lines) {
        start = m_doc->text().lineStart(m_doc->text().lineOf(pos));
        end = nextLine(pos);
    }
    if (pos < m_from)
        m_doc->setSelection(m_fromEnd, start);
    else
        m_doc->setSelection(m_from, qMax(end, m_fromEnd));
    Q_EMIT typed();
}

void Editor::mousePressEvent(QMouseEvent *event)
{
    if (!m_doc)
        return;
    forceActiveFocus(Qt::MouseFocusReason);
    m_glide.stop();
    m_goal = -1;
    const qint64 pos = positionAt(event->position());
    if (event->button() == Qt::MiddleButton) {
        QClipboard *clipboard = QGuiApplication::clipboard();
        if (clipboard->supportsSelection()) {
            m_doc->setCursor(pos);
            insert(clipboard->mimeData(QClipboard::Selection));
        }
        return;
    }
    if (event->button() == Qt::RightButton) {
        if (pos < m_doc->selectionStart() || pos > m_doc->selectionEnd())
            m_doc->setCursor(pos);
        Q_EMIT menuAsked(event->position());
        return;
    }
    const bool third = m_clicked && qint64(event->timestamp()) - m_clicked < QGuiApplication::styleHints()->mouseDoubleClickInterval()
        && (event->position() - m_pressed).manhattanLength() < QGuiApplication::styleHints()->startDragDistance();
    m_clicked = 0;
    m_by = third || event->position().x() < m_gutter ? Lines : Letters;
    m_pressed = m_mouse = event->position();
    m_dragging = true;
    m_doc->breakTyping();
    if (event->modifiers() & Qt::ShiftModifier && m_by == Letters) {
        m_from = m_fromEnd = m_doc->anchor();
        extendTo(pos);
    } else {
        m_from = m_fromEnd = pos;
        if (m_by == Lines) {
            m_from = m_doc->text().lineStart(m_doc->text().lineOf(pos));
            m_fromEnd = nextLine(pos);
            m_doc->setSelection(m_from, m_fromEnd);
        } else {
            m_doc->setCursor(pos);
        }
    }
    Q_EMIT typed();
}

void Editor::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!m_doc || event->button() != Qt::LeftButton || event->position().x() < m_gutter)
        return;
    m_by = Words;
    m_dragging = true;
    m_clicked = event->timestamp();
    m_pressed = m_mouse = event->position();
    wordAround(positionAt(event->position()), &m_from, &m_fromEnd);
    m_doc->setSelection(m_from, m_fromEnd);
}

void Editor::mouseMoveEvent(QMouseEvent *event)
{
    if (!m_dragging)
        return;
    m_mouse = event->position();
    if (m_by == Letters && m_from == m_doc->cursor() && (m_mouse - m_pressed).manhattanLength() < 3)
        return;
    extendTo(positionAt(m_mouse));
    const bool out = m_mouse.y() < 0 || m_mouse.y() > height() || (!m_wrap && (m_mouse.x() > width() || m_mouse.x() < m_gutter));
    if (out && !m_auto)
        m_auto = startTimer(30);
    else if (!out && m_auto)
        killTimer(std::exchange(m_auto, 0));
}

void Editor::mouseReleaseEvent(QMouseEvent *)
{
    if (!std::exchange(m_dragging, false))
        return;
    if (m_auto)
        killTimer(std::exchange(m_auto, 0));
    toPrimary();
}

void Editor::timerEvent(QTimerEvent *event)
{
    if (event->timerId() == m_coloring) {
        polish();
        update();
    } else if (event->timerId() == m_auto && m_doc) {
        const qreal dy = m_mouse.y() < 0 ? m_mouse.y() : m_mouse.y() > height() ? m_mouse.y() - height() : 0;
        const qreal dx = m_wrap ? 0 : m_mouse.x() < m_gutter ? m_mouse.x() - m_gutter : m_mouse.x() > width() ? m_mouse.x() - width() : 0;
        m_doc->left += dx / 2;
        scrollBy(dy / 2);
        updatePolish();
        extendTo(positionAt({m_mouse.x(), qBound<qreal>(0, m_mouse.y(), height() - 1)}));
    } else {
        QQuickPaintedItem::timerEvent(event);
    }
}

void Editor::wheelEvent(QWheelEvent *event)
{
    if (!m_doc)
        return;
    event->accept();
    if (event->modifiers() & Qt::ControlModifier) {
        if (event->angleDelta().y())
            Q_EMIT zoomed(event->angleDelta().y() > 0 ? 1 : -1);
        return;
    }
    const bool fine = !event->pixelDelta().isNull();
    QPointF by = fine ? QPointF(event->pixelDelta()) : QPointF(event->angleDelta()) / 120 * 3 * m_row;
    if (event->modifiers() & Qt::ShiftModifier && qFuzzyIsNull(by.x()))
        by = by.transposed();
    if (!m_wrap && by.x()) {
        m_doc->left -= by.x();
        refresh(false);
    }
    if (!by.y())
        return;
    if (fine || m_still) {
        scrollBy(-by.y());
        return;
    }
    const qreal left = m_glide.state() == QAbstractAnimation::Running ? m_glide.endValue().toReal() - m_glided : 0;
    m_glide.stop();
    m_glided = 0;
    m_glide.setStartValue(0.0);
    m_glide.setEndValue(left - by.y());
    m_glide.start();
}

void Editor::focusInEvent(QFocusEvent *event)
{
    QQuickPaintedItem::focusInEvent(event);
    update();
    Q_EMIT typed();
}

void Editor::focusOutEvent(QFocusEvent *event)
{
    QQuickPaintedItem::focusOutEvent(event);
    if (m_doc)
        m_doc->breakTyping();
    if (!m_preedit.isEmpty()) {
        m_preedit.clear();
        refresh();
    }
    update();
}
