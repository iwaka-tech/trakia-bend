// Unit тестове на UI частите поотделно — без MainWindow, без мрежа и без mock сървър:
//  - Avatar: профилните снимки (квадрат от средата, кръг, четене с EXIF, копието в папката на конфигурацията)
//    и имената от „🧑 Профили → Имена…“;
//  - ChatArchive: записаните чатове (името на файла, Markdown-ът, „ (2)“, записването и грешките);
//  - BackgroundWidget: фонът на прозореца („cover“ без разтягане, грешки, анимиран GIF);
//  - PortraitButton: кръглите бутони с портрети (размер, сиво при забранен, пръстен, балонче);
//  - CollapsibleSection: сгъваемите панели;
//  - GripSplitter: дръжката между въпроса и отговора (вид, посочване, влачене, двоен клик);
//  - QueryEdit: полето за въпроса (Enter изпраща, Shift+Enter — нов ред).
// Всеки тест проверява едно нещо и минава за милисекунди (освен анимацията на GIF-а).
// Целият прозорец срещу mock сървъра се проверява в tst_ui, ядрото — в tst_moa.

#include "AppConfig.h"
#include "Avatar.h"
#include "BackgroundWidget.h"
#include "ChatArchive.h"
#include "CollapsibleSection.h"
#include "GripSplitter.h"
#include "PortraitButton.h"
#include "QueryEdit.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QLineF>
#include <QPainter>
#include <QPointer>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>

#include <cmath>

using namespace Qt::StringLiterals;

namespace {

// Три ивици: червено | зелено | синьо — вертикални при широка картинка, хоризонтални при висока.
// Квадратът от средата на 300×100 (или 100×300) е точно зелената ивица.
QImage stripes(const QSize &size)
{
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    const bool wide = size.width() >= size.height();
    const QColor colors[] = {Qt::red, Qt::green, Qt::blue};
    for (int i = 0; i < 3; ++i) {
        if (wide) {
            const int x0 = size.width() * i / 3;
            const int x1 = size.width() * (i + 1) / 3;
            painter.fillRect(QRect(x0, 0, x1 - x0, size.height()), colors[i]);
        } else {
            const int y0 = size.height() * i / 3;
            const int y1 = size.height() * (i + 1) / 3;
            painter.fillRect(QRect(0, y0, size.width(), y1 - y0), colors[i]);
        }
    }
    return image;
}

// Анимиран GIF 1×1 с два кадъра (червен, син) по 50 ms и безкрайно повторение — Qt не записва GIF.
QByteArray twoFrameGif()
{
    return QByteArray::fromHex("474946383961"                    // GIF89a
                               "0100010080" "0000"               // 1×1, глобална палитра от 2 цвята
                               "ff0000" "0000ff"                 // 0 = червено, 1 = синьо
                               "21ff0b4e45545343415045322e30"    // NETSCAPE2.0 …
                               "0301000000"                      // … безкрайно повторение
                               "21f90400050000" "00"             // кадър 1: 50 ms
                               "2c" "00000000" "01000100" "00"   // 1×1 от (0, 0), без своя палитра
                               "0202440100"                      // LZW: пиксел с цвят 0
                               "21f90400050000" "00"             // кадър 2: 50 ms
                               "2c" "00000000" "01000100" "00"
                               "02024c0100"                      // LZW: пиксел с цвят 1
                               "3b");                            // край
}

// JPEG с EXIF „Orientation“, както от камерата на телефон. Qt не записва EXIF, затова сегментът APP1
// се вмъква на ръка веднага след началото на файла (SOI).
QByteArray withExifOrientation(const QByteArray &jpeg, quint16 orientation)
{
    QByteArray tiff = QByteArray::fromHex("4d4d002a00000008"  // TIFF, big-endian; IFD0 е на отместване 8
                                          "0001"              // един запис:
                                          "01120003"          // Orientation, тип SHORT,
                                          "00000001");        // една стойност
    tiff.append(char(orientation >> 8)).append(char(orientation & 0xff)).append(2, '\0');
    tiff.append(QByteArray::fromHex("00000000"));  // няма следваща IFD
    const QByteArray payload = QByteArray("Exif\0\0", 6) + tiff;
    const int length = int(payload.size()) + 2;
    QByteArray segment = QByteArray::fromHex("ffe1");
    segment.append(char(length >> 8)).append(char(length & 0xff)).append(payload);
    QByteArray result = jpeg;
    result.insert(2, segment);
    return result;
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool near(const QColor &actual, const QColor &expected, int tolerance)
{
    return qAbs(actual.red() - expected.red()) <= tolerance && qAbs(actual.green() - expected.green()) <= tolerance
           && qAbs(actual.blue() - expected.blue()) <= tolerance;
}

QString describe(const QColor &color)
{
    return u"rgba(%1, %2, %3, %4)"_s.arg(color.red()).arg(color.green()).arg(color.blue()).arg(color.alpha());
}

// Рисува само widget-а (без фона на прозореца) върху прозрачна картинка.
QImage renderOnly(QWidget *widget)
{
    const qreal dpr = widget->devicePixelRatioF();
    QImage image((QSizeF(widget->size()) * dpr).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    widget->render(&image, QPoint(), QRegion(), QWidget::RenderFlags());
    return image;
}

// Броят на видимите пиксели, за които pred(цвят) е вярно.
template <typename Pred>
int countPixels(const QImage &image, Pred pred)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor color = image.pixelColor(x, y);
            if (color.alpha() > 32 && pred(color))
                ++count;
        }
    }
    return count;
}

bool isColorful(const QColor &color)
{
    return qAbs(color.red() - color.green()) > 24 || qAbs(color.green() - color.blue()) > 24
           || qAbs(color.red() - color.blue()) > 24;
}

// Markdown → документ, както го показва прозорецът (GitHub, без суров HTML).
void renderMarkdown(QTextDocument *document, const QString &markdown)
{
    document->setMarkdown(markdown, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                                        | QTextDocument::MarkdownNoHTML);
}

// Има ли някъде в документа връзка, удебелен текст, курсив, подчертаване, код (моноширинен шрифт) или
// зачертаване. В диалекта GitHub на Qt „_текст_“ е подчертаване (md4c MD_FLAG_UNDERLINE), а „*текст*“ — курсив.
struct Formats
{
    bool anchor = false;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool code = false;
    bool strike = false;
};

Formats documentFormats(const QTextDocument &document)
{
    Formats found;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            found.anchor = found.anchor || format.isAnchor();
            found.bold = found.bold || format.fontWeight() >= QFont::DemiBold;
            found.italic = found.italic || format.fontItalic();
            found.underline = found.underline || format.fontUnderline();
            found.code = found.code || format.fontFixedPitch();
            found.strike = found.strike || format.fontStrikeOut();
        }
    }
    return found;
}

// Плъзгач с две части (етикети) в прозорец 300 × 400; прозорецът го притежава.
GripSplitter *addGripSplitter(QWidget *window, Qt::Orientation orientation)
{
    auto *layout = new QVBoxLayout(window);
    auto *splitter = new GripSplitter(orientation);
    splitter->setOpaqueResize(true);
    splitter->addWidget(new QLabel(u"първа част"_s));
    splitter->addWidget(new QLabel(u"втора част"_s));
    layout->addWidget(splitter);
    window->resize(300, 400);
    return splitter;
}

// Дължината (в пикселите на картинката) на плътната част — alpha > 120 — по ред (Qt::Horizontal) или
// по колона (Qt::Vertical) с номер line. Бледата линия на дръжката е под прага, чертата — над него.
int solidRun(const QImage &image, Qt::Orientation along, int line)
{
    int first = -1;
    int last = -1;
    const int length = along == Qt::Horizontal ? image.width() : image.height();
    for (int i = 0; i < length; ++i) {
        const QColor color = along == Qt::Horizontal ? image.pixelColor(i, line) : image.pixelColor(line, i);
        if (color.alpha() > 120) {
            if (first < 0)
                first = i;
            last = i;
        }
    }
    return first < 0 ? 0 : last - first + 1;
}

} // namespace

