// SPDX-License-Identifier: GPL-3.0-or-later
#include "colors.h"

#include <KSyntaxHighlighting/Format>
#include <KSyntaxHighlighting/Repository>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMimeDatabase>

using namespace KSyntaxHighlighting;

static constexpr qint64 LongLine = 8000;

Repository &Colors::repository()
{
    static Repository repository;
    return repository;
}

Definition Colors::languageOf(const QString &path, const QString &name, const Text &text)
{
    if (name == u"-") // none, by choice
        return {};
    if (!name.isEmpty())
        return repository().definitionForName(name);
    if (path.endsWith(u".txt", Qt::CaseInsensitive) || (path.isEmpty() && text.mid(0, 2) != u"#!"))
        return {}; // the languages are only read when there is one to look for
    if (const Definition found = repository().definitionForFileName(path); found.isValid())
        return found;
    if (text.mid(0, 2) == u"#!")
        return repository().definitionForMimeType(QMimeDatabase().mimeTypeForData(text.mid(0, 256).toUtf8()).name());
    return {};
}

void Colors::setLanguage(const Definition &language)
{
    m_on = language.isValid() && !language.formats().isEmpty();
    setDefinition(language);
    reset();
}

void Colors::setDark(bool dark)
{
    setTheme(repository().defaultTheme(dark ? Repository::DarkTheme : Repository::LightTheme));
}

void Colors::reset(qint64 line)
{
    if (qint64(m_states.size()) > line + 1)
        m_states.resize(line + 1);
    if (line <= 0)
        m_states.clear();
    m_next = -1;
}

bool Colors::reach(const Text &text, qint64 line, int ms)
{
    if (!m_on || qint64(m_states.size()) > line)
        return true;
    QElapsedTimer timer;
    timer.start();
    m_wanted = false;
    if (m_states.empty())
        m_states.emplace_back();
    if (m_next < 0)
        m_next = text.lineStart(m_states.size() - 1);
    while (qint64(m_states.size()) <= line) {
        qint64 end, next;
        text.scan(m_next, &end, &next);
        m_states.push_back(end - m_next > LongLine ? m_states.back() : highlightLine(text.mid(m_next, end - m_next), m_states.back()));
        m_next = next;
        if (timer.elapsed() >= ms)
            return qint64(m_states.size()) > line;
    }
    return true;
}

QList<QTextLayout::FormatRange> Colors::line(const QString &line, qint64 number)
{
    m_ranges.clear();
    if (!m_on || qint64(m_states.size()) <= number)
        return {};
    m_wanted = true;
    highlightLine(line, m_states[number]);
    m_wanted = false;
    return std::exchange(m_ranges, {});
}

void Colors::applyFormat(int offset, int length, const Format &format)
{
    if (!m_wanted || !length || format.isDefaultTextStyle(theme()))
        return;
    QTextCharFormat f;
    if (format.hasTextColor(theme()))
        f.setForeground(format.textColor(theme()));
    if (format.isBold(theme()))
        f.setFontWeight(QFont::Bold);
    if (format.isItalic(theme()))
        f.setFontItalic(true);
    if (format.isUnderline(theme()))
        f.setFontUnderline(true);
    if (format.isStrikeThrough(theme()))
        f.setFontStrikeOut(true);
    m_ranges.append({offset, length, f});
}
