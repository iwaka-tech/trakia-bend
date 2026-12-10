#include "Avatar.h"

#include "AppConfig.h"

#include <QBrush>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QSaveFile>

using namespace Qt::StringLiterals;

namespace {

// Разширенията от диалога, които Qt чете в тази инсталация (WebP — само с плъгина от qtimageformats).
QStringList readableSuffixes()
{
    const QList<QByteArray> supported = QImageReader::supportedImageFormats();
    QStringList suffixes;
    for (const char *suffix : {"png", "jpg", "jpeg", "gif", "bmp", "webp"}) {
        if (supported.contains(QByteArray(suffix)))
            suffixes << QString::fromLatin1(suffix);
    }
    return suffixes;
}

QString readerError(const QImageReader &reader)
{
    const QString why = reader.errorString();
    return why.isEmpty() || why == "Unknown error"_L1 ? u"непознат формат или повреден файл"_s : why;
}

} // namespace

QString Avatar::roleKey(Role role)
{
    return role == Role::User ? u"user"_s : u"bot"_s;
}

QString Avatar::settingsKey(Role role)
{
    return u"ui/avatar_"_s + roleKey(role);
}

QString Avatar::nameSettingsKey(Role role)
{
    return u"ui/"_s + roleKey(role) + u"_name"_s;
}

QString Avatar::defaultBotName()
{
    return u"Тракиа-Бенд"_s;
}

QString Avatar::cleanName(const QString &name)
{
    QString text;
    text.reserve(name.size());
    for (const QChar c : name) {
        switch (c.category()) {
        case QChar::Other_Control:  // нов ред, табулация и т.н.
        case QChar::Separator_Line:
        case QChar::Separator_Paragraph:
            text += u' ';
            break;
        case QChar::Other_PrivateUse:  // маркерите на снимките в разговора
            break;
        default:
            text += c;
        }
    }
    text = text.simplified();
    if (text.size() > kMaxNameLength) {
        int cut = kMaxNameLength;
        if (text.at(cut - 1).isHighSurrogate())
            --cut;  // без половин емоджи
        text = text.left(cut).trimmed();
    }
    return text;
}

QString Avatar::storageDirectory()
{
    return QDir(AppConfig::configDirectory()).filePath(u"avatars"_s);
}

QString Avatar::storagePath(Role role)
{
    return QDir(storageDirectory()).filePath(roleKey(role) + u".png"_s);
}

QString Avatar::fileDialogFilter()
{
    QStringList patterns;
    for (const QString &suffix : readableSuffixes())
        patterns << u"*."_s + suffix;
    return u"Картинки (%1)"_s.arg(patterns.join(u' '));
}

QString Avatar::formatNames()
{
    QStringList names;
    for (const QString &suffix : readableSuffixes()) {
        if (suffix == "jpeg"_L1)
            continue;  // същият формат като jpg
        names << (suffix == "jpg"_L1 ? u"JPEG"_s : suffix.toUpper());
    }
    return names.join(u", "_s);
}

QImage Avatar::squareCrop(const QImage &image, int maxSide)
{
    if (image.isNull() || maxSide <= 0)
        return {};
    const int side = qMin(image.width(), image.height());
    QImage square = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side);
    if (side > maxSide)
        square = square.scaled(maxSide, maxSide, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    square.setDevicePixelRatio(1.0);
    return square;
}

QImage Avatar::circular(const QImage &image, int pixels)
{
    if (image.isNull() || pixels <= 0)
        return {};
    // Квадратът точно pixels × pixels (малка снимка се уголемява плавно) става четка, с която се рисува
    // кръгът: ръбът е изгладен, а ъглите остават прозрачни.
    QImage square = squareCrop(image, pixels);
    if (square.width() != pixels)
        square = square.scaled(pixels, pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    square = square.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    QImage circle(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    circle.fill(Qt::transparent);
    QPainter painter(&circle);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QBrush(square));
    painter.drawEllipse(QRectF(0, 0, pixels, pixels));
    painter.end();
    return circle;
}

QImage Avatar::readImage(const QString &path, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return QImage();
    };
    if (path.trimmed().isEmpty())
        return fail(u"не е избран файл"_s);
    const QString shown = QDir::toNativeSeparators(path);
    if (!QFileInfo(path).isFile())
        return fail(u"файлът „%1“ не съществува"_s.arg(shown));

    QImageReader reader(path);
    reader.setAutoTransform(true);  // снимки от телефон: завъртане по EXIF
    if (!reader.canRead())
        return fail(u"„%1“ не е картинка (%2) или файлът е повреден"_s.arg(shown, formatNames()));
    // Огромна снимка се декодира направо смалена (при JPEG — и по-бързо): трябват само kStoredSide пиксела.
    const QSize size = reader.size();
    if (size.isValid() && qMin(size.width(), size.height()) > kDecodeSide)
        reader.setScaledSize(size.scaled(kDecodeSide, kDecodeSide, Qt::KeepAspectRatioByExpanding));
    const QImage image = reader.read();
    if (image.isNull())
        return fail(u"„%1“ не може да се прочете: %2"_s.arg(shown, readerError(reader)));
    if (error)
        error->clear();
    return image;
}

bool Avatar::importFile(const QString &source, const QString &target, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    QString why;
    const QImage image = readImage(source, &why);
    if (image.isNull())
        return fail(why);

    const QString shownTarget = QDir::toNativeSeparators(target);
    const QString folder = QFileInfo(target).absolutePath();
    if (!QDir().mkpath(folder))
        return fail(u"папката „%1“ не може да се създаде"_s.arg(QDir::toNativeSeparators(folder)));
    QSaveFile file(target);
    if (!file.open(QIODevice::WriteOnly))
        return fail(u"„%1“ не може да се запише: %2"_s.arg(shownTarget, file.errorString()));
    if (!squareCrop(image, kStoredSide).save(&file, "PNG")) {
        file.cancelWriting();
        return fail(u"„%1“ не може да се запише като PNG"_s.arg(shownTarget));
    }
    if (!file.commit())
        return fail(u"„%1“ не може да се запише: %2"_s.arg(shownTarget, file.errorString()));
    if (error)
        error->clear();
    return true;
}