class TestWidgets : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // Avatar — профилните снимки
    void avatar_squareCropKeepsTheMiddle();
    void avatar_circularMask();
    void avatar_importFileStoresSquarePng();
    void avatar_importErrorsKeepPreviousCopy();
    void avatar_exifOrientation();
    void avatar_storageAndKeys();
    void profile_cleanName();

    // ChatArchive — записаните чатове
    void chat_escapeMarkdown();
    void chat_title();
    void chat_fileName();
    void chat_markdown();
    void chat_markdownEdgeCases();
    void chat_paths();
    void chat_save();
    void chat_defaultFolder();

    // BackgroundWidget — фонът на прозореца
    void background_dimKeys();
    void background_coverWithoutStretching();
    void background_fileErrors();
    void background_gifPlaysAndPauses();

    // PortraitButton — кръглите бутони с портрети
    void portrait_sizeHint();
    void portrait_disabledIsGray();
    void portrait_checkedRing();
    void portrait_bubble();

    // CollapsibleSection — сгъваемите панели
    void collapsible_toggle();
    void collapsible_replaceContent();

    // GripSplitter — дръжката между въпроса и отговора
    void grip_handleLooksAndHighlights();
    void grip_dragAndDoubleClick();
    void grip_horizontal();

    // QueryEdit — полето за въпроса
    void query_enterSendsShiftEnterNewLine();
    void query_readOnlyAndOtherKeys();

private:
    static void showHidden(QWidget *widget);

    QTemporaryDir m_dir;
};

void TestWidgets::initTestCase()
{
    QVERIFY(m_dir.isValid());
    // Папката на конфигурацията (и на копията на снимките) — тестова, не тази на потребителя.
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(u"MoALab-tests"_s);
    QCoreApplication::setApplicationName(u"tst_widgets"_s);
    QApplication::setStyle(QStyleFactory::create(u"Fusion"_s));
}

void TestWidgets::showHidden(QWidget *widget)
{
    // Истински layout и рисуване, без нищо на екрана (извън Windows ctest задава и QT_QPA_PLATFORM=offscreen).
    widget->setAttribute(Qt::WA_DontShowOnScreen);
    widget->show();
    QCoreApplication::processEvents();
}

// ------------------------------------------------------------- Avatar ----

void TestWidgets::avatar_squareCropKeepsTheMiddle()
{
    // Широка и висока картинка: остава средната (зелена) ивица, а не лявата или горната; по-малката от
    // maxSide не се уголемява.
    for (const QSize size : {QSize(300, 100), QSize(100, 300)}) {
        const QImage square = Avatar::squareCrop(stripes(size), 256);
        QCOMPARE(square.size(), QSize(100, 100));
        for (const QPoint point : {QPoint(0, 0), QPoint(99, 0), QPoint(0, 99), QPoint(99, 99), QPoint(50, 50)})
            QCOMPARE(square.pixelColor(point), QColor(Qt::green));
    }
    // По-голямата се смалява до maxSide, без да се разтяга.
    const QImage small = Avatar::squareCrop(stripes(QSize(900, 300)), 64);
    QCOMPARE(small.size(), QSize(64, 64));
    QCOMPARE(small.devicePixelRatio(), 1.0);
    for (const QPoint point : {QPoint(0, 0), QPoint(63, 63), QPoint(32, 32)})
        QVERIFY2(near(small.pixelColor(point), Qt::green, 2), qPrintable(describe(small.pixelColor(point))));
    // Празна картинка или нулев размер → празна.
    QVERIFY(Avatar::squareCrop(QImage(), 64).isNull());
    QVERIFY(Avatar::squareCrop(stripes(QSize(30, 30)), 0).isNull());
}

void TestWidgets::avatar_circularMask()
{
    const int side = 64;
    const QImage circle = Avatar::circular(stripes(QSize(300, 100)), side);
    QCOMPARE(circle.size(), QSize(side, side));
    QVERIFY(circle.hasAlphaChannel());
    // Ъглите са прозрачни; средата е плътна и в цвета на средата на снимката.
    for (const QPoint corner : {QPoint(0, 0), QPoint(side - 1, 0), QPoint(0, side - 1), QPoint(side - 1, side - 1)})
        QCOMPARE(qAlpha(circle.pixel(corner)), 0);
    const QColor middle = circle.pixelColor(side / 2, side / 2);
    QVERIFY2(near(middle, Qt::green, 2) && middle.alpha() == 255, qPrintable(describe(middle)));

    // Ръбът е изгладен: по окръжността има полупрозрачни пиксели, извън нея няма нищо, а вътре всичко е плътно.
    const QPointF center(side / 2.0, side / 2.0);
    const double radius = side / 2.0;
    int soft = 0;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const int alpha = qAlpha(circle.pixel(x, y));
            const double distance = QLineF(center, QPointF(x + 0.5, y + 0.5)).length();
            if (distance > radius + 1.0)
                QCOMPARE(alpha, 0);
            else if (distance < radius - 1.0)
                QCOMPARE(alpha, 255);
            else if (alpha > 0 && alpha < 255)
                ++soft;
        }
    }
    QVERIFY2(soft > side, qPrintable(u"полупрозрачни пиксели по ръба: %1"_s.arg(soft)));

    // Малка снимка се уголемява до размера; празна или нулев размер → празна.
    QCOMPARE(Avatar::circular(stripes(QSize(30, 10)), side).size(), QSize(side, side));
    QVERIFY(Avatar::circular(QImage(), side).isNull());
    QVERIFY(Avatar::circular(stripes(QSize(30, 30)), 0).isNull());
}

