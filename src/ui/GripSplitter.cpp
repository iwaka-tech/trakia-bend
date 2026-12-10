#include "GripSplitter.h"

#include <QEnterEvent>
#include <QMouseEvent>
#include <QPainter>

#include <cmath>

GripSplitter::GripSplitter(Qt::Orientation orientation, QWidget *parent)
    : QSplitter(orientation, parent)
{
    setHandleWidth(kHandleWidth);
}

void GripSplitter::setHandleToolTip(const QString &text)
{
    m_handleToolTip = text;
    for (int i = 0; i < count(); ++i)
        handle(i)->setToolTip(text);
}

QSplitterHandle *GripSplitter::createHandle()
{
    auto *grip = new GripSplitterHandle(orientation(), this);
    grip->setToolTip(m_handleToolTip);
    return grip;
}

GripSplitterHandle::GripSplitterHandle(Qt::Orientation orientation, QSplitter *parent)
    : QSplitterHandle(orientation, parent)  // курсорът ↕ / ↔ — от QSplitterHandle
{
}

QColor GripSplitterHandle::idleColor()
{
    return QColor(0x8a, 0x94, 0xa6, 170);
}

QColor GripSplitterHandle::activeColor()
{
    return QColor(0x81, 0x8c, 0xf8);
}

void GripSplitterHandle::paintEvent(QPaintEvent *)
{
    // Вертикален плъзгач (частите са една под друга) → дръжката е хоризонтална ивица, а чертата — легнала.
    const bool vertical = orientation() == Qt::Vertical;
    const QRectF area(rect());
    const QColor color = isActive() ? activeColor() : idleColor();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    // Бледа линия по цялата дръжка — границата между частите (иначе чертата прилича на подчертаване на
    // това, което е над нея)…
    QColor line = color;
    line.setAlphaF(color.alphaF() * 0.35f);
    painter.setBrush(line);
    if (vertical)
        painter.drawRect(QRectF(area.left(), std::floor(area.height() / 2), area.width(), 1));
    else
        painter.drawRect(QRectF(std::floor(area.width() / 2), area.top(), 1, area.height()));
    // …и чертата в средата — за хващане.
    QRectF bar(QPointF(0, 0), vertical ? QSizeF(kGripLength, kGripThickness) : QSizeF(kGripThickness, kGripLength));
    bar.moveCenter(area.center());
    painter.setBrush(color);
    painter.drawRoundedRect(bar, kGripThickness / 2.0, kGripThickness / 2.0);
}

void GripSplitterHandle::enterEvent(QEnterEvent *event)
{
    m_hover = true;
    update();
    QSplitterHandle::enterEvent(event);
}

void GripSplitterHandle::leaveEvent(QEvent *event)
{
    m_hover = false;
    update();
    QSplitterHandle::leaveEvent(event);
}

void GripSplitterHandle::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressed = true;
        update();
    }
    QSplitterHandle::mousePressEvent(event);
}

void GripSplitterHandle::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_pressed = false;
        update();
    }
    QSplitterHandle::mouseReleaseEvent(event);
}

void GripSplitterHandle::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QSplitterHandle::mouseDoubleClickEvent(event);
        return;
    }
    event->accept();
    if (auto *owner = qobject_cast<GripSplitter *>(splitter()))
        emit owner->handleDoubleClicked(owner->indexOf(this));
}
