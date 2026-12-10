#include "BackgroundWidget.h"

#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QImageReader>
#include <QMovie>
#include <QPainter>
#include <QResizeEvent>

using namespace Qt::StringLiterals;

namespace {

// Картинката → „cover“ за logicalSize: запълва го, центрирана, без разтягане (излишното се изрязва).
QPixmap coverPixmap(const QImage &image, const QSize &logicalSize, qreal dpr)
{
    if (image.isNull() || logicalSize.isEmpty())
        return {};
    const QSize target = (QSizeF(logicalSize) * dpr).toSize();
    const QImage scaled = image.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    const QImage cropped = scaled.copy((scaled.width() - target.width()) / 2, (scaled.height() - target.height()) / 2,
                                       target.width(), target.height());
    QPixmap pixmap = QPixmap::fromImage(cropped);
    pixmap.setDevicePixelRatio(dpr);
    return pixmap;
}

QString readerError(const QImageReader &reader)
{
    const QString why = reader.errorString();
    return why.isEmpty() || why == "Unknown error"_L1 ? u"непознат формат или повреден файл"_s : why;
}

} // namespace

BackgroundWidget::BackgroundWidget(QWidget *parent)
    : QWidget(parent)
{
}

BackgroundWidget::~BackgroundWidget() = default;  // m_movie е дете на widget-а

bool BackgroundWidget::setImageFile(const QString &path, QString *error)
{
    clearImage();
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    if (path.trimmed().isEmpty())
        return fail(u"не е избран файл"_s);
    const QString shown = QDir::toNativeSeparators(path);
    if (!QFileInfo(path).isFile())
        return fail(u"файлът „%1“ не съществува"_s.arg(shown));

    QImageReader reader(path);
    reader.setAutoTransform(true);  // снимки от телефон: завъртане по EXIF
    if (!reader.canRead())
        return fail(u"„%1“ не е картинка (PNG, JPEG или GIF) или файлът е повреден"_s.arg(shown));

    // Анимация (GIF с повече от един кадър) → QMovie; иначе — една картинка.
    if (reader.supportsAnimation()) {
        auto *movie = new QMovie(path, QByteArray(), this);
        if (movie->isValid() && movie->frameCount() > 1 && movie->jumpToFrame(0) && !movie->currentImage().isNull()) {
            const QSize size = movie->currentImage().size();
            if (size.width() > kMaxSide || size.height() > kMaxSide)
                movie->setScaledSize(size.scaled(kMaxSide, kMaxSide, Qt::KeepAspectRatio));
            m_movie = movie;
            m_path = path;
            connect(m_movie, &QMovie::frameChanged, this, [this](int frame) {
                rescale();
                update();
                emit frameChanged(frame);
            });
            // Фонът се върти непрекъснато, дори GIF-ът да е за едно превъртане.
            connect(m_movie, &QMovie::finished, this, [this] { updatePlayback(); });
            rescale();
            update();
            updatePlayback();
            return true;
        }
        delete movie;
    }

    const QSize size = reader.size();
    if (size.isValid() && (size.width() > kMaxSide || size.height() > kMaxSide))
        reader.setScaledSize(size.scaled(kMaxSide, kMaxSide, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull())
        return fail(u"„%1“ не може да се прочете: %2"_s.arg(shown, readerError(reader)));
    m_image = image;
    m_path = path;
    rescale();
    update();
    return true;
}

void BackgroundWidget::clearImage()
{
    delete m_movie;
    m_movie = nullptr;
    m_image = QImage();
    m_scaled = QPixmap();
    m_path.clear();
    update();
}

bool BackgroundWidget::hasImage() const
{
    return m_movie || !m_image.isNull();
}

bool BackgroundWidget::isPlaying() const
{
    return m_movie && m_movie->state() == QMovie::Running;
}

int BackgroundWidget::frameCount() const
{
    if (m_movie)
        return m_movie->frameCount() > 0 ? m_movie->frameCount() : -1;
    return m_image.isNull() ? 0 : 1;
}

int BackgroundWidget::currentFrame() const
{
    return m_movie ? m_movie->currentFrameNumber() : 0;
}

void BackgroundWidget::setDim(Dim dim)
{
    if (dim == m_dim)
        return;
    m_dim = dim;
    update();
}

double BackgroundWidget::dimOpacity(Dim dim)
{
    switch (dim) {
    case Dim::Light:
        return 0.45;
    case Dim::Strong:
        return 0.82;
    case Dim::Medium:
        break;
    }
    return 0.65;
}

QString BackgroundWidget::dimKey(Dim dim)
{
    switch (dim) {
    case Dim::Light:
        return u"light"_s;
    case Dim::Strong:
        return u"strong"_s;
    case Dim::Medium:
        break;
    }
    return u"medium"_s;
}

BackgroundWidget::Dim BackgroundWidget::dimFromKey(const QString &key, Dim fallback)
{
    if (key == "light"_L1)
        return Dim::Light;
    if (key == "medium"_L1)
        return Dim::Medium;
    if (key == "strong"_L1)
        return Dim::Strong;
    return fallback;
}

void BackgroundWidget::paintEvent(QPaintEvent *)
{
    if (m_scaled.isNull())
        return;  // без картинка — обичайният фон на прозореца
    QPainter painter(this);
    painter.drawPixmap(0, 0, m_scaled);
    // Слоят в цвета на прозореца (светъл или тъмен според темата) — текстът отгоре остава четлив.
    QColor veil = palette().color(QPalette::Window);
    veil.setAlphaF(float(dimOpacity(m_dim)));
    painter.fillRect(rect(), veil);
}

void BackgroundWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    rescale();
}

void BackgroundWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    watchWindow();
    rescale();  // devicePixelRatio е окончателен едва при показване
    updatePlayback();
}

void BackgroundWidget::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updatePlayback();
}

bool BackgroundWidget::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_watchedWindow && event->type() == QEvent::WindowStateChange)
        updatePlayback();
    return QWidget::eventFilter(watched, event);
}

void BackgroundWidget::rescale()
{
    const QImage frame = m_movie ? m_movie->currentImage() : m_image;
    m_scaled = coverPixmap(frame, size(), devicePixelRatioF());
}

void BackgroundWidget::updatePlayback()
{
    if (!m_movie)
        return;
    const QWidget *top = window();
    const bool run = isVisible() && !(top && top->isMinimized());
    if (run) {
        if (m_movie->state() == QMovie::NotRunning)
            m_movie->start();
        else if (m_movie->state() == QMovie::Paused)
            m_movie->setPaused(false);
    } else if (m_movie->state() == QMovie::Running) {
        m_movie->setPaused(true);
    }
}

void BackgroundWidget::watchWindow()
{
    QWidget *top = window();
    if (top == m_watchedWindow || top == this)
        return;
    if (m_watchedWindow)
        m_watchedWindow->removeEventFilter(this);
    m_watchedWindow = top;
    top->installEventFilter(this);
}