void TestWidgets::avatar_importFileStoresSquarePng()
{
    // Голяма снимка → PNG 256×256 от средата; папката на копието се създава.
    const QString photo = m_dir.filePath(u"photo.png"_s);
    QVERIFY(stripes(QSize(1200, 400)).save(photo));
    const QString target = m_dir.filePath(u"store/avatars/user.png"_s);
    QString error = u"старо"_s;
    QVERIFY2(Avatar::importFile(photo, target, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QImage stored;
    {
        // В отделен блок: отвореният файл в Windows не може да се презапише (QSaveFile го подменя накрая).
        QImageReader reader(target);
        QCOMPARE(reader.format(), QByteArray("png"));
        stored = reader.read();
    }
    QCOMPARE(stored.size(), QSize(Avatar::kStoredSide, Avatar::kStoredSide));
    for (const QPoint point : {QPoint(128, 128), QPoint(1, 1), QPoint(254, 254)})  // само средната ивица
        QVERIFY2(near(stored.pixelColor(point), Qt::green, 2), qPrintable(describe(stored.pixelColor(point))));

    // Малка снимка остава с размера си (и същото копие се презаписва).
    const QString tiny = m_dir.filePath(u"tiny.png"_s);
    QVERIFY(stripes(QSize(120, 40)).save(tiny));
    QVERIFY2(Avatar::importFile(tiny, target, &error), qPrintable(error));
    QCOMPARE(QImage(target).size(), QSize(40, 40));

    // GIF → първият кадър (червеният).
    const QString gif = m_dir.filePath(u"anim.gif"_s);
    QVERIFY(writeFile(gif, twoFrameGif()));
    QVERIFY2(Avatar::importFile(gif, target, &error), qPrintable(error));
    stored = Avatar::readImage(target, &error);
    QVERIFY2(!stored.isNull(), qPrintable(error));
    QCOMPARE(stored.size(), QSize(1, 1));
    QVERIFY2(near(stored.pixelColor(0, 0), Qt::red, 0), qPrintable(describe(stored.pixelColor(0, 0))));
}

void TestWidgets::avatar_importErrorsKeepPreviousCopy()
{
    // Предишното копие (жълто) трябва да остане непокътнато след всеки неуспешен опит.
    const QString target = m_dir.filePath(u"errors/user.png"_s);
    QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
    QImage previous(20, 20, QImage::Format_RGB32);
    previous.fill(Qt::yellow);
    QVERIFY(previous.save(target));
    const QByteArray before = readFile(target);

    const QString missing = m_dir.filePath(u"липсва.png"_s);
    const QString notImage = m_dir.filePath(u"бележка.png"_s);
    QVERIFY(writeFile(notImage, "това не е картинка"));
    const QList<std::pair<QString, QString>> cases{
        {QString(), u"не е избран файл"_s},
        {missing, u"„%1“ не съществува"_s.arg(QDir::toNativeSeparators(missing))},
        {notImage, u"„%1“ не е картинка"_s.arg(QDir::toNativeSeparators(notImage))}};
    for (const auto &[source, expected] : cases) {
        QString error;
        QVERIFY(!Avatar::importFile(source, target, &error));
        QVERIFY2(error.contains(expected), qPrintable(error));
        QCOMPARE(readFile(target), before);
        QVERIFY(Avatar::readImage(source).isNull());
    }
    // Без предишно копие не остава и файл.
    const QString fresh = m_dir.filePath(u"fresh/bot.png"_s);
    QVERIFY(!Avatar::importFile(notImage, fresh));
    QVERIFY(!QFileInfo::exists(fresh));
}

void TestWidgets::avatar_exifOrientation()
{
    // 200×100: лявата половина е червена, дясната — синя. EXIF 6 = „завърти на 90° по часовника“, така
    // лявото отива горе: 100×200, червено горе и синьо долу. Без EXIF квадратът би бил червено | синьо.
    QImage halves(200, 100, QImage::Format_RGB32);
    halves.fill(Qt::blue);
    QPainter(&halves).fillRect(0, 0, 100, 100, Qt::red);
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(halves.save(&buffer, "JPEG", 95));
    buffer.close();
    const QString photo = m_dir.filePath(u"phone.jpg"_s);
    QVERIFY(writeFile(photo, withExifOrientation(jpeg, 6)));

    QString error;
    const QImage read = Avatar::readImage(photo, &error);
    QVERIFY2(!read.isNull(), qPrintable(error));
    QCOMPARE(read.size(), QSize(100, 200));
    QVERIFY2(near(read.pixelColor(50, 30), Qt::red, 40), qPrintable(describe(read.pixelColor(50, 30))));
    QVERIFY2(near(read.pixelColor(50, 170), Qt::blue, 40), qPrintable(describe(read.pixelColor(50, 170))));

    // Копието: квадратът от средата на завъртяната снимка — червено горе, синьо долу.
    const QString target = m_dir.filePath(u"exif/user.png"_s);
    QVERIFY2(Avatar::importFile(photo, target, &error), qPrintable(error));
    const QImage stored(target);
    QCOMPARE(stored.size(), QSize(100, 100));
    QVERIFY2(near(stored.pixelColor(50, 20), Qt::red, 40), qPrintable(describe(stored.pixelColor(50, 20))));
    QVERIFY2(near(stored.pixelColor(50, 80), Qt::blue, 40), qPrintable(describe(stored.pixelColor(50, 80))));
}

void TestWidgets::avatar_storageAndKeys()
{
    QCOMPARE(Avatar::roleKey(Avatar::Role::User), u"user"_s);
    QCOMPARE(Avatar::roleKey(Avatar::Role::Bot), u"bot"_s);
    QCOMPARE(Avatar::settingsKey(Avatar::Role::User), u"ui/avatar_user"_s);
    QCOMPARE(Avatar::settingsKey(Avatar::Role::Bot), u"ui/avatar_bot"_s);
    // Копията са в папката на конфигурацията, в подпапка avatars (в портативен режим — до .exe).
    const QString folder = QDir(AppConfig::configDirectory()).filePath(u"avatars"_s);
    QCOMPARE(Avatar::storageDirectory(), folder);
    QCOMPARE(Avatar::storagePath(Avatar::Role::User), QDir(folder).filePath(u"user.png"_s));
    QCOMPARE(Avatar::storagePath(Avatar::Role::Bot), QDir(folder).filePath(u"bot.png"_s));
    // Диалогът предлага само форматите, които Qt чете тук (WebP — само ако има плъгин).
    const QString filter = Avatar::fileDialogFilter();
    for (const QString &pattern : {u"*.png"_s, u"*.jpg"_s, u"*.jpeg"_s, u"*.gif"_s, u"*.bmp"_s})
        QVERIFY2(filter.contains(pattern), qPrintable(filter));
    QCOMPARE(filter.contains(u"*.webp"_s), QImageReader::supportedImageFormats().contains("webp"));
    QVERIFY2(Avatar::formatNames().startsWith(u"PNG, JPEG, GIF, BMP"_s), qPrintable(Avatar::formatNames()));
}

void TestWidgets::profile_cleanName()
{
    QCOMPARE(Avatar::nameSettingsKey(Avatar::Role::User), u"ui/user_name"_s);
    QCOMPARE(Avatar::nameSettingsKey(Avatar::Role::Bot), u"ui/bot_name"_s);
    QCOMPARE(Avatar::defaultBotName(), u"Тракиа-Бенд"_s);
    // Излишните интервали, новите редове и табулациите — един интервал; празно = без име.
    QCOMPARE(Avatar::cleanName(u"  Ивайло  "_s), u"Ивайло"_s);
    QCOMPARE(Avatar::cleanName(u"Ива\nМария\t Петрова\r\n"_s), u"Ива Мария Петрова"_s);
    QCOMPARE(Avatar::cleanName(QString()), QString());
    QCOMPARE(Avatar::cleanName(u" \n\t "_s), QString());
    // Маркерите на снимките (U+E000, U+E001) и другите частни знаци изчезват; управляващите и разделителите
    // на редове стават интервал.
    QCOMPARE(Avatar::cleanName(QChar(0xE000) + u"Орфей"_s + QChar(0xE001)), u"Орфей"_s);
    QCOMPARE(Avatar::cleanName(u"Ор"_s + QChar(0x07) + u"фей"_s), u"Ор фей"_s);
    QCOMPARE(Avatar::cleanName(u"Ред"_s + QChar(0x2028) + u"нов"_s), u"Ред нов"_s);
    // Markdown знаците остават (екранират се при показване) — името е както е написано.
    QCOMPARE(Avatar::cleanName(u"Ива *Звезда* [x]"_s), u"Ива *Звезда* [x]"_s);
    // До kMaxNameLength знака: без половин емоджи и без интервал в края.
    const QString longName = u"Александър"_s.repeated(5);
    QCOMPARE(Avatar::cleanName(longName), longName.left(Avatar::kMaxNameLength));
    QCOMPARE(Avatar::cleanName(u"а"_s.repeated(Avatar::kMaxNameLength - 1) + u"😀"_s),
             u"а"_s.repeated(Avatar::kMaxNameLength - 1));
    const QString fits = u"а"_s.repeated(Avatar::kMaxNameLength - 2) + u"😀"_s;  // точно 40 (емоджито е 2)
    QCOMPARE(Avatar::cleanName(fits), fits);
    QCOMPARE(Avatar::cleanName(u"а"_s.repeated(Avatar::kMaxNameLength - 1) + u" бв"_s),
             u"а"_s.repeated(Avatar::kMaxNameLength - 1));
}

// -------------------------------------------------------- ChatArchive ----

void TestWidgets::chat_escapeMarkdown()
{
    // Само знаците, които в средата на ред значат нещо — така имената остават четими и във файла.
    QCOMPARE(ChatArchive::escapeMarkdown(u"Тракиа-Бенд"_s), u"Тракиа-Бенд"_s);
    QCOMPARE(ChatArchive::escapeMarkdown(u"C++ & C# (2.0) — 100%!"_s), u"C++ & C# (2.0) — 100%!"_s);
    QCOMPARE(ChatArchive::escapeMarkdown(u"*Бот_1* [x](y) `код` ~~z~~ <b> a\\b"_s),
             u"\\*Бот\\_1\\* \\[x\\](y) \\`код\\` \\~\\~z\\~\\~ \\<b> a\\\\b"_s);

    // Екранираното се показва буквално — без удебеляване, курсив, подчертаване, връзка, код или зачертаване…
    const QString tricky = u"**Ива** *ло* _по_ [линк](адрес) `код` ~~не~~ <b>x</b> a\\b"_s;
    QTextDocument escaped;
    renderMarkdown(&escaped, ChatArchive::escapeMarkdown(tricky));
    QCOMPARE(escaped.toPlainText(), tricky);
    const Formats none = documentFormats(escaped);
    QVERIFY(!none.anchor);
    QVERIFY(!none.bold);
    QVERIFY(!none.italic);
    QVERIFY(!none.underline);
    QVERIFY(!none.code);
    QVERIFY(!none.strike);
    // …а без екраниране същият текст става формат (проверка на самата проверка).
    QTextDocument raw;
    renderMarkdown(&raw, tricky);
    const Formats all = documentFormats(raw);
    QVERIFY(all.anchor);
    QVERIFY(all.bold);
    QVERIFY(all.italic);
    QVERIFY(all.underline);
    QVERIFY(all.code);
    QVERIFY(all.strike);
}

void TestWidgets::chat_title()
{
    // Първият непразен ред на въпроса, без излишни интервали.
    QCOMPARE(ChatArchive::title(u"\n  \n  Какво   е ACID?  \nВтори ред"_s), u"Какво е ACID?"_s);
    QCOMPARE(ChatArchive::title(u" \n\t "_s), QString());
    // Дълъг въпрос: до kMaxTitleLength знака с „…“, по възможност в края на дума.
    const QString longQuestion =
        u"Обясни разликата между оптимистично и песимистично заключване в базите данни с примери"_s;
    const QString cut = ChatArchive::title(longQuestion);
    QCOMPARE(cut, u"Обясни разликата между оптимистично и песимистично…"_s);
    QVERIFY(cut.size() <= ChatArchive::kMaxTitleLength);
    // Без интервали — твърдо отрязване; емоджи на границата не се разделя на половина.
    QCOMPARE(ChatArchive::title(u"а"_s.repeated(80)), QString(u"а"_s.repeated(ChatArchive::kMaxTitleLength - 1) + u'…'));
    QCOMPARE(ChatArchive::title(u"а"_s.repeated(58) + u"😀бвгд"_s), QString(u"а"_s.repeated(58) + u'…'));
}

void TestWidgets::chat_fileName()
{
    const QDateTime at(QDate(2026, 12, 8), QTime(21, 30, 45));
    QCOMPARE(ChatArchive::fileName(at, u"Готини ли са от SoftUni?"_s), u"2026-12-08 21-30 Готини ли са от SoftUni.md"_s);
    // Знаците, забранени в имената на файлове (\ / : * ? " < > |), стават интервали.
    QCOMPARE(ChatArchive::fileName(at, u"C:\\Windows/System32 *.dll <x> | \"y\""_s),
             u"2026-12-08 21-30 C Windows System32 .dll x y.md"_s);
    // Точки и интервали в края (Windows не ги позволява), табулации, нови редове, частни и управляващи знаци.
    QCOMPARE(ChatArchive::fileName(at, u"А после...?"_s), u"2026-12-08 21-30 А после.md"_s);
    QCOMPARE(ChatArchive::fileName(at, u"\n\nВтори\tред\nтрети"_s), u"2026-12-08 21-30 Втори ред.md"_s);
    QCOMPARE(ChatArchive::fileName(at, QChar(0xE000) + u"Здра"_s + QChar(0x01) + u"вей"_s),
             u"2026-12-08 21-30 Здра вей.md"_s);
    // Празен въпрос или само забранени знаци и точки — „Чат“.
    QCOMPARE(ChatArchive::fileName(at, QString()), u"2026-12-08 21-30 Чат.md"_s);
    QCOMPARE(ChatArchive::fileName(at, u"???"_s), u"2026-12-08 21-30 Чат.md"_s);
    QCOMPARE(ChatArchive::fileName(at, u" ... "_s), u"2026-12-08 21-30 Чат.md"_s);
    // Дълъг въпрос — съкратен като заглавието.
    QCOMPARE(ChatArchive::fileName(
                 at, u"Обясни разликата между оптимистично и песимистично заключване в базите данни с примери"_s),
             u"2026-12-08 21-30 Обясни разликата между оптимистично и песимистично….md"_s);
}

void TestWidgets::chat_markdown()
{
    ChatArchive::Chat chat;
    chat.app = u"Тракиа-Бенд"_s;
    chat.userName = u"Ива *Звезда*"_s;
    chat.botName = u"Орфей_2 [бот]"_s;
    chat.provider = u"OpenRouter"_s;
    chat.startedAt = QDateTime(QDate(2026, 12, 8), QTime(21, 30, 10));
    ChatArchive::Turn first;
    first.askedAt = chat.startedAt;
    first.answeredAt = QDateTime(QDate(2026, 12, 8), QTime(21, 31, 2));
    first.question = u"Какво е ACID?\r\n\r\nДай и пример."_s;
    first.answer = u"\nACID са четири гаранции.\n\n- атомарност\n- изолация\n\n"_s;
    first.sources = u"**Уеб източници:**\n\n1. [Уикипедия](https://bg.wikipedia.org/wiki/ACID)"_s;
    first.note = u"Сглобен отговор · 3 от 9 абзаца от W1, подредени от Judge · $0.0089"_s;
    // Judge отхвърли всичко (празен отговор), а отговорът дойде след полунощ — и датата при часа.
    ChatArchive::Turn second;
    second.askedAt = QDateTime(QDate(2026, 12, 8), QTime(23, 59, 30));
    second.answeredAt = QDateTime(QDate(2026, 12, 9), QTime(0, 1, 5));
    second.question = u"А сега?"_s;
    chat.turns = {first, second};

    const QString expected = u"# Какво е ACID?\n"
                             "\n"
                             "*Тракиа-Бенд · 8 декември 2026 г. · OpenRouter · 2 въпроса*\n"
                             "\n"
                             "---\n"
                             "\n"
                             "**Ива \\*Звезда\\*** · 21:30\n"
                             "\n"
                             "> Какво е ACID?\n"
                             ">\n"
                             "> Дай и пример.\n"
                             "\n"
                             "**Орфей\\_2 \\[бот\\]** · 21:31\n"
                             "\n"
                             "ACID са четири гаранции.\n"
                             "\n"
                             "- атомарност\n"
                             "- изолация\n"
                             "\n"
                             "**Уеб източници:**\n"
                             "\n"
                             "1. [Уикипедия](https://bg.wikipedia.org/wiki/ACID)\n"
                             "\n"
                             "*Сглобен отговор · 3 от 9 абзаца от W1, подредени от Judge · $0.0089*\n"
                             "\n"
                             "---\n"
                             "\n"
                             "**Ива \\*Звезда\\*** · 23:59\n"
                             "\n"
                             "> А сега?\n"
                             "\n"
                             "**Орфей\\_2 \\[бот\\]** · 9.12 00:01\n"
                             "\n"
                             "_Няма надежден отговор._\n"_s;
    QCOMPARE(ChatArchive::toMarkdown(chat), expected);

    // Показан като Markdown: заглавие H1, имената — буквално и удебелени, връзката към източника — връзка.
    QTextDocument document;
    renderMarkdown(&document, expected);
    QCOMPARE(document.firstBlock().text(), u"Какво е ACID?"_s);
    QCOMPARE(document.firstBlock().blockFormat().headingLevel(), 1);
    const QString plain = document.toPlainText();
    for (const QString &line : {u"Тракиа-Бенд · 8 декември 2026 г. · OpenRouter · 2 въпроса"_s,
                                u"Ива *Звезда* · 21:30"_s, u"Орфей_2 [бот] · 21:31"_s, u"Орфей_2 [бот] · 9.12 00:01"_s,
                                u"Няма надежден отговор."_s})
        QVERIFY2(plain.contains(line), qPrintable(line + u"\n---\n"_s + plain));
    for (const QString &name : {u"Ива *Звезда*"_s, u"Орфей_2 [бот]"_s}) {
        const QTextCursor found = document.find(name);
        QVERIFY2(!found.isNull() && found.charFormat().fontWeight() >= QFont::Bold, qPrintable(name));
        QVERIFY(!found.charFormat().isAnchor());
    }
    QVERIFY(document.find(u"Уикипедия"_s).charFormat().isAnchor());
}

void TestWidgets::chat_markdownEdgeCases()
{
    // Без име на потребителя — „Въпрос“; без име на бота — без неговия ред; без часове, дата и доставчик.
    ChatArchive::Chat chat;
    chat.app = u"Тракиа-Бенд"_s;
    ChatArchive::Turn turn;
    turn.question = u"Какво значи #"_s;
    turn.answer = u"Знакът „диез“."_s;
    chat.turns = {turn};
    const QString markdown = ChatArchive::toMarkdown(chat);
    QCOMPARE(markdown, u"# Какво значи \\#\n\n*Тракиа-Бенд · 1 въпрос*\n\n---\n\n**Въпрос**\n\n> Какво значи #\n\n"
                       "Знакът „диез“.\n"_s);
    // „#“ в края на заглавието не изчезва при показване (иначе е затваряща последователност).
    QTextDocument document;
    renderMarkdown(&document, markdown);
    QCOMPARE(document.firstBlock().text(), u"Какво значи #"_s);
    // „C#“ (без интервал преди „#“) не се пипа; останалото от въпроса е markdown, както в прозореца.
    chat.turns.first().question = u"Какво е C#? *Важно*"_s;
    QVERIFY(ChatArchive::toMarkdown(chat).startsWith(u"# Какво е C#? *Важно*\n"_s));
    // Празен чат — „Чат“ и „0 въпроса“.
    QCOMPARE(ChatArchive::toMarkdown(ChatArchive::Chat{}), u"# Чат\n\n*0 въпроса*\n"_s);
}

void TestWidgets::chat_paths()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = dir.filePath(u"Тракиа-Бенд/Чатове"_s);
    const QString name = u"2026-12-08 21-30 Какво е ACID.md"_s;
    const QString first = QDir(folder).filePath(name);
    // Свободно име — както е (папката може още да я няма).
    QCOMPARE(ChatArchive::uniquePath(folder, name), first);
    QVERIFY(QDir().mkpath(folder));
    QVERIFY(writeFile(first, "x"));
    // Своят файл се презаписва; чужд със същото име — „ (2)“, „ (3)“…
    QCOMPARE(ChatArchive::uniquePath(folder, name, first), first);
    const QString second = QDir(folder).filePath(u"2026-12-08 21-30 Какво е ACID (2).md"_s);
    QCOMPARE(ChatArchive::uniquePath(folder, name), second);
    QVERIFY(writeFile(second, "x"));
    QCOMPARE(ChatArchive::uniquePath(folder, name), QDir(folder).filePath(u"2026-12-08 21-30 Какво е ACID (3).md"_s));
    QCOMPARE(ChatArchive::uniquePath(folder, name, second), second);
    // „%1“ във въпроса остава текст (не се замества при сглобяването на „ (2)“).
    const QString percent = u"2026-12-08 21-30 100%1 и %2.md"_s;
    QVERIFY(writeFile(QDir(folder).filePath(percent), "x"));
    QCOMPARE(ChatArchive::uniquePath(folder, percent), QDir(folder).filePath(u"2026-12-08 21-30 100%1 и %2 (2).md"_s));

    // samePath: абсолютните пътища след „..“ и „.“; под Windows — без значение главни/малки букви и „\“.
    QVERIFY(ChatArchive::samePath(first, folder + u"/../Чатове/./"_s + name));
#ifdef Q_OS_WIN
    QVERIFY(ChatArchive::samePath(first.toUpper(), QDir::toNativeSeparators(first)));
#endif
    QVERIFY(!ChatArchive::samePath(first, second));
    QVERIFY(!ChatArchive::samePath(first, QString()));
    QVERIFY(!ChatArchive::samePath(QString(), QString()));
}

void TestWidgets::chat_save()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Липсващите папки се създават; текстът е UTF-8 без BOM.
    const QString path = dir.filePath(u"Тракиа-Бенд/Чатове/2026-12-08 21-30 Здравей.md"_s);
    const QString text = u"# Здравей\n\nКирилица, „кавички“ и емоджи 😀 ✓\n"_s;
    QString error = u"старо"_s;
    QVERIFY2(ChatArchive::save(path, text, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(readFile(path), text.toUtf8());
    // Своят файл се презаписва, без временни файлове след себе си.
    QVERIFY2(ChatArchive::save(path, u"нов текст\n"_s, &error), qPrintable(error));
    QCOMPARE(readFile(path), u"нов текст\n"_s.toUtf8());
    QCOMPARE(QDir(QFileInfo(path).absolutePath()).entryList(QDir::Files | QDir::Hidden),
             QStringList{QFileInfo(path).fileName()});

    // Папката не може да се създаде (пътят минава през файл): false, причината е с пътя, а файлът е непокътнат.
    const QString blocked = QDir(path).filePath(u"вътре/чат.md"_s);
    QVERIFY(!ChatArchive::save(blocked, text, &error));
    QVERIFY2(error.startsWith(u"папката „"_s) && error.contains(u"не може да се създаде"_s), qPrintable(error));
    QVERIFY2(error.contains(QDir::toNativeSeparators(QFileInfo(blocked).absolutePath())), qPrintable(error));
    QCOMPARE(readFile(path), u"нов текст\n"_s.toUtf8());
    QVERIFY(!ChatArchive::save(blocked, text));  // и без *error

    // На мястото на файла има папка: не може да се запише.
    const QString folderInTheWay = dir.filePath(u"Тракиа-Бенд/Чатове/папка.md"_s);
    QVERIFY(QDir().mkpath(folderInTheWay));
    QVERIFY(!ChatArchive::save(folderInTheWay, text, &error));
    QVERIFY2(error.contains(u"не може да се запише"_s) && error.contains(QDir::toNativeSeparators(folderInTheWay)),
             qPrintable(error));
}

void TestWidgets::chat_defaultFolder()
{
    // Истинската папка: Документи/Тракиа-Бенд/Чатове (само се пресмята — нищо не се създава).
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QVERIFY(!documents.isEmpty());
    QStandardPaths::setTestModeEnabled(false);
    const QString real = ChatArchive::defaultFolder();
    QStandardPaths::setTestModeEnabled(true);
    QCOMPARE(real, QDir::cleanPath(QDir(documents).filePath(u"Тракиа-Бенд/Чатове"_s)));
    // В тестов режим — тестовата папка на приложението, за да не пишат тестовете в истинските документи.
    const QString test = ChatArchive::defaultFolder();
    QCOMPARE(test, QDir::cleanPath(QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
                                       .filePath(u"Тракиа-Бенд/Чатове"_s)));
    QVERIFY2(!test.startsWith(documents + u'/'), qPrintable(test));
}

// --------------------------------------------------- BackgroundWidget ----

void TestWidgets::background_dimKeys()
{
    using Dim = BackgroundWidget::Dim;
    for (const Dim dim : {Dim::Light, Dim::Medium, Dim::Strong})
        QVERIFY(BackgroundWidget::dimFromKey(BackgroundWidget::dimKey(dim)) == dim);
    QCOMPARE(BackgroundWidget::dimKey(Dim::Light), u"light"_s);
    QCOMPARE(BackgroundWidget::dimKey(Dim::Medium), u"medium"_s);
    QCOMPARE(BackgroundWidget::dimKey(Dim::Strong), u"strong"_s);
    QVERIFY(BackgroundWidget::dimFromKey(u"неясно"_s) == Dim::Medium);  // непознат ключ → средно
    QVERIFY(BackgroundWidget::dimFromKey(QString(), Dim::Strong) == Dim::Strong);

    // Слоят отгоре: слабо < средно < силно, но никога напълно плътен (картинката се вижда).
    const double light = BackgroundWidget::dimOpacity(Dim::Light);
    const double medium = BackgroundWidget::dimOpacity(Dim::Medium);
    const double strong = BackgroundWidget::dimOpacity(Dim::Strong);
    QVERIFY(0.0 < light && light < medium && medium < strong && strong < 1.0);

    BackgroundWidget widget;
    QVERIFY(widget.dim() == Dim::Medium);  // по подразбиране
    widget.setDim(Dim::Light);
    QVERIFY(widget.dim() == Dim::Light);
}

void TestWidgets::background_coverWithoutStretching()
{
    // Картинка 2:1 с червен кръг (радиус 40) в средата, върху бяло. В квадратен widget „cover“ я уголемява
    // ×3 (по височината) и изрязва краищата: кръгът става с радиус 120, а не елипса (при разтягане до
    // 300×300 хоризонталният радиус би бил само 60).
    QImage image(200, 100, QImage::Format_RGB32);
    image.fill(Qt::white);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::red);
        painter.drawEllipse(QPointF(100, 50), 40, 40);
    }
    const QString file = m_dir.filePath(u"circle.png"_s);
    QVERIFY(image.save(file));

    BackgroundWidget widget;
    widget.resize(300, 300);
    showHidden(&widget);
    QString error;
    QVERIFY2(widget.setImageFile(file, &error), qPrintable(error));
    QVERIFY(widget.hasImage() && !widget.isAnimated());
    QCOMPARE(widget.frameCount(), 1);
    QCOMPARE(widget.imagePath(), file);
    QCOMPARE(widget.scaledFrame().deviceIndependentSize().toSize(), QSize(300, 300));

    const QImage frame = widget.scaledFrame().toImage();
    const qreal dpr = frame.devicePixelRatio();
    const auto at = [&frame, dpr](qreal x, qreal y) { return frame.pixelColor((QPointF(x, y) * dpr).toPoint()); };
    for (const QPointF inside : {QPointF(150, 150), QPointF(250, 150), QPointF(150, 250), QPointF(60, 150)})
        QVERIFY2(near(at(inside.x(), inside.y()), Qt::red, 30), qPrintable(describe(at(inside.x(), inside.y()))));
    for (const QPointF outside : {QPointF(285, 150), QPointF(150, 285), QPointF(10, 10)})
        QVERIFY2(near(at(outside.x(), outside.y()), Qt::white, 30), qPrintable(describe(at(outside.x(), outside.y()))));

    // Размерът следва widget-а.
    widget.resize(200, 400);
    QCoreApplication::processEvents();
    QCOMPARE(widget.scaledFrame().deviceIndependentSize().toSize(), QSize(200, 400));
}

