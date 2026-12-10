#include "PortraitButton.h"

#include <QEasingCurve>
#include <QEnterEvent>
#include <QLabel>
#include <QPainter>
#include <QTimer>
#include <QVariantAnimation>

#include <cmath>

using namespace Qt::StringLiterals;

namespace {

constexpr qreal kHoverScale = 1.07;    // при посочване
constexpr qreal kPressedScale = 0.92;  // натиснат
constexpr int kMargin = 3;             // място за пръстена (включен превключвател, фокус)
// Кръгът на портрета в картинката 256×256: център (126, 126), радиус 124.5 — така са изрязани и трите
// иконки; значката долу вдясно е извън него.
constexpr qreal kCircleCenter = 126.0 / 256.0;
constexpr qreal kCircleRadius = 124.5 / 256.0;

// Сивата версия за забранен бутон (прозрачността се запазва).
QImage grayscale(const QImage &source)
{
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int gray = qGray(line[x]);
            line[x] = qRgba(gray, gray, gray, qAlpha(line[x]));
        }
    }
    image.setDevicePixelRatio(source.devicePixelRatio());
    return image;
}

} // namespace

PortraitButton::PortraitButton(const QString &text, const QString &imagePath, int size, QWidget *parent)
    : QPushButton(text, parent)
    , m_portrait(imagePath)
    , m_size(size)
    , m_hoverAnimation(new QVariantAnimation(this))
{
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    m_hoverAnimation->setDuration(140);
    m_hoverAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_hoverAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        m_hover = value.toReal();
        update();
    });
}

QSize PortraitButton::sizeHint() const
{
    if (m_portrait.isNull())
        return QPushButton::sizeHint();
    const int side = int(std::ceil(m_size * kHoverScale)) + 2 * kMargin;
    return {side, side};
}

QSize PortraitButton::minimumSizeHint() const
{
    return sizeHint();
}

void PortraitButton::showBubble(const QString &text, int msec)
{
    QWidget *host = window();
    if (m_bubble && m_bubble->parentWidget() != host)
        m_bubble->deleteLater();  // бутонът е преместен в друг прозорец
    if (!m_bubble || m_bubble->parentWidget() != host) {
        m_bubble = new QLabel(host);
        m_bubble->setObjectName(objectName().isEmpty() ? u"portraitBubble"_s : objectName() + u"Bubble"_s);
        m_bubble->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_bubble->setStyleSheet(u"QLabel { background: #eef2ff; color: #3730a3; border: 1px solid #a5b4fc; "
                                u"border-radius: 9px; padding: 2px 10px; font-weight: 600; }"_s);
    }
    if (!m_bubbleTimer) {
        m_bubbleTimer = new QTimer(this);
        m_bubbleTimer->setSingleShot(true);
        connect(m_bubbleTimer, &QTimer::timeout, this, [this] {
            if (m_bubble)
                m_bubble->hide();
        });
    }
    m_bubble->setText(text);
    m_bubble->adjustSize();
    // Над портрета, центрирано (без да излиза от прозореца); ако горе няма място — под него.
    const int inset = hasPortrait() ? qMax(0, (height() - m_size) / 2) : 0;  // полето около портрета
    const QPoint top = mapTo(host, QPoint(width() / 2, inset));
    const int x = qBound(4, top.x() - m_bubble->width() / 2, qMax(4, host->width() - m_bubble->width() - 4));
    int y = top.y() - m_bubble->height() - 2;
    if (y < 0)
        y = mapTo(host, QPoint(0, height() - inset)).y() + 2;
    m_bubble->move(x, y);
    m_bubble->raise();
    m_bubble->show();
    m_bubbleTimer->start(msec);
}

void PortraitButton::enterEvent(QEnterEvent *event)
{
    animateHover(1.0);
    QPushButton::enterEvent(event);
}

void PortraitButton::leaveEvent(QEvent *event)
{
    animateHover(0.0);
    QPushButton::leaveEvent(event);
}

void PortraitButton::animateHover(qreal target)
{
    m_hoverAnimation->stop();
    m_hoverAnimation->setStartValue(m_hover);
    m_hoverAnimation->setEndValue(target);
    m_hoverAnimation->start();
}

void PortraitButton::updateCache(qreal devicePixelRatio)
{
    const int pixels = qRound(m_size * devicePixelRatio);
    if (pixels == m_cachePixels)
        return;
    // Плавно смаляване (усредняване) веднъж, а не при всяко рисуване — така лицето остава ясно.
    m_cache = m_portrait.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_cache.setDevicePixelRatio(devicePixelRatio);
    m_cacheDisabled = grayscale(m_cache);
    m_cachePixels = pixels;
}

void PortraitButton::paintEvent(QPaintEvent *event)
{
    if (m_portrait.isNull()) {  // без картинка — обикновен бутон с текст
        QPushButton::paintEvent(event);
        return;
    }
    updateCache(devicePixelRatioF());

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    qreal scale = 1.0 + (kHoverScale - 1.0) * (isEnabled() ? m_hover : 0.0);
    if (isDown())
        scale = kPressedScale;
    const qreal side = m_size * scale;
    const QRectF target((width() - side) / 2.0, (height() - side) / 2.0, side, side);
    const QPointF center = target.topLeft() + QPointF(side, side) * kCircleCenter;
    const qreal ringRadius = side * kCircleRadius + 1.5;  // точно извън тъмния пръстен на картинката
    if (!isEnabled())
        painter.setOpacity(0.5);
    painter.setBrush(Qt::NoBrush);
    // Включен превключвател („Покажи източниците“) — пръстен в цвета на акцента; значката остава отгоре.
    if (isCheckable() && isChecked()) {
        painter.setPen(QPen(QColor(0x81, 0x8c, 0xf8), 3));
        painter.drawEllipse(center, ringRadius, ringRadius);
    }
    painter.drawImage(target, isEnabled() ? m_cache : m_cacheDisabled);

    // Фокус от клавиатурата (Tab) — пръстен; след щракване с мишката не се показва.
    if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
        painter.setOpacity(1.0);
        painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
        painter.drawEllipse(center, ringRadius, ringRadius);
    }
}
