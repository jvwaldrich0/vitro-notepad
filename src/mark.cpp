// SPDX-License-Identifier: GPL-3.0-or-later
#include "mark.h"

#include <QPainter>
#include <QSvgRenderer>

Mark::Mark(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(true);
    connect(this, &Mark::changed, this, [this] { update(); });
}

void Mark::paint(QPainter *painter)
{
    if (m_path.isEmpty())
        return;
    const QString svg = QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 24 24\"><path fill=\"%1\" fill-opacity=\"%2\" d=\"%3\"/></svg>").arg(m_color.name(), QString::number(m_color.alphaF()), m_path);
    QSvgRenderer renderer(svg.toUtf8());
    painter->setRenderHint(QPainter::Antialiasing);
    renderer.render(painter, boundingRect());
}