void TestWidgets::background_fileErrors()
{
    const QString textFile = m_dir.filePath(u"text.png"_s);
    QVERIFY(writeFile(textFile, "не е картинка"));
    // Подписът на PNG, после боклук. libpng пише за него ред „libpng error: … bad header“ в stderr —
    // това е очаквано.
    const QString brokenPng = m_dir.filePath(u"broken.png"_s);
    QVERIFY(writeFile(brokenPng, QByteArray("\x89PNG\r\n\x1a\n", 8) + QByteArray(64, 'x')));

    BackgroundWidget widget;
    const QList<std::pair<QString, QString>> cases{{QString(), u"не е избран файл"_s},
                                                   {m_dir.filePath(u"няма.png"_s), u"не съществува"_s},
                                                   {textFile, u"не е картинка"_s},
                                                   {brokenPng, u"не може да се прочете"_s}};
    for (const auto &[path, expected] : cases) {
        QString error;
        QVERIFY(!widget.setImageFile(path, &error));
        QVERIFY2(error.contains(expected), qPrintable(error));
        QVERIFY(!widget.hasImage());
        QVERIFY(widget.scaledFrame().isNull());
        QCOMPARE(widget.frameCount(), 0);
    }

    // Валидна картинка, после clearImage → отново празно.
    const QString png = m_dir.filePath(u"ok.png"_s);
    QVERIFY(stripes(QSize(30, 30)).save(png));
    QVERIFY(widget.setImageFile(png));
    QVERIFY(widget.hasImage());
    widget.clearImage();
    QVERIFY(!widget.hasImage());
    QVERIFY(widget.imagePath().isEmpty());
    QVERIFY(widget.scaledFrame().isNull());
}

