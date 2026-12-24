// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "text.h"

#include <KSyntaxHighlighting/AbstractHighlighter>
#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/State>
#include <KSyntaxHighlighting/Theme>
#include <QTextLayout>
#include <vector>

namespace KSyntaxHighlighting
{
class Repository;
}

// The colors of a language, by KSyntaxHighlighting. Each line needs the state at the end of the one before it, so they
// are remembered, and a jump far down is worked off in small portions.
class Colors : private KSyntaxHighlighting::AbstractHighlighter
{
public:
    static KSyntaxHighlighting::Repository &repository();
    static KSyntaxHighlighting::Definition languageOf(const QString &path, const QString &name, const Text &text);

    void setLanguage(const KSyntaxHighlighting::Definition &language);
    void setDark(bool dark);
    bool on() const { return m_on; }
    void reset(qint64 line = 0); // what is after this line may be different now
    qsizetype known() const { return m_states.size(); }
    bool reach(const Text &text, qint64 line, int ms); // false if there is more to do
    QList<QTextLayout::FormatRange> line(const QString &line, qint64 number); // only of one that was reached

private:
    void applyFormat(int offset, int length, const KSyntaxHighlighting::Format &format) override;

    std::vector<KSyntaxHighlighting::State> m_states; // at the start of each line
    qint64 m_next = 0; // where the line after the last one of them starts
    QList<QTextLayout::FormatRange> m_ranges;
    bool m_on = false, m_wanted = false;
};