void TestWidgets::background_gifPlaysAndPauses()
{
    const QString gif = m_dir.filePath(u"bg.gif"_s);
    QVERIFY(writeFile(gif, twoFrameGif()));
    QSet<QRgb> colors;  // преди widget-а: живее, докато той може да праща frameChanged
    BackgroundWidget widget;
    widget.resize(40, 40);
    QString error;
    QVERIFY2(widget.setImageFile(gif, &error), qPrintable(error));
    QVERIFY(widget.isAnimated());
    QCOMPARE(widget.frameCount(), 2);
    QVERIFY(!widget.isPlaying());  // скрит widget не анимира

    showHidden(&widget);
    QTRY_VERIFY(widget.isPlaying());
    // Кадрите се сменят: червено и синьо.
    connect(&widget, &BackgroundWidget::frameChanged, this, [&widget, &colors] {
        const QImage frame = widget.scaledFrame().toImage();
        colors.insert(frame.pixel(frame.width() / 2, frame.height() / 2) & 0xffffff);
    });
    QTRY_VERIFY_WITH_TIMEOUT(colors.contains(0xff0000) && colors.contains(0x0000ff), 3'000);

    // Скрит → пауза; отново показан → продължава.
    widget.hide();
    QVERIFY(!widget.isPlaying());
    widget.show();
    QVERIFY(widget.isPlaying());
}

// ----------------------------------------------------- PortraitButton ----

void TestWidgets::portrait_sizeHint()
{
    // Място за уголемяването при посочване (×1.07) и за пръстена (по 3 px от всяка страна) — както в
    // PortraitButton.cpp. Бутонът е квадратен и с фиксиран размер.
    constexpr qreal kHoverScale = 1.07;
    constexpr int kRing = 3;
    for (const int size : {40, 52, 64}) {
        PortraitButton button(u"Покажи източниците"_s, u":/icons/drinov.png"_s, size);
        QVERIFY(button.hasPortrait());
        QCOMPARE(button.portraitSize(), size);
        const int side = int(std::ceil(size * kHoverScale)) + 2 * kRing;
        QCOMPARE(button.sizeHint(), QSize(side, side));
        QCOMPARE(button.minimumSizeHint(), button.sizeHint());
        QCOMPARE(button.sizePolicy().horizontalPolicy(), QSizePolicy::Fixed);
        QCOMPARE(button.text(), u"Покажи източниците"_s);  // текстът остава за достъпността (екранни четци)
    }
    // Без картинка — обикновен бутон с текст.
    PortraitButton plain(u"Копирай"_s, u":/icons/няма-такава.png"_s, 52);
    QVERIFY(!plain.hasPortrait());
    const QPushButton reference(u"Копирай"_s);
    QCOMPARE(plain.sizeHint(), reference.sizeHint());
}

void TestWidgets::portrait_disabledIsGray()
{
    PortraitButton button(u"Копирай"_s, u":/icons/sofroniy.png"_s, 52);
    button.resize(button.sizeHint());
    const QImage enabled = renderOnly(&button);
    const int colorful = countPixels(enabled, isColorful);
    QVERIFY2(colorful > 50, qPrintable(u"цветни пиксели: %1"_s.arg(colorful)));  // портретът е цветен

    // Забранен: само сиви пиксели и полупрозрачен.
    button.setEnabled(false);
    const QImage disabled = renderOnly(&button);
    QCOMPARE(countPixels(disabled, isColorful), 0);
    QVERIFY(countPixels(disabled, [](const QColor &) { return true; }) > 50);
    QCOMPARE(countPixels(disabled, [](const QColor &color) { return color.alpha() > 140; }), 0);
}

void TestWidgets::portrait_checkedRing()
{
    // Включен превключвател („Покажи източниците“): пръстен в цвета на акцента около портрета.
    PortraitButton button(u"Покажи източниците"_s, u":/icons/drinov.png"_s, 52);
    button.setCheckable(true);
    button.resize(button.sizeHint());
    const QColor accent(0x81, 0x8c, 0xf8);
    const auto ring = [&accent](const QColor &color) { return color.alpha() > 200 && near(color, accent, 12); };
    const int off = countPixels(renderOnly(&button), ring);
    button.setChecked(true);
    const int on = countPixels(renderOnly(&button), ring);
    QVERIFY2(on > 40 && on > 4 * qMax(off, 1), qPrintable(u"пиксели на пръстена: %1 → %2"_s.arg(off).arg(on)));
}

void TestWidgets::portrait_bubble()
{
    QWidget window;
    window.resize(320, 240);
    auto *button = new PortraitButton(u"Копирай"_s, u":/icons/sofroniy.png"_s, 52, &window);
    button->setObjectName(u"copyButton"_s);
    button->resize(button->sizeHint());
    button->move(130, 120);
    showHidden(&window);

    // Балончето е дете на прозореца (над съседните елементи), не пречи на мишката и е над портрета.
    button->showBubble(u"Копирано"_s, 150);
    auto *bubble = window.findChild<QLabel *>(u"copyButtonBubble"_s);
    QVERIFY(bubble);
    QVERIFY(bubble->isVisible());
    QCOMPARE(bubble->text(), u"Копирано"_s);
    QCOMPARE(bubble->parentWidget(), &window);
    QVERIFY(bubble->testAttribute(Qt::WA_TransparentForMouseEvents));
    const int inset = (button->height() - button->portraitSize()) / 2;
    QVERIFY(bubble->geometry().bottom() < button->y() + inset);
    QVERIFY(qAbs(bubble->geometry().center().x() - button->geometry().center().x()) <= 1);
    QTRY_VERIFY(!bubble->isVisible());  // изчезва само

    // Без място отгоре — под портрета.
    button->move(130, 0);
    button->showBubble(u"Пак"_s, 150);
    QVERIFY(bubble->isVisible());
    QVERIFY(bubble->y() > button->y() + inset);
}

// ------------------------------------------------- CollapsibleSection ----

void TestWidgets::collapsible_toggle()
{
    CollapsibleSection section(u"Под капака"_s);
    auto *content = new QLabel(u"съдържание"_s);
    section.setContentWidget(content);
    showHidden(&section);
    auto *toggle = section.findChild<QToolButton *>(u"sectionToggle"_s);
    QVERIFY(toggle);
    QCOMPARE(toggle->text(), u"Под капака"_s);

    // По подразбиране е свит.
    QVERIFY(!section.isExpanded());
    QVERIFY(!content->isVisible());
    QCOMPARE(toggle->arrowType(), Qt::RightArrow);

    // setExpanded(true): съдържанието се показва, стрелката сочи надолу, сигналът идва веднъж.
    QSignalSpy spy(&section, &CollapsibleSection::expandedChanged);
    section.setExpanded(true);
    QVERIFY(section.isExpanded());
    QVERIFY(content->isVisible());
    QCOMPARE(toggle->arrowType(), Qt::DownArrow);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toBool(), true);

    // Щракване по заглавието → свива се.
    toggle->click();
    QVERIFY(!section.isExpanded());
    QVERIFY(!content->isVisible());
    QCOMPARE(toggle->arrowType(), Qt::RightArrow);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toBool(), false);

    section.setTitle(u"Още"_s);
    QCOMPARE(toggle->text(), u"Още"_s);
}

void TestWidgets::collapsible_replaceContent()
{
    CollapsibleSection section(u"Етапи"_s);
    QPointer<QLabel> old = new QLabel(u"старо"_s);
    section.setContentWidget(old);
    showHidden(&section);
    section.setExpanded(true);
    QVERIFY(old->isVisible());

    // Новото съдържание следва състоянието (разгънат → видимо), а старото се изтрива.
    auto *fresh = new QLabel(u"ново"_s);
    section.setContentWidget(fresh);
    QCOMPARE(fresh->parentWidget(), &section);
    QVERIFY(fresh->isVisible());
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(old.isNull());

    // Свит панел: новото съдържание е скрито.
    section.setExpanded(false);
    auto *hidden = new QLabel(u"скрито"_s);
    section.setContentWidget(hidden);
    QVERIFY(!hidden->isVisible());
}

// ------------------------------------------------------- GripSplitter ----

void TestWidgets::grip_handleLooksAndHighlights()
{
    // Дръжката: ивица с дебелина kHandleWidth през цялата ширина, курсор ↕ и подсказка. В средата — черта с
    // дължина kGripLength; встрани — само бледа линия; горе и долу — прозрачно (фонът се вижда).
    QWidget window;
    GripSplitter *splitter = addGripSplitter(&window, Qt::Vertical);
    splitter->setHandleToolTip(u"Плъзни"_s);
    showHidden(&window);
    auto *handle = qobject_cast<GripSplitterHandle *>(splitter->handle(1));
    QVERIFY(handle && handle->isVisible());
    QCOMPARE(handle->height(), GripSplitter::kHandleWidth);
    QCOMPARE(handle->width(), splitter->width());
    QCOMPARE(handle->cursor().shape(), Qt::SplitVCursor);
    QCOMPARE(handle->toolTip(), u"Плъзни"_s);
    QVERIFY(!handle->isActive());

    const QImage idle = renderOnly(handle);
    const qreal dpr = idle.devicePixelRatio();
    const QPoint middle(idle.width() / 2, idle.height() / 2);
    const QColor grip = idle.pixelColor(middle);
    QVERIFY2(grip.alpha() >= 160 && near(grip, GripSplitterHandle::idleColor(), 8), qPrintable(describe(grip)));
    const int length = solidRun(idle, Qt::Horizontal, middle.y());
    QVERIFY2(qAbs(length - GripSplitterHandle::kGripLength * dpr) <= 2, qPrintable(QString::number(length)));
    int side = 0;  // най-плътният пиксел в колона близо до левия край — само линията
    for (int y = 0; y < idle.height(); ++y)
        side = qMax(side, idle.pixelColor(2, y).alpha());
    QVERIFY2(side > 10 && side < 120, qPrintable(QString::number(side)));
    QCOMPARE(idle.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(idle.pixelColor(idle.width() - 1, idle.height() - 1).alpha(), 0);

    // Посочване: чертата е в цвета на акцента; след това — пак сива.
    QEnterEvent enter(QPointF(4, 4), QPointF(4, 4), QPointF(4, 4));
    QCoreApplication::sendEvent(handle, &enter);
    QVERIFY(handle->isActive());
    const QColor hot = renderOnly(handle).pixelColor(middle);
    QVERIFY2(hot.alpha() > 240 && near(hot, GripSplitterHandle::activeColor(), 8), qPrintable(describe(hot)));
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(handle, &leave);
    QVERIFY(!handle->isActive());
    QVERIFY(near(renderOnly(handle).pixelColor(middle), GripSplitterHandle::idleColor(), 8));

    // Подсказката важи и за дръжки, създадени по-късно, а смяната ѝ стига до всички.
    splitter->addWidget(new QLabel(u"трета част"_s));
    QVERIFY(qobject_cast<GripSplitterHandle *>(splitter->handle(2)));
    QCOMPARE(splitter->handle(2)->toolTip(), u"Плъзни"_s);
    splitter->setHandleToolTip(u"Друго"_s);
    QCOMPARE(handle->toolTip(), u"Друго"_s);
    QCOMPARE(splitter->handle(2)->toolTip(), u"Друго"_s);
}

void TestWidgets::grip_dragAndDoubleClick()
{
    // Влачене с 40 px надолу: горната част става по-висока точно с толкова, долната — по-ниска; докато е
    // натисната, дръжката е активна. Двоен клик → handleDoubleClicked(1), без да се мести нищо; с десния
    // бутон — нищо.
    QWidget window;
    GripSplitter *splitter = addGripSplitter(&window, Qt::Vertical);
    showHidden(&window);
    auto *handle = qobject_cast<GripSplitterHandle *>(splitter->handle(1));
    QVERIFY(handle);
    const QList<int> before = splitter->sizes();
    QVERIFY2(before.value(1) > 100, qPrintable(QString::number(before.value(1))));
    QSignalSpy moved(splitter, &QSplitter::splitterMoved);
    const QPoint grab = handle->rect().center();
    QTest::mousePress(handle, Qt::LeftButton, {}, grab);
    QVERIFY(handle->isActive());
    QTest::mouseMove(handle, grab + QPoint(0, 40));
    QTest::mouseRelease(handle, Qt::LeftButton, {}, grab + QPoint(0, 40));
    QVERIFY(!handle->isActive());
    QCOMPARE(splitter->sizes(), QList<int>({before.value(0) + 40, before.value(1) - 40}));
    QCOMPARE(moved.count(), 1);

    // QTest::mouseDClick праща само двойния клик — отпускането е отделно, както при истинската мишка.
    QSignalSpy doubleClicked(splitter, &GripSplitter::handleDoubleClicked);
    const QList<int> sizes = splitter->sizes();
    QTest::mouseDClick(handle, Qt::LeftButton, {}, grab);
    QTest::mouseRelease(handle, Qt::LeftButton, {}, grab);
    QCOMPARE(doubleClicked.count(), 1);
    QCOMPARE(doubleClicked.at(0).at(0).toInt(), 1);
    QCOMPARE(splitter->sizes(), sizes);
    QVERIFY(!handle->isActive());
    QTest::mouseDClick(handle, Qt::RightButton, {}, grab);
    QTest::mouseRelease(handle, Qt::RightButton, {}, grab);
    QCOMPARE(doubleClicked.count(), 1);
    QCOMPARE(splitter->sizes(), sizes);
}

void TestWidgets::grip_horizontal()
{
    // Хоризонтален плъзгач (частите са една до друга): дръжката е вертикална ивица с изправена черта и
    // курсор ↔.
    QWidget window;
    GripSplitter *splitter = addGripSplitter(&window, Qt::Horizontal);
    showHidden(&window);
    auto *handle = qobject_cast<GripSplitterHandle *>(splitter->handle(1));
    QVERIFY(handle);
    QCOMPARE(handle->width(), GripSplitter::kHandleWidth);
    QCOMPARE(handle->height(), splitter->height());
    QCOMPARE(handle->cursor().shape(), Qt::SplitHCursor);
    const QImage image = renderOnly(handle);
    const int length = solidRun(image, Qt::Vertical, image.width() / 2);
    QVERIFY2(qAbs(length - GripSplitterHandle::kGripLength * image.devicePixelRatio()) <= 2,
             qPrintable(QString::number(length)));
}

// ---------------------------------------------------------- QueryEdit ----

void TestWidgets::query_enterSendsShiftEnterNewLine()
{
    // Enter, Enter от цифровата клавиатура и Ctrl+Enter → sendRequested, без нов ред в полето.
    // Shift+Enter (и с цифровата клавиатура) → нов ред без сигнал: истински нов абзац, както досегашният
    // Enter, а не U+2028.
    QueryEdit edit;
    QSignalSpy sent(&edit, &QueryEdit::sendRequested);
    edit.setPlainText(u"Първи ред"_s);
    edit.moveCursor(QTextCursor::End);
    QTest::keyClick(&edit, Qt::Key_Return);
    QCOMPARE(sent.count(), 1);
    QTest::keyClick(&edit, Qt::Key_Enter, Qt::KeypadModifier);
    QCOMPARE(sent.count(), 2);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::ControlModifier);
    QTest::keyClick(&edit, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
    QCOMPARE(sent.count(), 4);
    QCOMPARE(edit.toPlainText(), u"Първи ред"_s);

    QTest::keyClick(&edit, Qt::Key_Return, Qt::ShiftModifier);
    edit.insertPlainText(u"втори"_s);
    QTest::keyClick(&edit, Qt::Key_Enter, Qt::ShiftModifier | Qt::KeypadModifier);
    edit.insertPlainText(u"трети"_s);
    QCOMPARE(sent.count(), 4);
    QCOMPARE(edit.toPlainText(), u"Първи ред\nвтори\nтрети"_s);
    QCOMPARE(edit.blockCount(), 3);
    QVERIFY(!edit.document()->toRawText().contains(QChar::LineSeparator));

    // Shift+Enter върху избран текст го заменя с нов ред — като Enter във всяко текстово поле.
    edit.moveCursor(QTextCursor::StartOfBlock, QTextCursor::KeepAnchor);
    QCOMPARE(edit.textCursor().selectedText(), u"трети"_s);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(edit.toPlainText(), u"Първи ред\nвтори\n\n"_s);

    // Задържан Enter (автоматично повторение) не праща отново и не пише.
    QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, u"\r"_s, true);
    QCoreApplication::sendEvent(&edit, &repeat);
    QCOMPARE(sent.count(), 4);
    QCOMPARE(edit.toPlainText(), u"Първи ред\nвтори\n\n"_s);

    // Отмяната (Ctrl+Z) връща новия ред от Shift+Enter — той е обикновена промяна в текста.
    QTest::keyClick(&edit, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(edit.toPlainText(), u"Първи ред\nвтори\nтрети"_s);
}

void TestWidgets::query_readOnlyAndOtherKeys()
{
    // Поле само за четене (докато тече заявка): нито Enter, нито Ctrl+Enter пращат, а Shift+Enter не пише.
    // Alt+Enter и Ctrl+Shift+Enter не правят нищо; другите клавиши пишат както в обикновено поле.
    QueryEdit edit;
    QSignalSpy sent(&edit, &QueryEdit::sendRequested);
    edit.setPlainText(u"Въпрос"_s);
    edit.moveCursor(QTextCursor::End);
    edit.setReadOnly(true);
    QTest::keyClick(&edit, Qt::Key_Return);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::ControlModifier);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(sent.count(), 0);
    QCOMPARE(edit.toPlainText(), u"Въпрос"_s);

    edit.setReadOnly(false);
    edit.moveCursor(QTextCursor::End);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::AltModifier);
    QTest::keyClick(&edit, Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(sent.count(), 0);
    QCOMPARE(edit.toPlainText(), u"Въпрос"_s);
    QTest::keyClicks(&edit, u" 2+2?"_s);
    QTest::keyClick(&edit, Qt::Key_Backspace);
    QCOMPARE(edit.toPlainText(), u"Въпрос 2+2"_s);
    QCOMPARE(sent.count(), 0);
}

QTEST_MAIN(TestWidgets)

#include "tst_widgets.moc"
