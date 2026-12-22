// Интеграционен тест на прозореца: истинският MainWindow срещу локален mock сървър.
// Проверява, че сигналите на OrchestratorEngine стигат до всички панели (отговор,
// индикатор за спестявания, „Под капака“, чипове на етапите).
//
// Прозорецът се „показва“ с Qt::WA_DontShowOnScreen — layout-ът и рисуването са истински,
// но нищо не се появява на екрана (извън Windows ctest задава и QT_QPA_PLATFORM=offscreen).
// Ако е зададена MOA_UI_SCREENSHOT_DIR=<папка>, записва снимки на прозореца за визуална проверка.

#include "AppConfig.h"
#include "Avatar.h"
#include "BackgroundWidget.h"
#include "ChatArchive.h"
#include "CollapsibleSection.h"
#include "GripSplitter.h"
#include "MainWindow.h"
#include "MockLlmServer.h"
#include "PortraitButton.h"
#include "Prompts.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFont>
#include <QGraphicsDropShadowEffect>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QNetworkProxy>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyleFactory>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest>

#include <cmath>

using namespace Qt::StringLiterals;

namespace {

ModelSpec spec(const QString &id, double inputPerM, double outputPerM)
{
    ModelSpec s;
    s.id = id;
    s.pricing = ModelPricing{inputPerM, outputPerM};
    return s;
}

QString systemPrompt(const QJsonObject &request)
{
    if (request.value("instructions"_L1).isString())  // Responses API (търсенето при Concentrate)
        return request.value("instructions"_L1).toString();
    const QJsonArray messages = request.value("messages"_L1).toArray();
    return messages.isEmpty() ? QString() : messages.first()["content"_L1].toString();
}

// Съобщението на потребителя: "input" (Responses API) или последното user съобщение (Chat Completions).
QString userText(const QJsonObject &request)
{
    if (request.value("input"_L1).isString())
        return request.value("input"_L1).toString();
    const QJsonArray messages = request.value("messages"_L1).toArray();
    for (qsizetype i = messages.size() - 1; i >= 0; --i) {
        if (messages.at(i)["role"_L1].toString() == "user"_L1)
            return messages.at(i)["content"_L1].toString();
    }
    return {};
}

// Надписът под заглавието: „<доставчик> · Workers: … · Judge: …“
QString modelsLabelText(const QWidget &window)
{
    for (const QLabel *label : window.findChildren<QLabel *>(u"subtitle"_s)) {
        if (label->text().contains(u" · Workers: "_s))
            return label->text();
    }
    return {};
}

// Реалистични отговори на трите роли (по 2 абзаца) → P1…P6.
const QString kFacts1 = u"Транзакцията е логическа единица работа в базата данни, която се изпълнява изцяло "
                        u"или изобщо не се изпълнява (атомарност). При грешка междинните промени се отменят с ROLLBACK."_s;
const QString kFacts2 = u"ACID описва четирите гаранции: атомарност, консистентност, изолация и дълготрайност. "
                        u"Нивото на изолация определя кои паралелни промени са видими за транзакцията."_s;
const QString kExample1 = u"Банков превод: дебитирането на сметка А и кредитирането на сметка Б се правят в една "
                          u"транзакция, така че при срив между двете операции парите не изчезват."_s;
const QString kExample2 = u"Онлайн поръчка: записът на поръчката и намаляването на наличността се потвърждават "
                          u"заедно с COMMIT; ако плащането бъде отказано, складът остава непроменен."_s;
const QString kRisk1 = u"Дългите транзакции държат заключвания и блокират други заявки; при обратен ред на "
                       u"заключване възникват deadlock-и, които СУБД прекъсва принудително."_s;
const QString kRisk2 = u"По-ниските нива на изолация повишават производителността, но допускат аномалии като "
                       u"non-repeatable read и phantom read."_s;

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

// Картинка за фон: преливане с няколко полупрозрачни кръга (за снимките).
QImage wallpaper(const QSize &size)
{
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    QLinearGradient gradient(0, 0, size.width(), size.height());
    gradient.setColorAt(0.0, QColor(0x31, 0x2e, 0x81));
    gradient.setColorAt(0.5, QColor(0x0f, 0x76, 0x6e));
    gradient.setColorAt(1.0, QColor(0xd9, 0x77, 0x06));
    painter.fillRect(image.rect(), gradient);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    const QList<std::pair<QPointF, double>> circles{{{0.2, 0.3}, 0.18}, {{0.75, 0.2}, 0.12}, {{0.6, 0.75}, 0.22}};
    for (const auto &[center, radius] : circles) {
        painter.setBrush(QColor(255, 255, 255, 46));
        painter.drawEllipse(QPointF(center.x() * size.width(), center.y() * size.height()), radius * size.width(),
                            radius * size.width());
    }
    return image;
}

// Профилна снимка за тестовете: цветен фон, светла „глава“ и „рамене“ — колкото да се вижда на снимките.
QImage face(const QSize &size, const QColor &color)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(color.lighter(170));
    const double side = qMin(size.width(), size.height());
    const QPointF center(size.width() / 2.0, size.height() / 2.0);
    painter.drawEllipse(center - QPointF(0, side * 0.1), side * 0.2, side * 0.2);
    painter.drawEllipse(QRectF(center.x() - side * 0.35, center.y() + side * 0.16, side * 0.7, side * 0.6));
    return image;
}

// Картинките в документа (имената на ресурсите) по реда им в текста.
QStringList documentImages(const QTextDocument *document)
{
    QStringList names;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (format.isImageFormat())
                names << format.toImageFormat().name();
        }
    }
    return names;
}

// Размерът (в логически пиксели), с който всяка картинка стои в текста.
QList<QSizeF> documentImageSizes(const QTextDocument *document)
{
    QList<QSizeF> sizes;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (format.isImageFormat())
                sizes << QSizeF(format.toImageFormat().width(), format.toImageFormat().height());
        }
    }
    return sizes;
}

QString readText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// Модалните диалози (exec()) в тестовете — без да се появяват на екрана: WA_DontShowOnScreen при Polish,
// т.е. преди първото показване (както прозореца в showHidden). Неочаквано съобщение (QMessageBox) се
// затваря само, за да не виси тестът, и се пази в messageBoxes() — тестът проверява, че няма такива.
class HiddenDialogs : public QObject
{
public:
    HiddenDialogs() { qApp->installEventFilter(this); }
    ~HiddenDialogs() override { qApp->removeEventFilter(this); }
    const QStringList &messageBoxes() const { return m_messageBoxes; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Polish || event->type() == QEvent::Show) {
            auto *dialog = qobject_cast<QDialog *>(watched);
            if (dialog && dialog->isWindow() && event->type() == QEvent::Polish)
                dialog->setAttribute(Qt::WA_DontShowOnScreen);
            if (auto *box = qobject_cast<QMessageBox *>(dialog); box && event->type() == QEvent::Show) {
                m_messageBoxes << box->text();
                QTimer::singleShot(0, box, &QDialog::reject);
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QStringList m_messageBoxes;
};

// trigger() отваря модален диалог (dialog.exec()) с име objectName: fill(dialog) се вика, щом диалогът се появи,
// после той се затваря с OK (accept) или Cancel. Връща дали диалогът се е появил. QVERIFY във fill само
// прекъсва fill — диалогът пак се затваря, тестът не виси.
template <typename Fill>
bool runModalDialog(QWidget *owner, const QString &objectName, QAction *trigger, bool accept, Fill fill)
{
    bool seen = false;
    int attempts = 0;
    QTimer timer;
    timer.setInterval(10);
    QObject::connect(&timer, &QTimer::timeout, owner, [&] {
        auto *dialog = owner->findChild<QDialog *>(objectName);
        if (!dialog || !dialog->isVisible()) {
            if (++attempts > 300)
                timer.stop();
            return;
        }
        timer.stop();
        seen = true;
        fill(dialog);
        if (accept)
            dialog->accept();
        else
            dialog->reject();
    });
    timer.start();
    trigger->trigger();
    timer.stop();
    return seen;
}

// Заявките към worker-ите (user съобщенията им) и към Judge от индекс from нататък.
QStringList workerMessages(const MockLlmServer &server, qsizetype from)
{
    QStringList messages;
    for (qsizetype i = from; i < server.requests().size(); ++i) {
        const QString model = server.requests().at(i).value("model"_L1).toString();
        if (model == "mock/facts-small"_L1 || model == "mock/examples-flash"_L1 || model == "mock/risks-flash"_L1)
            messages << userText(server.requests().at(i));
    }
    return messages;
}

QString judgeMessage(const MockLlmServer &server, qsizetype from)
{
    QString message;
    for (qsizetype i = from; i < server.requests().size(); ++i) {
        if (server.requests().at(i).value("model"_L1).toString() == "mock/judge-pro"_L1)
            message = userText(server.requests().at(i));
    }
    return message;
}

} // namespace

class TestUi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void fullRunUpdatesEveryPanel();
    void failedRunIsShownInAnswerPanel();
    void providerMenuSwitchesConfigAndKey();
    void webSearchSourcesAndRejection();
    void conversationContinuesUntilNewChat();
    void judgeMenuPinsReasoningModel();
    void routeChipGreetingAndWholeAnswers();
    void manualCategoryAndSearchModeMigration();
    void manualEffortMenu();
    void answerLengthMenu();
    void windowBackground();
    void profilePictures();
    void namesAndChats();
    void resizableQuestionAndAnswer();
    void enterSendsQuestion();

private:
    QString writeConfig(const QString &baseUrl, const QString &fileName);
    QString chatsFolder() const { return m_dir.filePath(u"chats"_s); }
    static void showHidden(QWidget *window);
    void saveScreenshot(QWidget *window, const QString &name);
    // „🌐 Търсене“, „🧠 Мислене“, „⚙ Опции“ и „Модели“ се помнят в QSettings — всеки тест започва от
    // подразбиращите се.
    static void clearSearchSettings();
    static void selectSearchMode(QComboBox *combo, const QString &mode);

    QTemporaryDir m_dir;
};

void TestUi::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    QStandardPaths::setTestModeEnabled(true);

    // QSettings (API ключове) → INI във временна папка, никога в регистъра на потребителя.
    QCoreApplication::setOrganizationName(u"MoALab-tests"_s);
    QCoreApplication::setApplicationName(u"tst_ui"_s);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir.path());
    qputenv("MOA_UI_TEST_KEY", "sk-test-ui");
    // Записаните чатове (след всеки отговор) — във временната папка; namesAndChats ползва своя и я връща.
    QSettings().setValue(u"chats/folder"_s, chatsFolder());

    // Същият вид като в main.cpp
    QApplication::setStyle(QStyleFactory::create(u"Fusion"_s));
    QFont font = QApplication::font();
    font.setPointSizeF(qMax(font.pointSizeF(), 10.0));
    QApplication::setFont(font);
}

QString TestUi::writeConfig(const QString &baseUrl, const QString &fileName)
{
    AppConfig cfg = AppConfig::builtInDefaults();
    cfg.provider.name = u"Mock"_s;
    cfg.provider.baseUrl = baseUrl;
    cfg.provider.apiKeyEnv = u"MOA_UI_TEST_KEY"_s;
    cfg.provider.extraHeaders = {};
    cfg.workers[0].model = spec(u"mock/facts-small"_s, 0.10, 0.40);
    cfg.workers[1].model = spec(u"mock/examples-flash"_s, 0.10, 0.40);
    cfg.workers[2].model = spec(u"mock/risks-flash"_s, 0.10, 0.40);
    cfg.judge = spec(u"mock/judge-pro"_s, 2.0, 10.0);
    cfg.checker.refreshOnStartup = false;  // без мрежа при старт
    // Тестовете за потока без рутер (въпросите са „Факти и обяснения“); рутерът — в routeChipAndGreeting.
    cfg.router.enabled = false;

    const QString path = m_dir.filePath(fileName);
    QString error;
    if (!cfg.saveFile(path, &error))
        qWarning("saveFile: %s", qPrintable(error));
    return path;
}

void TestUi::showHidden(QWidget *window)
{
    window->setAttribute(Qt::WA_DontShowOnScreen);
    window->show();
    QCoreApplication::processEvents();
}

void TestUi::clearSearchSettings()
{
    QSettings settings;
    settings.remove(u"ui/web_search_mode"_s);
    settings.remove(u"ui/web_search"_s);
    settings.remove(u"ui/options_open"_s);
    settings.remove(u"ui/models_open"_s);
    settings.remove(u"ui/effort_mode"_s);
    settings.remove(u"ui/stages_open"_s);
    settings.remove(u"ui/show_sources"_s);
    settings.remove(u"ui/answer_length"_s);
    settings.remove(u"ui/background_path"_s);
    settings.remove(u"ui/background_dim"_s);
    settings.remove(u"ui/avatar_user"_s);
    settings.remove(u"ui/avatar_bot"_s);
    settings.remove(u"ui/user_name"_s);
    settings.remove(u"ui/bot_name"_s);
    settings.remove(u"ui/share_user_name"_s);
    settings.remove(u"ui/query_height"_s);
    settings.remove(u"chats/autosave"_s);
}

void TestUi::selectSearchMode(QComboBox *combo, const QString &mode)
{
    const int index = combo->findData(mode);
    QVERIFY2(index >= 0, qPrintable(mode));
    combo->setCurrentIndex(index);
}

void TestUi::saveScreenshot(QWidget *window, const QString &name)
{
    const QString dir = qEnvironmentVariable("MOA_UI_SCREENSHOT_DIR");
    if (dir.isEmpty())
        return;
    QTest::qWait(50);  // оставяме layout-а да се успокои
    const QString file = QDir(dir).filePath(name);
    QVERIFY2(window->grab().save(file), qPrintable(file));
    qInfo("screenshot: %s", qPrintable(QDir::toNativeSeparators(file)));
}

void TestUi::fullRunUpdatesEveryPanel()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/facts-small"_L1)
            return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kFacts2, 160, 150)};
        if (model == "mock/examples-flash"_L1)
            return {200, MockLlmServer::chatCompletion(kExample1 + u"\n\n"_s + kExample2, 155, 140)};
        if (model == "mock/risks-flash"_L1)
            return {200, MockLlmServer::chatCompletion(kRisk1 + u"\n\n"_s + kRisk2, 150, 120)};
        // Judge: взема P1, P2, P3, P5 — отхвърля втория пример и втория риск.
        return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\", \"P5\"]}"_s, 700, 18)};
    });
    QVERIFY(server.start());

    MainWindow window(writeConfig(server.baseUrl(), u"ui_ok.json"_s));
    window.resize(1240, 900);
    showHidden(&window);

    auto *apiKeyButton = window.findChild<QPushButton *>(u"apiKeyButton"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *savings = window.findChild<QLabel *>(u"savingsValue"_s);
    auto *details = window.findChild<QLabel *>(u"savingsDetails"_s);
    auto *sources = window.findChild<PortraitButton *>(u"sourcesButton"_s);
    auto *section = window.findChild<CollapsibleSection *>(u"debugSection"_s);
    auto *tabs = window.findChild<QTabWidget *>(u"debugTabs"_s);
    auto *paragraphs = window.findChild<QTreeWidget *>(u"paragraphTree"_s);
    auto *calls = window.findChild<QTreeWidget *>(u"callsTree"_s);
    auto *judgeView = window.findChild<QPlainTextEdit *>(u"judgeView"_s);
    auto *judgeChip = window.findChild<QLabel *>(u"chipJudge"_s);
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *routeChip = window.findChild<QLabel *>(u"chipRoute"_s);
    auto *conversation = window.findChild<QLabel *>(u"conversationLabel"_s);
    auto *newChat = window.findChild<QPushButton *>(u"newChatButton"_s);
    QVERIFY(apiKeyButton && query && send && answer && savings && details && sources && section && tabs
            && paragraphs && calls && judgeView && judgeChip && searchChip && webSearch && routeChip && conversation
            && newChat);

    // Заглавието е само в заглавната лента — не се повтаря в прозореца; пътят до конфигурацията е само
    // в подсказката на „Конфигурация“, не в лентата за състоянието.
    QCOMPARE(window.windowTitle(), u"Тракиа-Бенд"_s);
    QVERIFY(!window.findChild<QLabel *>(u"title"_s));
    for (const QLabel *label : window.findChildren<QLabel *>())
        QVERIFY2(!label->text().contains(u"Тракиа-Бенд"_s), qPrintable(label->objectName()));
    // „Нов разговор“, „Покажи източниците“ и „Копирай“ са портрети (Вайценбаум, Марин Дринов, Софроний
    // Врачански): кръгли, с картинка от ресурсите; текстът остава за достъпността, подсказката казва какво
    // правят и в чия чест са. „Покажи източниците“ е превключвател, изключен в началото.
    auto *newChatPortrait = qobject_cast<PortraitButton *>(newChat);
    auto *copyPortrait = window.findChild<PortraitButton *>(u"copyButton"_s);
    QVERIFY(newChatPortrait && copyPortrait);
    for (const PortraitButton *portrait : {newChatPortrait, sources, copyPortrait}) {
        QVERIFY2(portrait->hasPortrait(), qPrintable(portrait->objectName()));
        QCOMPARE(portrait->width(), portrait->height());
        QVERIFY(portrait->width() >= portrait->portraitSize());
    }
    QCOMPARE(newChat->text(), u"Нов разговор"_s);
    QCOMPARE(sources->text(), u"Покажи източниците"_s);
    QCOMPARE(copyPortrait->text(), u"Копирай"_s);
    QVERIFY(sources->isCheckable() && !sources->isChecked() && sources->isEnabled());
    QVERIFY2(sources->toolTip().contains(u"Покажи източниците"_s) && sources->toolTip().contains(u"Марин Дринов"_s)
                 && sources->toolTip().contains(u"1879"_s)
                 && sources->toolTip().contains(u"Българска народна библиотека"_s),
             qPrintable(sources->toolTip()));
    QVERIFY2(newChat->toolTip().contains(u"Нов разговор"_s) && newChat->toolTip().contains(u"Вайценбаум"_s)
                 && newChat->toolTip().contains(u"ELIZA"_s),
             qPrintable(newChat->toolTip()));
    QVERIFY2(copyPortrait->toolTip().contains(u"Копирай"_s) && copyPortrait->toolTip().contains(u"Софроний Врачански"_s)
                 && copyPortrait->toolTip().contains(u"История славянобългарска"_s),
             qPrintable(copyPortrait->toolTip()));
    for (const QLabel *label : window.statusBar()->findChildren<QLabel *>())
        QVERIFY2(!label->text().contains(u"ui_ok.json"_s), qPrintable(label->text()));
    auto *configButton = window.findChild<QPushButton *>(u"configButton"_s);
    QVERIFY(configButton);
    QVERIFY2(configButton->toolTip().contains(u"ui_ok.json"_s), qPrintable(configButton->toolTip()));
    // „Изпрати“ свети; „Нов разговор“ — едва когато има разговор; „Копирай“ — само при посочване;
    // „Покажи източниците“ — при посочване и докато е включен.
    auto *sendGlow = qobject_cast<QGraphicsDropShadowEffect *>(send->graphicsEffect());
    auto *newChatGlow = qobject_cast<QGraphicsDropShadowEffect *>(newChat->graphicsEffect());
    auto *copyGlow = qobject_cast<QGraphicsDropShadowEffect *>(copyPortrait->graphicsEffect());
    auto *sourcesGlow = qobject_cast<QGraphicsDropShadowEffect *>(sources->graphicsEffect());
    QVERIFY(sendGlow && newChatGlow && copyGlow && sourcesGlow);
    QVERIFY(!sourcesGlow->isEnabled());
    QVERIFY(sendGlow->isEnabled());
    QVERIFY(!newChatGlow->isEnabled());
    QVERIFY(!copyGlow->isEnabled());
    // „Етапи и цена“: отворен по подразбиране; стрелката скрива чиповете и индикатора, изборът се помни.
    auto *stagesSection = window.findChild<CollapsibleSection *>(u"stagesSection"_s);
    QVERIFY(stagesSection && stagesSection->isExpanded());
    QVERIFY(routeChip->isVisible() && savings->isVisible());
    stagesSection->setExpanded(false);
    QVERIFY(!routeChip->isVisible() && !savings->isVisible());
    QCOMPARE(QSettings().value(u"ui/stages_open"_s).toBool(), false);
    stagesSection->setExpanded(true);
    QVERIFY(routeChip->isVisible() && savings->isVisible());
    QCOMPARE(QSettings().value(u"ui/stages_open"_s).toBool(), true);
    auto *optionsButton = window.findChild<QPushButton *>(u"optionsButton"_s);
    auto *optionsBar = window.findChild<QFrame *>(u"optionsBar"_s);
    auto *providerCombo = window.findChild<QComboBox *>(u"providerCombo"_s);
    auto *judgeCombo = window.findChild<QComboBox *>(u"judgeCombo"_s);
    auto *refreshButton = window.findChild<QPushButton *>(u"refreshButton"_s);
    auto *refreshHint = window.findChild<QLabel *>(u"refreshHint"_s);
    auto *modelsToggle = window.findChild<QToolButton *>(u"modelsToggle"_s);
    auto *modelsTree = window.findChild<QTreeWidget *>(u"modelsTree"_s);
    auto *answerTitle = window.findChild<QLabel *>(u"answerTitle"_s);
    auto *answerOrigin = window.findChild<QLabel *>(u"answerOrigin"_s);
    auto *savingsTitle = window.findChild<QLabel *>(u"cardTitle"_s);
    auto *log = window.findChild<QPlainTextEdit *>(u"logView"_s);
    QVERIFY(optionsButton && optionsBar && providerCombo && judgeCombo && refreshButton && refreshHint && modelsToggle
            && modelsTree && answerTitle && answerOrigin && savingsTitle && log);

    QCOMPARE(apiKeyButton->text(), u"API ключ ✓"_s);  // от MOA_UI_TEST_KEY
    QCOMPARE(savings->text(), u"—"_s);

    // „⚙ Опции“: доставчикът, ключът, конфигурацията, Judge и „Обнови моделите“ са скрити в лента, която
    // се отваря с бутона (и се помни).
    QVERIFY(!optionsButton->isChecked());
    QCOMPARE(optionsButton->text(), u"⚙ Опции ▾"_s);
    QVERIFY(!optionsBar->isVisibleTo(&window));
    for (QWidget *w : std::initializer_list<QWidget *>{providerCombo, apiKeyButton, judgeCombo, refreshButton})
        QVERIFY(optionsBar->isAncestorOf(w));
    QVERIFY2(refreshHint->text().contains(u"W1 Факти, W2 Примери, W3 Рискове и Judge"_s)
                 && refreshHint->text().contains(u"нямат свои модели"_s)
                 && refreshHint->text().contains(u"търсенето (🌐) — на W1"_s),
             qPrintable(refreshHint->text()));
    optionsButton->click();
    QVERIFY(optionsBar->isVisibleTo(&window));
    QCOMPARE(optionsButton->text(), u"⚙ Опции ▴"_s);
    QVERIFY(QSettings().value(u"ui/options_open"_s).toBool());
    saveScreenshot(&window, u"ui_options.png"_s);
    optionsButton->click();
    QVERIFY(!optionsBar->isVisibleTo(&window));
    QVERIFY(!QSettings().value(u"ui/options_open"_s).toBool());

    // „Модели“ (отворено по подразбиране): кой модел за какво е, цена и какви нива на мислене приема.
    QVERIFY(modelsToggle->isChecked());
    QVERIFY(modelsTree->isVisibleTo(&window));
    QCOMPARE(modelsTree->topLevelItemCount(), 4);
    QCOMPARE(modelsTree->topLevelItem(0)->text(0), u"W1 · Факти + търсене"_s);  // търси моделът на „Факти“
    QCOMPARE(modelsTree->topLevelItem(0)->text(1), u"mock/facts-small"_s);
    QCOMPARE(modelsTree->topLevelItem(0)->text(2), u"$0.1 / $0.4"_s);
    QCOMPARE(modelsTree->topLevelItem(0)->text(3), u"неизвестно"_s);  // няма reasoning_efforts във файла
    QCOMPARE(modelsTree->topLevelItem(0)->text(4), u"—"_s);
    QCOMPARE(modelsTree->topLevelItem(3)->text(0), u"Judge"_s);
    QCOMPARE(modelsTree->topLevelItem(3)->text(1), u"mock/judge-pro"_s);
    modelsToggle->click();
    QVERIFY(!modelsTree->isVisibleTo(&window));
    QVERIFY(!QSettings().value(u"ui/models_open"_s).toBool());
    modelsToggle->click();
    QVERIFY(modelsTree->isVisibleTo(&window));
    QCOMPARE(answerTitle->text(), u"Отговор"_s);
    QVERIFY(!answerOrigin->isVisibleTo(&window));
    QCOMPARE(routeChip->text(), u"🧭 Маршрут · изключен"_s);  // router.enabled: false
    // Тук — само трите worker-а и Judge; търсенето е в webSearchSourcesAndRejection.
    QCOMPARE(webSearch->currentData().toString(), u"auto"_s);
    QVERIFY(searchChip->isVisibleTo(&window));
    selectSearchMode(webSearch, u"never"_s);
    QVERIFY(!searchChip->isVisibleTo(&window));
    QVERIFY(!conversation->isVisibleTo(&window));
    QVERIFY(!newChat->isEnabled());

    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"ACID"_s), 10'000);

    // Заявки: 3 worker-а с техните системни промптове + Judge
    QCOMPARE(server.requests().size(), 4);
    for (const QJsonObject &req : server.requests()) {
        const QString model = req.value("model"_L1).toString();
        const QString system = systemPrompt(req);
        if (model == "mock/facts-small"_L1)
            QCOMPARE(system, Prompts::kWorkerFacts.toString());
        else if (model == "mock/examples-flash"_L1)
            QCOMPARE(system, Prompts::kWorkerExamples.toString());
        else if (model == "mock/risks-flash"_L1)
            QCOMPARE(system, Prompts::kWorkerRisks.toString());
        else
            QCOMPARE(system, Prompts::kJudge.toString());
    }
    for (const QByteArray &headers : server.requestHeaders())
        QVERIFY(headers.contains("Bearer sk-test-ui"));

    // Сглобеният отговор: само избраните абзаци, в реда на Judge
    const QString text = answer->toPlainText();
    const qsizetype a = text.indexOf(u"атомарност"_s);
    const qsizetype b = text.indexOf(u"ACID"_s);
    const qsizetype c = text.indexOf(u"Банков превод"_s);
    const qsizetype d = text.indexOf(u"deadlock"_s);
    QVERIFY2(a >= 0 && a < b && b < c && c < d, qPrintable(text));
    QVERIFY(!text.contains(u"Онлайн поръчка"_s));
    QVERIFY(!text.contains(u"phantom read"_s));
    // Като в чат: въпросът (цитат) над отговора; полето се изчиства за следващия въпрос.
    QVERIFY2(text.startsWith(u"Въпрос: Какво е транзакция в база данни?"_s), qPrintable(text));
    QVERIFY(answer->document()->firstBlock().blockFormat().hasProperty(QTextFormat::BlockQuoteLevel));
    QCOMPARE(answer->document()->blockCount(), 5);  // въпросът + 4 отделни абзаца…
    QVERIFY(answer->document()->lastBlock().blockFormat().bottomMargin() >= 10.0);  // …с отстъп между тях
    QVERIFY(query->toPlainText().isEmpty());
    QVERIFY(conversation->isVisibleTo(&window));
    QCOMPARE(conversation->text(), u"· разговор: 1 въпрос"_s);
    QVERIFY(newChat->isEnabled());

    // Индикатор за спестявания: оркестрацията е по-евтина, отколкото ако силният модел отговори сам
    QCOMPARE(savings->property("state").toString(), u"good"_s);
    QCOMPARE(savingsTitle->text(), u"РЕАЛНО СПЕСТЕНИ РАЗХОДИ"_s);
    QVERIFY2(savings->text().startsWith(u'$') && savings->text().contains(u'%'), qPrintable(savings->text()));
    QVERIFY2(details->text().contains(u"(4 заявки)"_s), qPrintable(details->text()));
    QVERIFY2(details->text().contains(u"За сравнение — ако judge-pro отговори сам"_s), qPrintable(details->text()));
    QVERIFY(!details->text().contains(u"Директно"_s));

    // Заглавието казва как е получен отговорът и от кои модели е — Judge само избира.
    QCOMPARE(answerTitle->text(), u"Сглобен отговор"_s);
    QVERIFY(answerOrigin->isVisibleTo(&window));
    QCOMPARE(answerOrigin->text(), u"· 4 от 6 абзаца от W1, W2, W3, подредени от Judge"_s);
    QVERIFY2(answerOrigin->toolTip().contains(u"W2 mock/examples-flash"_s)
                 && answerOrigin->toolTip().contains(u"само избира и подрежда"_s),
             qPrintable(answerOrigin->toolTip()));
    // Логът: откъде е отговорът и цената срещу силния модел, ако би отговорил сам.
    const QString logText = log->toPlainText();
    QVERIFY2(logText.contains(u"отговорът е сглобен от 4 абзаца на W1 mock/facts-small, W2 mock/examples-flash, "
                              u"W3 mock/risks-flash — избрани и подредени от Judge mock/judge-pro"_s),
             qPrintable(logText));
    QVERIFY2(logText.contains(u"(4 заявки) срещу $"_s) && logText.contains(u"ако mock/judge-pro отговори сам → спестени $"_s),
             qPrintable(logText));
    // „Модели“: с какво ниво е отговорил всеки (тук — без поле за мислене в заявката).
    QCOMPARE(modelsTree->topLevelItem(0)->text(4), u"по подразбиране"_s);
    QCOMPARE(modelsTree->topLevelItem(3)->text(4), u"по подразбиране"_s);

    // Чипове на етапите
    for (int i = 1; i <= 3; ++i) {
        auto *chip = window.findChild<QLabel *>(u"chipW%1"_s.arg(i));
        QVERIFY(chip);
        QVERIFY2(chip->text().contains(u'✓'), qPrintable(chip->text()));
        QCOMPARE(chip->property("state").toString(), u"ok"_s);
    }
    QVERIFY2(judgeChip->text().startsWith(u"Judge ✓ 4 от 6"_s), qPrintable(judgeChip->text()));

    // „Под капака“: избраните първи (в реда на отговора), после отхвърлените
    QCOMPARE(paragraphs->topLevelItemCount(), 6);
    const QStringList expectedOrder{u"P1"_s, u"P2"_s, u"P3"_s, u"P5"_s, u"P4"_s, u"P6"_s};
    for (int i = 0; i < 6; ++i) {
        const QTreeWidgetItem *item = paragraphs->topLevelItem(i);
        QCOMPARE(item->text(0), expectedOrder.at(i));
        QCOMPARE(item->text(1).startsWith(u'✓'), i < 4);
        QVERIFY2(!item->text(3).startsWith(u'~'), "токените са от usage, не са оценка");
    }
    QVERIFY(paragraphs->topLevelItem(3)->text(2).startsWith(u"W3 Рискове"_s));
    QCOMPARE(calls->topLevelItemCount(), 6);  // 3 worker-а + Judge + общо + базова линия
    QCOMPARE(calls->topLevelItem(5)->text(0), u"Сравнение: ако отговори сам"_s);
    QVERIFY(calls->topLevelItem(5)->toolTip(0).contains(u"отговорът не е от него"_s));
    QVERIFY(judgeView->toPlainText().contains(u"selected_ids"_s));
    // След първия отговор има разговор: „Нов разговор“ е разрешен и свети; „Копирай“ е разрешен, но
    // свети едва при посочване.
    QVERIFY(newChat->isEnabled());
    QVERIFY(newChatGlow->isEnabled());
    QVERIFY(copyPortrait->isEnabled());
    QVERIFY(!copyGlow->isEnabled());

    saveScreenshot(&window, u"ui_answer.png"_s);

    // Балончето „Копирано“ над „Копирай“ (copyAnswer го показва). Тук го викаме направо: щракването
    // би записало в истинския клипборд на Windows.
    copyPortrait->showBubble(u"Копирано"_s, 300);
    auto *bubble = window.findChild<QLabel *>(u"copyButtonBubble"_s);
    QVERIFY(bubble && bubble->isVisible());
    QCOMPARE(bubble->text(), u"Копирано"_s);
    const QRect copyRect(copyPortrait->mapTo(&window, QPoint(0, 0)), copyPortrait->size());
    QVERIFY2(bubble->geometry().bottom() < copyRect.center().y() - copyPortrait->portraitSize() / 2,
             "балончето е над портрета");
    // Центрирано над бутона, но не излиза от прозореца („Копирай“ е до десния ръб).
    QVERIFY2(bubble->geometry().left() <= copyRect.center().x() && bubble->geometry().right() >= copyRect.center().x()
                 && bubble->geometry().left() >= 0 && bubble->geometry().right() < window.width(),
             qPrintable(u"балонче %1,%2 %3×%4; бутон %5,%6 %7×%8; прозорец %9"_s.arg(bubble->x()).arg(bubble->y())
                            .arg(bubble->width()).arg(bubble->height()).arg(copyRect.x()).arg(copyRect.y())
                            .arg(copyRect.width()).arg(copyRect.height()).arg(window.width())));
    saveScreenshot(&window, u"ui_copied.png"_s);
    QTRY_VERIFY_WITH_TIMEOUT(!bubble->isVisible(), 3'000);
    // Посочване: „Копирай“ светва (и портретът леко нараства); при излизане изгасва.
    QEnterEvent enter(QPointF(10, 10), QPointF(10, 10), QPointF(10, 10));
    QApplication::sendEvent(copyPortrait, &enter);
    QVERIFY(copyGlow->isEnabled());
    QTest::qWait(200);  // анимацията на посочването
    saveScreenshot(&window, u"ui_copy_hover.png"_s);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(copyPortrait, &leave);
    QVERIFY(!copyGlow->isEnabled());

    // „Покажи източниците“ (портретът на Дринов): под отговора — уеб връзките, без етикети „P1 · W3“ над
    // абзаците (произходът е в „Под капака“ и в заглавието). Тук не е търсено („Никога“), затова — бележка
    // как да има връзки. Включен — свети, с балонче, изборът се помни; второ щракване го изключва.
    QVERIFY(!answer->toPlainText().contains(u"уеб източници"_s, Qt::CaseInsensitive));
    sources->click();
    QVERIFY(sources->isChecked());
    QVERIFY(QSettings().value(u"ui/show_sources"_s).toBool());
    const QString shown = answer->toPlainText();
    QVERIFY2(shown.contains(u"Няма уеб източници — този отговор е без търсене в интернет. За връзки избери "
                            u"„🌐 Търсене: Винаги“."_s),
             qPrintable(shown));
    QVERIFY2(shown.indexOf(u"Няма уеб източници"_s) > shown.indexOf(u"deadlock"_s), "бележката е под отговора");
    QVERIFY(!shown.contains(u"P5 · W3"_s) && !shown.contains(u"P1 · "_s));
    QCOMPARE(answer->document()->blockCount(), 6);  // въпросът + 4 абзаца + бележката
    QVERIFY(sourcesGlow->isEnabled());
    auto *sourcesBubble = window.findChild<QLabel *>(u"sourcesButtonBubble"_s);
    QVERIFY(sourcesBubble && sourcesBubble->isVisible());
    QCOMPARE(sourcesBubble->text(), u"Източници: показани"_s);
    saveScreenshot(&window, u"ui_sources.png"_s);
    sources->click();
    QVERIFY(!sources->isChecked());
    QVERIFY(!QSettings().value(u"ui/show_sources"_s).toBool());
    QVERIFY(!answer->toPlainText().contains(u"уеб източници"_s, Qt::CaseInsensitive));
    QCOMPARE(answer->document()->blockCount(), 5);
    QVERIFY(!sourcesGlow->isEnabled());
    QCOMPARE(sourcesBubble->text(), u"Източници: скрити"_s);

    section->setExpanded(true);
    QVERIFY(section->isExpanded());
    tabs->setCurrentWidget(paragraphs);
    saveScreenshot(&window, u"ui_paragraphs.png"_s);
    tabs->setCurrentWidget(calls);
    saveScreenshot(&window, u"ui_calls.png"_s);
}

void TestUi::failedRunIsShownInAnswerPanel()
{
    MockLlmServer server([](const QJsonObject &) -> MockLlmServer::Response {
        return {500, R"({"error":{"message":"upstream overloaded"}})"};
    });
    QVERIFY(server.start());

    MainWindow window(writeConfig(server.baseUrl(), u"ui_fail.json"_s));
    showHidden(&window);

    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *savings = window.findChild<QLabel *>(u"savingsValue"_s);
    QVERIFY(query && send && answer && savings);

    query->setPlainText(u"Въпрос"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && !answer->toPlainText().isEmpty(), 10'000);

    QVERIFY2(answer->toPlainText().contains(u"Заявката не беше изпълнена"_s), qPrintable(answer->toPlainText()));
    QVERIFY(answer->toPlainText().contains(u"upstream overloaded"_s));
    QCOMPARE(savings->text(), u"—"_s);
    for (int i = 1; i <= 3; ++i) {
        auto *chip = window.findChild<QLabel *>(u"chipW%1"_s.arg(i));
        QVERIFY(chip);
        QCOMPARE(chip->property("state").toString(), u"error"_s);
    }
    // Търсенето (включено по подразбиране) също се е провалило — worker-ите са опитали без факти.
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    QVERIFY(searchChip);
    QCOMPARE(searchChip->property("state").toString(), u"error"_s);
    QVERIFY2(searchChip->text().contains(u'✗'), qPrintable(searchChip->text()));
    QCOMPARE(server.requests().size(), 4);  // търсене + 3 worker-а; Judge не се вика без кандидат-абзаци
    QCOMPARE(query->toPlainText(), u"Въпрос"_s);  // неуспешният въпрос остава в полето за нов опит
}

void TestUi::providerMenuSwitchesConfigAndKey()
{
    int searches = 1;  // колко пъти „търси“ моделът за факти (Responses API на Concentrate)
    MockLlmServer server([&searches](const QJsonObject &body) -> MockLlmServer::Response {
        if (systemPrompt(body) == Prompts::kJudge.toString())
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\"]}"_s, 400, 14)};
        if (body.contains("input"_L1)) {
            return {200, MockLlmServer::responsesReply(kFacts1 + u"\n\n"_s + kRisk1, 1500, 90, searches,
                                                       searches > 0 ? QStringList{u"https://www.uefa.com/euro2028/draw/"_s}
                                                                    : QStringList{},
                                                       0.0009)};
        }
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kRisk1, 120, 90)};
    });
    QVERIFY(server.start());

    // Файлът на Concentrate в папката с конфигурации (тестов режим на QStandardPaths): истинският
    // вграден шаблон, но base_url → mock сървъра и без проверка на каталога при смяна (без мрежа).
    const AppConfig::ProviderPreset *preset = AppConfig::findPreset(u"concentrate"_s);
    QVERIFY(preset);
    const QString presetPath = AppConfig::presetConfigPath(*preset);
    const auto cleanup = qScopeGuard([presetPath] {
        QFile::remove(presetPath);
        QSettings settings;
        settings.remove(u"api_keys/127.0.0.1"_s);
        settings.remove(u"provider/preset"_s);
        clearSearchSettings();
    });
    AppConfig concentrate =
        AppConfig::fromJson(QJsonDocument::fromJson(AppConfig::presetTemplateJson(*preset)).object());
    QVERIFY(concentrate.router.enabled);  // шаблонът е с рутер; тук се проверява потокът без него
    concentrate.provider.baseUrl = server.baseUrl();
    concentrate.checker.refreshOnStartup = false;
    concentrate.router.enabled = false;
    QString error;
    QVERIFY2(concentrate.saveFile(presetPath, &error), qPrintable(error));

    // Ключът — както след диалога „API ключ…“ (QSettings, по хост); истинската променлива не участва.
    qunsetenv("CONCENTRATE_API_KEY");
    QSettings().setValue(u"api_keys/127.0.0.1"_s, u"sk-test-concentrate"_s);

    MainWindow window(writeConfig(server.baseUrl(), u"ui_switch.json"_s));
    showHidden(&window);

    auto *combo = window.findChild<QComboBox *>(u"providerCombo"_s);
    auto *apiKeyButton = window.findChild<QPushButton *>(u"apiKeyButton"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *sources = window.findChild<PortraitButton *>(u"sourcesButton"_s);
    QVERIFY(combo && apiKeyButton && query && send && answer && sources);

    // Файлът от --config (първи, избран) + трите готови доставчика
    QCOMPARE(combo->count(), 4);
    QCOMPARE(combo->currentIndex(), 0);
    QCOMPARE(combo->currentText(), u"Mock · ui_switch.json"_s);
    QStringList titles;
    for (int i = 1; i < combo->count(); ++i)
        titles << combo->itemText(i);
    QCOMPARE(titles, (QStringList{u"OpenRouter"_s, u"Concentrate"_s, u"Google AI Studio"_s}));
    QVERIFY2(apiKeyButton->toolTip().contains(u"MOA_UI_TEST_KEY"_s), qPrintable(apiKeyButton->toolTip()));

    // Избор на Concentrate: неговият файл, неговият ключ, запомнен за следващото стартиране
    combo->setCurrentIndex(combo->findText(u"Concentrate"_s));
    QCOMPARE(apiKeyButton->text(), u"API ключ ✓"_s);
    QCOMPARE(apiKeyButton->toolTip(), u"Ключ за Concentrate (127.0.0.1) — запазен локално"_s);
    QVERIFY2(modelsLabelText(window).startsWith(u"Concentrate · Workers: "_s), qPrintable(modelsLabelText(window)));
    QCOMPARE(AppConfig::rememberedPresetKey(), u"concentrate"_s);
    QCOMPARE(AppConfig::resolveConfigPath({u"MoAOrchestrator"_s}), presetPath);

    // Заявката е във формата на Concentrate и с неговия ключ
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QVERIFY(!combo->isEnabled());  // без смяна на доставчика по време на заявка
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && !answer->toPlainText().isEmpty(), 10'000);
    QVERIFY(combo->isEnabled());

    // Уеб търсенето (включено по подразбиране) е първата заявка и е по начина на Concentrate:
    // инструментът web_search в Responses API (web_search_options в Chat Completions не търси).
    QCOMPARE(server.requests().size(), 5);
    QStringList models;
    for (qsizetype i = 0; i < server.requests().size(); ++i) {
        const QJsonObject &req = server.requests().at(i);
        models << req.value("model"_L1).toString();
        QVERIFY(!req.contains("max_tokens"_L1));
        QCOMPARE(req["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
        const bool search = (i == 0);
        QCOMPARE(server.requestPaths().at(i), search ? QByteArray("/v1/responses") : QByteArray("/v1/chat/completions"));
        QVERIFY(req.contains(search ? "max_output_tokens"_L1 : "max_completion_tokens"_L1));
        QCOMPARE(req.contains("tools"_L1), search);
        QVERIFY(!req.contains("web_search_options"_L1));
        QVERIFY(!req.contains("plugins"_L1));
        // Worker-ите и Judge получават фактите, намерени от търсенето.
        if (!search)
            QVERIFY2(userText(req).contains(u"Факти от търсене в интернет"_s), qPrintable(userText(req)));
    }
    QCOMPARE(models.first(), concentrate.webSearchModel().id);  // търси моделът на „Факти“
    QVERIFY(!server.requests().first().contains("instructions"_L1));
    QStringList expectedModels{concentrate.webSearchModel().id, concentrate.judge.id};
    for (const WorkerSlot &slot : std::as_const(concentrate.workers))
        expectedModels << slot.model.id;
    models.sort();
    expectedModels.sort();
    QCOMPARE(models, expectedModels);
    for (const QByteArray &headers : server.requestHeaders())
        QVERIFY(headers.contains("Bearer sk-test-concentrate"));

    // Търсенето е станало: чипът „Търсене“ с броя източници, връзката под отговора и търсене в
    // базовата линия; worker-ите са писали с фактите.
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    auto *factsChip = window.findChild<QLabel *>(u"chipW1"_s);
    auto *details = window.findChild<QLabel *>(u"savingsDetails"_s);
    QVERIFY(searchChip && factsChip && details);
    QVERIFY(searchChip->isVisibleTo(&window));
    QVERIFY2(searchChip->text().startsWith(u"🌐 Търсене ✓"_s) && searchChip->text().endsWith(u"· 1 източник"_s),
             qPrintable(searchChip->text()));
    QCOMPARE(searchChip->property("state").toString(), u"ok"_s);
    QVERIFY2(searchChip->toolTip().contains(u"1 търсене"_s), qPrintable(searchChip->toolTip()));
    QCOMPARE(factsChip->property("state").toString(), u"ok"_s);
    QVERIFY(!factsChip->text().contains(u"🌐"_s));  // търси стъпката „Търсене“, не worker-ът
    QVERIFY2(factsChip->toolTip().contains(u"с фактите от търсенето"_s), qPrintable(factsChip->toolTip()));
    // Връзките — само с „Покажи източниците“ (по подразбиране е изключен).
    QVERIFY(!sources->isChecked());
    QVERIFY(!answer->toPlainText().contains(u"Уеб източници"_s));
    sources->click();
    QVERIFY2(answer->toPlainText().contains(u"Уеб източници"_s), qPrintable(answer->toPlainText()));
    QVERIFY2(details->text().contains(u"+ уеб търсене"_s), qPrintable(details->text()));

    // Моделът не е потърсил (0 търсения според доставчика): текстът му е по памет и не стига до
    // worker-ите; без източници и без цена за търсене в базовата линия.
    searches = 0;
    const qsizetype before = server.requests().size();
    query->setPlainText(u"А какво е deadlock?"_s);  // полето е празно след отговора, като в чат
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && searchChip->text().contains(u"не потърси"_s), 10'000);
    QCOMPARE(searchChip->property("state").toString(), u"warn"_s);
    QVERIFY2(searchChip->toolTip().contains(u"моделът не потърси"_s), qPrintable(searchChip->toolTip()));
    QCOMPARE(server.requests().size(), before + 5);
    for (qsizetype i = before + 1; i < server.requests().size(); ++i)
        QVERIFY(!userText(server.requests().at(i)).contains(u"Факти от търсене"_s));
    QVERIFY(!factsChip->toolTip().contains(u"с фактите от търсенето"_s));
    // Всеки ход пази своите връзки: предишният отговор — с тях, новият — с бележка защо няма.
    const QString both = answer->toPlainText();
    const QString latest = both.section(u"Въпрос: А какво е deadlock?"_s, 1);
    QVERIFY2(both.indexOf(u"Уеб източници"_s) >= 0 && both.indexOf(u"Уеб източници"_s) < both.indexOf(u"Въпрос: А какво е deadlock?"_s),
             qPrintable(both));
    QVERIFY2(!latest.contains(u"Уеб източници"_s) && latest.contains(u"търсенето беше поискано, но не даде факти"_s),
             qPrintable(latest));
    QVERIFY2(!details->text().contains(u"уеб търсене"_s), qPrintable(details->text()));
    saveScreenshot(&window, u"ui_concentrate_no_search.png"_s);

    // Обратно към файла от --config; той не е „доставчик“ и не се запомня
    combo->setCurrentIndex(0);
    QVERIFY2(modelsLabelText(window).startsWith(u"Mock · Workers: "_s), qPrintable(modelsLabelText(window)));
    QVERIFY2(apiKeyButton->toolTip().contains(u"MOA_UI_TEST_KEY"_s), qPrintable(apiKeyButton->toolTip()));
    QCOMPARE(AppConfig::rememberedPresetKey(), u"concentrate"_s);
}

void TestUi::webSearchSourcesAndRejection()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    bool reject = false;
    MockLlmServer server([&reject](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge-pro"_L1) {
            return {200, MockLlmServer::chatCompletion(reject ? u"{\"selected_ids\": []}"_s
                                                              : u"{\"selected_ids\": [\"P2\", \"P3\"]}"_s,
                                                       700, 12)};
        }
        if (model == "mock/facts-small"_L1) {
            const QByteArray reply = MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kFacts2, 900, 150);
            return {200, body.contains("plugins"_L1)
                             ? MockLlmServer::withCitations(reply, {{u"https://www.uefa.com/euro2028/draw/"_s, u"UEFA — жребий"_s},
                                                                    {u"https://bnr.bg/sport/euro2028"_s, QString()}})
                             : reply};
        }
        if (model == "mock/examples-flash"_L1)
            return {200, MockLlmServer::chatCompletion(kExample1, 155, 70)};
        return {200, MockLlmServer::chatCompletion(kRisk1, 150, 60)};
    });
    QVERIFY(server.start());

    // „Покажи източниците“ е бил включен при предишното пускане — изборът се помни.
    QSettings().setValue(u"ui/show_sources"_s, true);
    MainWindow window(writeConfig(server.baseUrl(), u"ui_search.json"_s));
    window.resize(1240, 900);
    showHidden(&window);

    auto *sources = window.findChild<PortraitButton *>(u"sourcesButton"_s);
    QVERIFY(sources && sources->isChecked());
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *copy = window.findChild<QPushButton *>(u"copyButton"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *savings = window.findChild<QLabel *>(u"savingsValue"_s);
    auto *details = window.findChild<QLabel *>(u"savingsDetails"_s);
    auto *calls = window.findChild<QTreeWidget *>(u"callsTree"_s);
    auto *searchView = window.findChild<QPlainTextEdit *>(u"searchView"_s);
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    auto *factsChip = window.findChild<QLabel *>(u"chipW1"_s);
    auto *judgeChip = window.findChild<QLabel *>(u"chipJudge"_s);
    auto *newChat = window.findChild<QPushButton *>(u"newChatButton"_s);
    auto *conversation = window.findChild<QLabel *>(u"conversationLabel"_s);
    QVERIFY(webSearch && query && send && copy && answer && savings && details && calls && searchView && searchChip
            && factsChip && judgeChip && newChat && conversation);

    // „Авто“ по подразбиране; конфигурацията (OpenRouter web плъгин) позволява търсене.
    QVERIFY(webSearch->isEnabled());
    QCOMPARE(webSearch->currentData().toString(), u"auto"_s);
    QVERIFY2(webSearch->toolTip().contains(u"„Факти и структура“"_s) && webSearch->toolTip().contains(u"Judge"_s)
                 && webSearch->toolTip().contains(u"Авто"_s),
             qPrintable(webSearch->toolTip()));
    QVERIFY(searchChip->isVisibleTo(&window));
    QCOMPARE(searchChip->text(), u"🌐 Търсене · W1"_s);  // моделът е в подсказката и в таблицата „Модели“
    QVERIFY2(searchChip->toolTip().startsWith(u"mock/facts-small"_s), qPrintable(searchChip->toolTip()));

    // 1) С търсене („Авто“: скорошна година във въпроса): първо една заявка с plugins (моделът на
    //    „Факти“), после трите worker-а и Judge с фактите; източниците — под отговора като връзки.
    query->setPlainText(u"Кога е жребият за Евро 2028?"_s);
    send->click();
    QVERIFY(!webSearch->isEnabled());  // не се сменя по време на заявка
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"ACID"_s), 10'000);
    QVERIFY(webSearch->isEnabled());
    QCOMPARE(server.requests().size(), 5);
    QCOMPARE(server.requests().first().value("model"_L1).toString(), u"mock/facts-small"_s);
    QVERIFY(server.requests().first().contains("plugins"_L1));
    for (qsizetype i = 1; i < server.requests().size(); ++i) {
        const QJsonObject &req = server.requests().at(i);
        QVERIFY(!req.contains("plugins"_L1));
        const QString user = userText(req);
        QVERIFY2(user.contains(u"Факти от търсене в интернет"_s) && user.contains(u"Транзакцията е логическа"_s),
                 qPrintable(user));
        QVERIFY(!user.contains(u"https://"_s));  // адресите на източниците не стигат до моделите
    }

    const QString text = answer->toPlainText();
    QVERIFY2(text.contains(u"ACID"_s) && text.contains(u"Банков превод"_s), qPrintable(text));
    QVERIFY2(text.contains(u"Уеб източници:"_s) && text.contains(u"UEFA — жребий"_s), qPrintable(text));
    QVERIFY2(text.indexOf(u"Уеб източници:"_s) > text.indexOf(u"Банков превод"_s), "връзките са под отговора");
    QVERIFY(text.contains(u"bnr.bg"_s));  // без заглавие → хостът
    const auto answerLinks = [answer] {
        QStringList links;
        for (QTextBlock block = answer->document()->begin(); block.isValid(); block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                if (it.fragment().charFormat().isAnchor())
                    links << it.fragment().charFormat().anchorHref();
            }
        }
        return links;
    };
    const QStringList expectedLinks{u"https://www.uefa.com/euro2028/draw/"_s, u"https://bnr.bg/sport/euro2028"_s};
    QCOMPARE(answerLinks(), expectedLinks);
    QVERIFY(!answer->openLinks());  // връзките се отварят само през проверката за http(s)
    // Изключен — без връзки (отговорът остава); включен пак — връзките се връщат.
    sources->click();
    QVERIFY(!answer->toPlainText().contains(u"Уеб източници"_s) && answerLinks().isEmpty());
    QVERIFY(answer->toPlainText().contains(u"Банков превод"_s));
    sources->click();
    QCOMPARE(answerLinks(), expectedLinks);

    QVERIFY2(searchChip->text().contains(u"· 2 източника"_s), qPrintable(searchChip->text()));
    QCOMPARE(searchChip->property("state").toString(), u"ok"_s);
    QVERIFY(!factsChip->text().contains(u"🌐"_s));
    QVERIFY(savings->text() != u"—"_s);
    // И директният отговор би търсил: търсенето е и в базовата линия.
    QVERIFY2(details->text().contains(u"+ уеб търсене $0.007"_s), qPrintable(details->text()));
    QVERIFY2(details->text().contains(u"(5 заявки)"_s), qPrintable(details->text()));
    // „Под капака“: търсенето е първият ред (с източниците), после W1–W3, Judge, общо и базова линия.
    QCOMPARE(calls->topLevelItemCount(), 7);
    QCOMPARE(calls->topLevelItem(0)->text(0), u"🌐 Търсене"_s);
    QVERIFY(calls->topLevelItem(0)->toolTip(0).contains(u"https://www.uefa.com/euro2028/draw/"_s));
    QVERIFY(calls->topLevelItem(1)->text(0).startsWith(u"W1"_s));
    QVERIFY(calls->topLevelItem(1)->toolTip(0).contains(u"с фактите от търсенето"_s));
    const QString searchText = searchView->toPlainText();
    QVERIFY2(searchText.contains(u"Фактите са подадени на трите worker-а и на Judge"_s), qPrintable(searchText));
    QVERIFY(searchText.contains(u"• https://bnr.bg/sport/euro2028"_s));
    QVERIFY(copy->isEnabled());
    saveScreenshot(&window, u"ui_web_sources.png"_s);
    auto *section = window.findChild<CollapsibleSection *>(u"debugSection"_s);
    auto *tabs = window.findChild<QTabWidget *>(u"debugTabs"_s);
    QVERIFY(section && tabs);
    section->setExpanded(true);
    tabs->setCurrentWidget(searchView);
    saveScreenshot(&window, u"ui_search_tab.png"_s);
    section->setExpanded(false);

    // 2) Judge отхвърля всичко: честно „няма надежден отговор“, без сравнение на цената.
    //    „Нов разговор“ — за да не остане отговорът от 1) над новия.
    newChat->click();
    QVERIFY(answer->toPlainText().isEmpty());
    reject = true;
    query->setPlainText(u"Кога е жребият за Евро 2028?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Няма надежден отговор"_s), 10'000);
    QVERIFY2(answer->toPlainText().contains(u"Дори с уеб търсене"_s), qPrintable(answer->toPlainText()));
    QVERIFY(!answer->toPlainText().contains(u"ACID"_s));  // отхвърлените абзаци не се показват
    QVERIFY(!answer->toPlainText().contains(u"Уеб източници"_s));
    QCOMPARE(savings->text(), u"—"_s);
    QVERIFY2(details->text().contains(u"Няма отговор"_s), qPrintable(details->text()));
    QVERIFY2(judgeChip->text().contains(u"няма надежден отговор"_s), qPrintable(judgeChip->text()));
    QCOMPARE(judgeChip->property("state").toString(), u"warn"_s);
    QVERIFY(!copy->isEnabled());
    auto *answerTitle = window.findChild<QLabel *>(u"answerTitle"_s);
    auto *answerOrigin = window.findChild<QLabel *>(u"answerOrigin"_s);
    QVERIFY(answerTitle && answerOrigin);
    QCOMPARE(answerTitle->text(), u"Отговор"_s);
    QVERIFY2(answerOrigin->text().contains(u"няма надежден"_s), qPrintable(answerOrigin->text()));
    saveScreenshot(&window, u"ui_rejected.png"_s);

    // 3) „Никога“ (и запомнено): без търсене, plugins и източници; разговорът продължава — предишният
    //    ход (без надежден отговор) е над новия.
    selectSearchMode(webSearch, u"never"_s);
    QCOMPARE(QSettings().value(u"ui/web_search_mode"_s).toString(), u"never"_s);
    QVERIFY(!searchChip->isVisibleTo(&window));
    reject = false;
    const qsizetype before = server.requests().size();
    query->setPlainText(u"А кой е домакин?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"ACID"_s), 10'000);
    QCOMPARE(server.requests().size(), before + 4);
    for (qsizetype i = before; i < server.requests().size(); ++i) {
        QVERIFY(!server.requests().at(i).contains("plugins"_L1));
        QVERIFY(!userText(server.requests().at(i)).contains(u"Факти от търсене"_s));
    }
    QVERIFY(!answer->toPlainText().contains(u"Уеб източници"_s));
    QVERIFY2(answer->toPlainText().contains(u"Няма надежден отговор."_s), qPrintable(answer->toPlainText()));
    // Без търсене: под новия отговор — бележка как да има връзки.
    QVERIFY2(answer->toPlainText().section(u"Въпрос: А кой е домакин?"_s, 1)
                 .contains(u"Няма уеб източници — този отговор е без търсене в интернет"_s),
             qPrintable(answer->toPlainText()));
    QCOMPARE(conversation->text(), u"· разговор: 2 въпроса"_s);
    QVERIFY(!details->text().contains(u"уеб търсене"_s));
    QVERIFY(!searchChip->isVisibleTo(&window));
    QCOMPARE(calls->topLevelItemCount(), 6);  // без ред „Търсене“

    // Доставчик без настроено търсене: превключвателят е забранен и обяснява защо.
    AppConfig noSearch = AppConfig::builtInDefaults();
    noSearch.provider.name = u"NoSearch"_s;
    noSearch.provider.baseUrl = server.baseUrl();
    noSearch.webSearch.params = {};
    noSearch.checker.refreshOnStartup = false;
    const QString noSearchPath = m_dir.filePath(u"ui_nosearch.json"_s);
    QString error;
    QVERIFY2(noSearch.saveFile(noSearchPath, &error), qPrintable(error));
    MainWindow other(noSearchPath);
    auto *otherCheck = other.findChild<QComboBox *>(u"webSearchCombo"_s);
    QVERIFY(otherCheck);
    QVERIFY(!otherCheck->isEnabled());
    QVERIFY2(otherCheck->toolTip().contains(u"няма настроено уеб търсене"_s), qPrintable(otherCheck->toolTip()));
    auto *otherSearchChip = other.findChild<QLabel *>(u"chipSearch"_s);
    QVERIFY(otherSearchChip);
    QVERIFY(!otherSearchChip->isVisibleTo(&other));
}

void TestUi::conversationContinuesUntilNewChat()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (systemPrompt(body) == Prompts::kJudge.toString())  // факт + пример
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P3\"]}"_s, 500, 12)};
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/facts-small"_L1)
            return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kFacts2, 160, 150)};
        if (model == "mock/examples-flash"_L1)
            return {200, MockLlmServer::chatCompletion(kExample1 + u"\n\n"_s + kExample2, 155, 140)};
        return {200, MockLlmServer::chatCompletion(kRisk1 + u"\n\n"_s + kRisk2, 150, 120)};
    });
    QVERIFY(server.start());

    MainWindow window(writeConfig(server.baseUrl(), u"ui_chat.json"_s));
    window.resize(1240, 900);
    showHidden(&window);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *conversation = window.findChild<QLabel *>(u"conversationLabel"_s);
    auto *newChat = window.findChild<QPushButton *>(u"newChatButton"_s);
    QVERIFY(webSearch && query && send && answer && conversation && newChat);
    selectSearchMode(webSearch, u"never"_s);  // само разговорът: 4 заявки на въпрос
    QVERIFY(!newChat->isEnabled());
    QVERIFY(!conversation->isVisibleTo(&window));

    // 1) Първият въпрос — без история; след отговора полето се изчиства, както в чат.
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && conversation->text() == u"· разговор: 1 въпрос"_s, 10'000);
    QCOMPARE(server.requests().size(), 4);
    for (const QJsonObject &req : server.requests())
        QVERIFY(!userText(req).contains(u"Разговорът досега"_s));
    QVERIFY(query->toPlainText().isEmpty());
    QVERIFY(conversation->isVisibleTo(&window));
    QVERIFY(newChat->isEnabled());

    // 2) Уточнение: всички модели получават предишния въпрос и отговор; прегледът е като чат.
    query->setPlainText(u"Напротив, дай пример с банков превод."_s);
    send->click();
    QVERIFY(!newChat->isEnabled());  // не по време на заявка
    QVERIFY2(answer->toPlainText().contains(u"Въпрос: Напротив, дай пример"_s), "въпросът се вижда веднага");
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && conversation->text() == u"· разговор: 2 въпроса"_s, 10'000);
    QCOMPARE(server.requests().size(), 8);
    for (qsizetype i = 4; i < 8; ++i) {
        const QString user = userText(server.requests().at(i));
        QVERIFY2(user.contains(u"Потребител: Какво е транзакция в база данни?\nАсистент: Транзакцията е логическа"_s),
                 qPrintable(user));
        QVERIFY(user.contains(u"продължение на разговора"_s));
        QVERIFY(user.contains(u"Напротив, дай пример с банков превод."_s));
    }
    const QString transcript = answer->toPlainText();
    const qsizetype first = transcript.indexOf(u"Въпрос: Какво е транзакция в база данни?"_s);
    const qsizetype second = transcript.indexOf(u"Въпрос: Напротив, дай пример с банков превод."_s);
    QVERIFY2(first >= 0 && first < second, qPrintable(transcript));
    QCOMPARE(transcript.count(u"Банков превод"_s), 2);  // и двата отговора са в прегледа
    QVERIFY(transcript.indexOf(u"Банков превод"_s) < second);
    saveScreenshot(&window, u"ui_conversation.png"_s);

    // 3) „Нов разговор“: прегледът и историята се изчистват; следващият въпрос е без контекст.
    newChat->click();
    QVERIFY(answer->toPlainText().isEmpty());
    QVERIFY(!conversation->isVisibleTo(&window));
    QVERIFY(!newChat->isEnabled());
    query->setPlainText(u"Какво е индекс в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && conversation->text() == u"· разговор: 1 въпрос"_s, 10'000);
    QCOMPARE(server.requests().size(), 12);
    for (qsizetype i = 8; i < 12; ++i)
        QVERIFY(!userText(server.requests().at(i)).contains(u"Разговорът досега"_s));
    QVERIFY(!answer->toPlainText().contains(u"Напротив"_s));
    QVERIFY(answer->toPlainText().startsWith(u"Въпрос: Какво е индекс в база данни?"_s));
}

void TestUi::judgeMenuPinsReasoningModel()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (systemPrompt(body) == Prompts::kJudge.toString())  // „мислещ“ Judge: 240 reasoning токена
            return {200, MockLlmServer::withReasoningTokens(
                             MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\"]}"_s, 700, 260), 240)};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kRisk1, 120, 90)};
    });
    QVERIFY(server.start());

    // Вариантите са от вградения шаблон (OpenRouter); mock сървърът отговаря на всеки модел.
    // recommendations — както след проверка, в която ModelChecker е избрал mock/judge-pro.
    const QString path = writeConfig(server.baseUrl(), u"ui_judge.json"_s);
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(path, &cfg, &error), qPrintable(error));
    cfg.recommendations = QJsonObject{{u"applied"_s, true},
                                      {u"judge"_s, QJsonObject{{u"model"_s, u"mock/judge-pro"_s},
                                                               {u"input_price_per_m"_s, 2.0},
                                                               {u"output_price_per_m"_s, 10.0}}}};
    QVERIFY2(cfg.saveFile(path, &error), qPrintable(error));

    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *combo = window.findChild<QComboBox *>(u"judgeCombo"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *details = window.findChild<QLabel *>(u"savingsDetails"_s);
    auto *judgeChip = window.findChild<QLabel *>(u"chipJudge"_s);
    auto *judgeView = window.findChild<QPlainTextEdit *>(u"judgeView"_s);
    QVERIFY(combo && query && send && answer && details && judgeChip && judgeView);

    // „Авто“ (изборът на ModelChecker) + вариантите; поисканите съдии са отбелязани като „мислещи“.
    QCOMPARE(combo->count(), 6);
    QCOMPARE(combo->currentIndex(), 0);
    QCOMPARE(combo->currentText(), u"Авто · judge-pro"_s);
    QVERIFY(combo->isEnabled());
    QCOMPARE(combo->itemText(1), u"Claude Sonnet 5 · $2 / $10"_s);
    QCOMPARE(combo->itemText(2), u"GPT-6.2 Sol · $2 / $10 · мисли"_s);
    QCOMPARE(combo->itemText(3), u"Gemini 4 Neon · $3 / $15 · мисли"_s);
    QCOMPARE(combo->itemText(4), u"Gemini 4 Carbon · $4 / $20 · мисли"_s);
    QCOMPARE(combo->itemText(5), u"Gemini Decision 2 · $0.1 / $0 · вероятности"_s);
    QVERIFY(combo->itemData(5, Qt::ToolTipRole).toString().contains(u"Decisions API"_s));
    const QString solTip = combo->itemData(2, Qt::ToolTipRole).toString();
    QVERIFY2(solTip.contains(u"openai/gpt-6.2-sol"_s) && solTip.contains(u"reasoning effort: low"_s)
                 && solTip.contains(u"max_tokens: 2000"_s),
             qPrintable(solTip));

    // Избор на GPT-6.2 Sol: записан веднага като „закачен“ (ModelChecker не го сменя).
    combo->setCurrentIndex(2);
    AppConfig saved;
    QVERIFY2(AppConfig::loadFile(path, &saved, &error), qPrintable(error));
    QCOMPARE(saved.judge.id, u"openai/gpt-6.2-sol"_s);
    QVERIFY(saved.judgePinned);
    QCOMPARE(saved.judge.maxTokensOverride, 2000);
    QCOMPARE(combo->currentIndex(), 2);
    QCOMPARE(combo->itemText(0), u"Авто · judge-pro"_s);  // към какво би се върнал „Авто“
    QVERIFY2(modelsLabelText(window).endsWith(u"Judge: gpt-6.2-sol"_s), qPrintable(modelsLabelText(window)));
    QVERIFY2(judgeChip->toolTip().contains(u"openai/gpt-6.2-sol"_s), qPrintable(judgeChip->toolTip()));
    auto *modelsTree = window.findChild<QTreeWidget *>(u"modelsTree"_s);
    QVERIFY(modelsTree);
    QCOMPARE(modelsTree->topLevelItem(3)->text(0), u"Judge · ръчно"_s);
    QCOMPARE(modelsTree->topLevelItem(3)->text(1), u"openai/gpt-6.2-sol"_s);
    QVERIFY2(modelsTree->topLevelItem(3)->text(3).endsWith(u"(обичайно low)"_s),
             qPrintable(modelsTree->topLevelItem(3)->text(3)));

    // Заявката към Judge: неговите max_tokens (място за reasoning) и най-ниското усилие.
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QVERIFY(!combo->isEnabled());  // без смяна на Judge по време на заявка
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && !answer->toPlainText().isEmpty(), 10'000);
    QVERIFY(combo->isEnabled());
    QJsonObject judgeRequest;
    for (const QJsonObject &req : server.requests()) {
        if (systemPrompt(req) == Prompts::kJudge.toString())
            judgeRequest = req;
    }
    QCOMPARE(judgeRequest.value("model"_L1).toString(), u"openai/gpt-6.2-sol"_s);
    QCOMPARE(judgeRequest.value("max_tokens"_L1).toInt(), 2000);
    QCOMPARE(judgeRequest["reasoning"_L1]["effort"_L1].toString(), u"low"_s);
    QVERIFY2(judgeChip->toolTip().contains(u"240 от тях reasoning"_s), qPrintable(judgeChip->toolTip()));
    QVERIFY2(judgeView->toPlainText().contains(u"от тях 240 reasoning"_s), qPrintable(judgeView->toPlainText()));
    QVERIFY2(details->toolTip().contains(u"240 reasoning токена"_s), qPrintable(details->toolTip()));
    // „Модели“: Judge е мислил на low и е изхарчил 240 reasoning токена.
    QCOMPARE(modelsTree->topLevelItem(3)->text(4), u"low · 240 reasoning токена"_s);
    saveScreenshot(&window, u"ui_judge_menu.png"_s);

    // „Авто“: обратно към последния избор на ModelChecker, без „закачане“.
    combo->setCurrentIndex(0);
    QVERIFY2(AppConfig::loadFile(path, &saved, &error), qPrintable(error));
    QCOMPARE(saved.judge.id, u"mock/judge-pro"_s);
    QVERIFY(!saved.judgePinned);
    QCOMPARE(saved.judge.maxTokensOverride, 0);
    QVERIFY2(modelsLabelText(window).endsWith(u"Judge: judge-pro"_s), qPrintable(modelsLabelText(window)));

    // Judge, вписан ръчно в конфигурацията (не е от менюто), е отделен избор.
    saved.judge = spec(u"vendor/custom-judge"_s, 1.0, 3.0);
    saved.judgePinned = true;
    const QString customPath = m_dir.filePath(u"ui_judge_custom.json"_s);
    QVERIFY2(saved.saveFile(customPath, &error), qPrintable(error));
    MainWindow custom(customPath);
    auto *customCombo = custom.findChild<QComboBox *>(u"judgeCombo"_s);
    QVERIFY(customCombo);
    QCOMPARE(customCombo->count(), 7);
    QCOMPARE(customCombo->currentText(), u"Ръчно · custom-judge"_s);
    QVERIFY(customCombo->isEnabled());

    // Без варианти (напр. Google AI Studio): менюто е забранено и обяснява защо.
    saved.judgeOptions.clear();
    const QString noOptionsPath = m_dir.filePath(u"ui_judge_none.json"_s);
    QVERIFY2(saved.saveFile(noOptionsPath, &error), qPrintable(error));
    MainWindow none(noOptionsPath);
    auto *noneCombo = none.findChild<QComboBox *>(u"judgeCombo"_s);
    QVERIFY(noneCombo);
    QVERIFY(!noneCombo->isEnabled());
    QVERIFY2(noneCombo->toolTip().contains(u"judge_options"_s), qPrintable(noneCombo->toolTip()));
}

void TestUi::routeChipGreetingAndWholeAnswers()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    // Цял отговор с код: празни редове, коментар и кратки редове в блока — нищо не се реже.
    const QString sqlAnswer = u"Заявката групира поръчките по месец:\n\n```sql\n-- продажби по месеци\n\nSELECT month,\n"
                              u"       SUM(total) AS revenue\nFROM orders\n\nGROUP BY month;\n```\n\n"
                              u"Индексът по колоната month ускорява групирането."_s;
    MockLlmServer server([&sqlAnswer](const QJsonObject &body) -> MockLlmServer::Response {
        if (body["response_format"_L1]["json_schema"_L1]["name"_L1].toString() == "question_route"_L1)
            return {200, MockLlmServer::chatCompletion(
                             u"{\"category\": \"code\", \"search\": false, \"difficulty\": 2}"_s, 320, 20)};
        if (systemPrompt(body) == Prompts::kJudge.toString())
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\"]}"_s, 900, 10)};
        if (!userText(body).contains(u"SQL"_s))  // поздравът
            return {200, MockLlmServer::chatCompletion(u"Здравей! С какво да помогна?"_s, 120, 12)};
        if (body.value("model"_L1).toString() == "mock/examples-flash"_L1)
            return {200, MockLlmServer::chatCompletion(sqlAnswer, 400, 200)};
        // Различни текстове: еднаквите отговори се сливат в един кандидат.
        return {200, MockLlmServer::chatCompletion(u"Използвай GROUP BY по месеца на поръчката (%1)."_s.arg(
                                                       body.value("model"_L1).toString()),
                                                   400, 30)};
    });
    QVERIFY(server.start());

    const QString path = writeConfig(server.baseUrl(), u"ui_route.json"_s);
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(path, &cfg, &error), qPrintable(error));
    cfg.router.enabled = true;
    QVERIFY2(cfg.saveFile(path, &error), qPrintable(error));

    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *routeChip = window.findChild<QLabel *>(u"chipRoute"_s);
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    auto *judgeChip = window.findChild<QLabel *>(u"chipJudge"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *calls = window.findChild<QTreeWidget *>(u"callsTree"_s);
    auto *paragraphs = window.findChild<QTreeWidget *>(u"paragraphTree"_s);
    QVERIFY(routeChip && searchChip && judgeChip && query && send && answer && calls && paragraphs);
    QList<QLabel *> workerChips;
    for (int i = 1; i <= 3; ++i) {
        workerChips << window.findChild<QLabel *>(u"chipW%1"_s.arg(i));
        QVERIFY(workerChips.last());
    }
    auto *answerTitle = window.findChild<QLabel *>(u"answerTitle"_s);
    auto *answerOrigin = window.findChild<QLabel *>(u"answerOrigin"_s);
    auto *modelsTree = window.findChild<QTreeWidget *>(u"modelsTree"_s);
    auto *savings = window.findChild<QLabel *>(u"savingsValue"_s);
    auto *savingsTitle = window.findChild<QLabel *>(u"cardTitle"_s);
    auto *log = window.findChild<QPlainTextEdit *>(u"logView"_s);
    QVERIFY(answerTitle && answerOrigin && modelsTree && savings && savingsTitle && log);
    QCOMPARE(routeChip->text(), u"🧭 Маршрут · W1"_s);  // рутерът е моделът на „Факти“
    QVERIFY2(routeChip->toolTip().startsWith(u"mock/facts-small"_s), qPrintable(routeChip->toolTip()));
    QCOMPARE(modelsTree->topLevelItem(0)->text(0), u"W1 · Факти + рутер, търсене"_s);

    // 1) „Здравей!“: локалното правило → един модел, без рутер, търсене и Judge; никакъв отказ.
    query->setPlainText(u"Здравей!"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"С какво да помогна"_s), 10'000);
    QCOMPARE(server.requests().size(), 1);
    const QJsonObject greeting = server.requests().first();
    QCOMPARE(greeting.value("model"_L1).toString(), u"mock/facts-small"_s);
    QCOMPARE(greeting["messages"_L1].toArray().size(), 1);  // без ролевия промпт
    QCOMPARE(greeting.value("max_tokens"_L1).toInt(), 200);
    QVERIFY(!answer->toPlainText().contains(u"Няма надежден отговор"_s));
    QCOMPARE(routeChip->text(), u"🧭 Разговор"_s);
    QCOMPARE(routeChip->property("state").toString(), u"ok"_s);
    QVERIFY2(routeChip->toolTip().contains(u"поздрав"_s), qPrintable(routeChip->toolTip()));
    QVERIFY2(workerChips.at(0)->text().startsWith(u"W1 · Разговор ✓"_s), qPrintable(workerChips.at(0)->text()));
    for (int i = 1; i <= 2; ++i) {
        QCOMPARE(workerChips.at(i)->text(), u"W%1 · —"_s.arg(i + 1));
        QCOMPARE(workerChips.at(i)->property("state").toString(), u"skipped"_s);
    }
    QCOMPARE(judgeChip->text(), u"Judge — не е нужен"_s);
    QCOMPARE(calls->topLevelItemCount(), 3);  // W1 + общо + базова линия
    QCOMPARE(calls->topLevelItem(0)->text(0), u"W1 · директен отговор"_s);
    QCOMPARE(answerTitle->text(), u"Директен отговор"_s);
    QCOMPARE(answerOrigin->text(), u"· W1 facts-small, без Judge"_s);
    QCOMPARE(modelsTree->topLevelItem(1)->text(4), u"не участва"_s);
    QCOMPARE(modelsTree->topLevelItem(3)->text(4), u"не е викан"_s);
    QVERIFY2(log->toPlainText().contains(u"отговорът е от W1 mock/facts-small — директно, без Judge"_s),
             qPrintable(log->toPlainText()));
    saveScreenshot(&window, u"ui_route_greeting.png"_s);

    // 2) SQL: рутерът → „Код“, трудност 2, без търсене; три цели отговора без ролевите промптове,
    //    с усилие low и място за reasoning; Judge избира един — блокът с кода е цял.
    query->setPlainText(u"Напиши SQL заявка за продажбите по месеци и обясни индекса."_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"GROUP BY month;"_s), 10'000);
    QCOMPARE(server.requests().size(), 6);  // поздрав + рутер + 3 отговора + Judge
    const QJsonObject router = server.requests().at(1);
    QCOMPARE(router["messages"_L1].toArray().size(), 1);
    QCOMPARE(router.value("max_tokens"_L1).toInt(), 150);
    QVERIFY2(userText(router).contains(u"Потребител: Здравей!"_s), "рутерът вижда предишния ход");
    int whole = 0;
    for (qsizetype i = 2; i < server.requests().size(); ++i) {
        const QJsonObject &req = server.requests().at(i);
        if (systemPrompt(req) == Prompts::kJudge.toString()) {
            const QString user = userText(req);
            QVERIFY2(user.contains(u"[P1]"_s) && user.contains(u"[P3]"_s) && user.contains(u"точно едно ID"_s),
                     qPrintable(user));
            continue;
        }
        ++whole;
        QCOMPARE(req["messages"_L1].toArray().size(), 1);
        QCOMPARE(req.value("max_tokens"_L1).toInt(), 1500 + 1024);
        QCOMPARE(req.value("reasoning_effort"_L1).toString(), u"low"_s);
        QVERIFY(!req.contains("plugins"_L1));
    }
    QCOMPARE(whole, 3);

    const QString text = answer->toPlainText();
    QVERIFY2(text.contains(u"-- продажби по месеци"_s) && text.contains(u"SUM(total) AS revenue"_s)
                 && text.contains(u"Индексът по колоната month"_s),
             qPrintable(text));
    QCOMPARE(routeChip->text(), u"🧭 Код · трудност 2"_s);
    QCOMPARE(routeChip->property("state").toString(), u"ok"_s);
    QVERIFY2(routeChip->toolTip().contains(u"Решено от: рутер"_s)
                 && routeChip->toolTip().contains(u"\"category\": \"code\""_s)
                 && routeChip->toolTip().contains(u"Усилие за мислене: low"_s),
             qPrintable(routeChip->toolTip()));
    QVERIFY(searchChip->isVisibleTo(&window));
    QCOMPARE(searchChip->text(), u"🌐 Без търсене"_s);
    QVERIFY2(searchChip->toolTip().contains(u"не е нужно според рутера"_s), qPrintable(searchChip->toolTip()));
    QVERIFY2(workerChips.at(1)->text().startsWith(u"W2 · Отговор ✓"_s), qPrintable(workerChips.at(1)->text()));
    QVERIFY2(workerChips.at(1)->toolTip().contains(u"мислене: low"_s), qPrintable(workerChips.at(1)->toolTip()));
    QVERIFY2(judgeChip->text().startsWith(u"Judge ✓ избра P2"_s), qPrintable(judgeChip->text()));

    // Отговорът е на W2 — Judge само го е избрал; логът казва същото.
    QCOMPARE(answerTitle->text(), u"Избран отговор"_s);
    QCOMPARE(answerOrigin->text(), u"· W2 examples-flash, избран от Judge"_s);
    QVERIFY2(answerOrigin->toolTip().contains(u"Judge mock/judge-pro само избира"_s), qPrintable(answerOrigin->toolTip()));
    const QString logText = log->toPlainText();
    QVERIFY2(logText.contains(u"отговорът е от W2 mock/examples-flash (P2) — избран от Judge mock/judge-pro"_s),
             qPrintable(logText));
    // Тук оркестрацията е по-скъпа: без „спестени −10%“ — заглавието и логът казват „по-скъпо“.
    QCOMPARE(savings->property("state").toString(), u"bad"_s);
    QCOMPARE(savingsTitle->text(), u"ОРКЕСТРАЦИЯТА Е ПО-СКЪПА С"_s);
    QVERIFY2(savings->text().startsWith(u'$') && !savings->text().contains(u'−') && !savings->text().contains(u'-'),
             qPrintable(savings->text()));
    QVERIFY2(logText.contains(u"ако mock/judge-pro отговори сам → по-скъпо с $"_s), qPrintable(logText));
    QVERIFY(!logText.contains(u"спестени -"_s));
    // „Модели“: трите модела са отговорили с усилието на „Код“ при трудност 2.
    for (int i = 0; i < 3; ++i)
        QCOMPARE(modelsTree->topLevelItem(i)->text(4), u"low"_s);

    QCOMPARE(paragraphs->topLevelItemCount(), 3);
    QCOMPARE(paragraphs->topLevelItem(0)->text(0), u"P2"_s);
    QCOMPARE(paragraphs->topLevelItem(0)->text(1), u"✓ избран"_s);
    QVERIFY(paragraphs->topLevelItem(0)->text(2).startsWith(u"W2 цял отговор"_s));
    QCOMPARE(paragraphs->topLevelItem(1)->text(1), u"✗ не е избран"_s);

    // Цената: рутерът е първият ред; W1–W3 като цели отговори; Judge избира отговор.
    QCOMPARE(calls->topLevelItemCount(), 7);
    QCOMPARE(calls->topLevelItem(0)->text(0), u"🧭 Рутер"_s);
    QVERIFY(calls->topLevelItem(0)->toolTip(0).contains(u"Не влиза в базовата линия"_s));
    QCOMPARE(calls->topLevelItem(1)->text(0), u"W1 · цял отговор"_s);
    QCOMPARE(calls->topLevelItem(4)->text(0), u"Judge (избор на отговор)"_s);
    saveScreenshot(&window, u"ui_route_code.png"_s);
    auto *section = window.findChild<CollapsibleSection *>(u"debugSection"_s);
    auto *tabs = window.findChild<QTabWidget *>(u"debugTabs"_s);
    QVERIFY(section && tabs);
    section->setExpanded(true);
    tabs->setCurrentWidget(calls);
    saveScreenshot(&window, u"ui_route_calls.png"_s);
}

void TestUi::manualCategoryAndSearchModeMigration()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (systemPrompt(body) == Prompts::kJudge.toString())
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 600, 10)};
        return {200, MockLlmServer::chatCompletion(u"Есента идва тихо, с мирис на дим и мокри листа. — "_s
                                                       + body.value("model"_L1).toString(),
                                                   200, 40)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_category.json"_s);

    // Старата отметка „🌐 Уеб търсене“ се превежда веднъж: изключена → „Никога“, включена → „Авто“.
    QSettings().setValue(u"ui/web_search"_s, false);
    {
        MainWindow window(path);
        auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
        QVERIFY(webSearch);
        QCOMPARE(webSearch->currentData().toString(), u"never"_s);
    }
    QCOMPARE(QSettings().value(u"ui/web_search_mode"_s).toString(), u"never"_s);
    QVERIFY(!QSettings().contains(u"ui/web_search"_s));
    clearSearchSettings();
    QSettings().setValue(u"ui/web_search"_s, true);

    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *category = window.findChild<QComboBox *>(u"categoryCombo"_s);
    auto *routeChip = window.findChild<QLabel *>(u"chipRoute"_s);
    auto *searchChip = window.findChild<QLabel *>(u"chipSearch"_s);
    auto *judgeChip = window.findChild<QLabel *>(u"chipJudge"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *calls = window.findChild<QTreeWidget *>(u"callsTree"_s);
    QVERIFY(webSearch && category && routeChip && searchChip && judgeChip && query && send && answer && calls);
    QCOMPARE(webSearch->currentData().toString(), u"auto"_s);
    QCOMPARE(QSettings().value(u"ui/web_search_mode"_s).toString(), u"auto"_s);
    QVERIFY(!QSettings().contains(u"ui/web_search"_s));

    // Видът: „Авто“ + шестте категории; ръчният избор се вижда в чипа още преди заявката.
    QCOMPARE(category->count(), 7);
    QCOMPARE(category->currentData().toString(), QString());
    category->setCurrentIndex(category->findData(u"writing"_s));
    QCOMPARE(routeChip->text(), u"🧭 Писане · ръчно"_s);

    // „Писане“ (search: never, без усилие) не пита рутера и не търси: три цели отговора без ролевите
    // промптове, с temperature и max_tokens от профила; Judge избира един.
    query->setPlainText(u"Напиши кратко стихотворение за есента."_s);
    send->click();
    QVERIFY(!category->isEnabled());
    QVERIFY(!webSearch->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Есента идва тихо"_s), 10'000);
    QVERIFY(category->isEnabled());
    QCOMPARE(server.requests().size(), 4);
    for (const QJsonObject &req : server.requests()) {
        if (systemPrompt(req) == Prompts::kJudge.toString())
            continue;
        QCOMPARE(req["messages"_L1].toArray().size(), 1);
        QCOMPARE(req.value("temperature"_L1).toDouble(), 0.8);
        QCOMPARE(req.value("max_tokens"_L1).toInt(), 1200);
        QVERIFY(!req.contains("reasoning_effort"_L1));
    }
    QCOMPARE(routeChip->text(), u"🧭 Писане · ръчно"_s);
    QCOMPARE(routeChip->property("state").toString(), u"ok"_s);
    QVERIFY2(routeChip->toolTip().contains(u"избрана ръчно"_s), qPrintable(routeChip->toolTip()));
    QCOMPARE(searchChip->text(), u"🌐 Без търсене"_s);
    QVERIFY2(searchChip->toolTip().contains(u"не е нужно за „Писане“"_s), qPrintable(searchChip->toolTip()));
    QVERIFY2(judgeChip->text().startsWith(u"Judge ✓ избра P1"_s), qPrintable(judgeChip->text()));
    QCOMPARE(calls->topLevelItemCount(), 6);  // без рутер: W1–W3 + Judge + общо + базова линия
    QCOMPARE(calls->topLevelItem(0)->text(0), u"W1 · цял отговор"_s);
    QCOMPARE(calls->topLevelItem(3)->text(0), u"Judge (избор на отговор)"_s);

    // Обратно на „Авто“: рутерът е изключен в тестовата конфигурация.
    category->setCurrentIndex(0);
    QCOMPARE(routeChip->text(), u"🧭 Маршрут · изключен"_s);
}

void TestUi::manualEffortMenu()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (systemPrompt(body) == Prompts::kJudge.toString())
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 600, 10)};
        const QByteArray reply = MockLlmServer::chatCompletion(
            u"```cpp\n// %1\nint main() { return 0; }\n```"_s.arg(body.value("model"_L1).toString()), 200, 400);
        // Модел, който е получил ниво, „мисли“: reasoning токените са част от изхода.
        return {200, body.contains("reasoning_effort"_L1) ? MockLlmServer::withReasoningTokens(reply, 320) : reply};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_effort.json"_s);
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(path, &cfg, &error), qPrintable(error));
    cfg.workers[2].model.reasoningKnown = true;  // W3 приема нивата на DeepSeek: medium → low
    cfg.workers[2].model.reasoningEfforts = {u"none"_s, u"low"_s, u"high"_s, u"max"_s};
    QVERIFY2(cfg.saveFile(path, &error), qPrintable(error));

    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *effort = window.findChild<QComboBox *>(u"effortCombo"_s);
    auto *category = window.findChild<QComboBox *>(u"categoryCombo"_s);
    auto *effortLabel = window.findChild<QLabel *>(u"effortLabel"_s);
    auto *models = window.findChild<QTreeWidget *>(u"modelsTree"_s);
    auto *routeChip = window.findChild<QLabel *>(u"chipRoute"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    QVERIFY(effort && category && effortLabel && models && routeChip && query && send && answer);

    // „Авто“ + четири нива; по подразбиране „Авто“ — нивата по вид от профилите.
    QCOMPARE(effort->count(), 5);
    QCOMPARE(effort->currentData().toString(), QString());
    QCOMPARE(effort->currentText(), u"🧠 Мислене: Авто"_s);
    const QString autoTip = effort->itemData(0, Qt::ToolTipRole).toString();
    QVERIFY2(autoTip.contains(u"Код none / low / medium · Математика low / medium / high"_s), qPrintable(autoTip));
    QVERIFY2(effort->toolTip().contains(u"Judge и рутерът не се променят"_s), qPrintable(effort->toolTip()));
    QVERIFY2(effortLabel->text().startsWith(u"Мислене по вид на въпроса"_s), qPrintable(effortLabel->text()));

    // Ръчно medium: запомня се и редът под таблицата казва, че важи за всички видове.
    effort->setCurrentIndex(effort->findData(u"medium"_s));
    QCOMPARE(QSettings().value(u"ui/effort_mode"_s).toString(), u"medium"_s);
    QVERIFY2(effortLabel->text().startsWith(u"Мислене: избрано ръчно — medium за всички worker-и"_s),
             qPrintable(effortLabel->text()));

    // „Код“ (иначе low при трудност 2) с ръчно medium: W1 и W2 — medium, W3 — най-близкото (low); Judge — без ниво.
    category->setCurrentIndex(category->findData(u"code"_s));
    query->setPlainText(u"Напиши празна функция main на C++."_s);
    send->click();
    QVERIFY(!effort->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"int main"_s), 10'000);
    QVERIFY(effort->isEnabled());
    QCOMPARE(server.requests().size(), 4);  // рутерът е изключен: 3 цели отговора + Judge
    for (const QJsonObject &req : server.requests()) {
        const QString model = req.value("model"_L1).toString();
        if (model == "mock/judge-pro"_L1) {
            QVERIFY(!req.contains("reasoning_effort"_L1));
        } else if (model == "mock/risks-flash"_L1) {
            QCOMPARE(req.value("reasoning_effort"_L1).toString(), u"low"_s);
            QCOMPARE(req.value("max_tokens"_L1).toInt(), 1500 + 1024);
        } else {
            QCOMPARE(req.value("reasoning_effort"_L1).toString(), u"medium"_s);
            QCOMPARE(req.value("max_tokens"_L1).toInt(), 1500 + 2048);
        }
    }

    // „Модели“ → „На последния въпрос“: изпратеното ниво, reasoning токените и че нивото е ръчно.
    QCOMPARE(models->topLevelItem(0)->text(4), u"medium · 320 reasoning токена"_s);
    QCOMPARE(models->topLevelItem(2)->text(4), u"low (избрано medium) · 320 reasoning токена"_s);
    const QString w3Tip = models->topLevelItem(2)->toolTip(4);
    QVERIFY2(w3Tip.contains(u"избрано ръчно"_s) && w3Tip.contains(u"не приема „medium“"_s)
                 && w3Tip.contains(u"320 reasoning токена (платени като изход)"_s),
             qPrintable(w3Tip));
    QCOMPARE(models->topLevelItem(3)->text(4), u"по подразбиране"_s);
    QVERIFY2(routeChip->toolTip().contains(u"Мислене: medium — избрано ръчно"_s), qPrintable(routeChip->toolTip()));
    saveScreenshot(&window, u"ui_effort.png"_s);

    // Нов прозорец чете запомненото ниво.
    {
        MainWindow other(path);
        auto *otherEffort = other.findChild<QComboBox *>(u"effortCombo"_s);
        QVERIFY(otherEffort);
        QCOMPARE(otherEffort->currentData().toString(), u"medium"_s);
    }

    // Обратно на „Авто“.
    effort->setCurrentIndex(0);
    QCOMPARE(QSettings().value(u"ui/effort_mode"_s).toString(), QString());
    QVERIFY2(effortLabel->text().startsWith(u"Мислене по вид на въпроса"_s), qPrintable(effortLabel->text()));
}

void TestUi::answerLengthMenu()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\"]}"_s, 600, 10)};
        // Различни отговори (еднаквите цели отговори се сливат в един и Judge не е нужен).
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1 + u"\n\n"_s + kRisk1
                                                       + u"\n\n(%1)"_s.arg(model),
                                                   200, 400)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_length.json"_s);
    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *length = window.findChild<QComboBox *>(u"lengthCombo"_s);
    auto *effort = window.findChild<QComboBox *>(u"effortCombo"_s);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *routeChip = window.findChild<QLabel *>(u"chipRoute"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    QVERIFY(length && effort && webSearch && routeChip && query && send && answer);

    // „📏 Отговор“ е до другите три менюта; по подразбиране — „Обичаен“.
    QVERIFY(length->isVisibleTo(&window));
    QCOMPARE(length->parentWidget(), effort->parentWidget());
    QCOMPARE(length->count(), 2);
    QCOMPARE(length->itemText(0), u"📏 Отговор: Обичаен"_s);
    QCOMPARE(length->itemText(1), u"📏 Отговор: Подробен"_s);
    QCOMPARE(length->currentData().toString(), u"normal"_s);
    const QString detailedTip = length->itemData(1, Qt::ToolTipRole).toString();
    QVERIFY2(detailedTip.contains(u"до 1500 токена, 25 s"_s) && detailedTip.contains(u"Разговор: ×4 токена"_s),
             qPrintable(detailedTip));

    // „Подробен“ (запомня се): „Факти“ стават три цели отговора с по 1500 токена и указание „подробно“.
    length->setCurrentIndex(1);
    QCOMPARE(QSettings().value(u"ui/answer_length"_s).toString(), u"detailed"_s);
    selectSearchMode(webSearch, u"never"_s);
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QVERIFY(!length->isEnabled());  // не се сменя по време на заявка
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY(length->isEnabled());
    QCOMPARE(server.requests().size(), 4);
    for (const QJsonObject &req : server.requests()) {
        if (req.value("model"_L1).toString() == "mock/judge-pro"_L1)
            continue;
        QCOMPARE(req.value("max_tokens"_L1).toInt(), 1500);
        QVERIFY2(userText(req).contains(u"Потребителят иска подробен отговор"_s), qPrintable(userText(req)));
    }
    QVERIFY2(routeChip->text().endsWith(u" · подробно"_s), qPrintable(routeChip->text()));
    QVERIFY2(routeChip->toolTip().contains(u"📏 Подробен отговор: вместо абзаци трите модела пишат цели отговори"_s),
             qPrintable(routeChip->toolTip()));
    saveScreenshot(&window, u"ui_detailed.png"_s);

    // Нов прозорец чете запомнения избор.
    {
        MainWindow other(path);
        auto *otherLength = other.findChild<QComboBox *>(u"lengthCombo"_s);
        QVERIFY(otherLength);
        QCOMPARE(otherLength->currentData().toString(), u"detailed"_s);
    }

    // Обратно на „Обичаен“: абзаци по роли с обичайния лимит.
    length->setCurrentIndex(0);
    QCOMPARE(QSettings().value(u"ui/answer_length"_s).toString(), u"normal"_s);
    const qsizetype before = server.requests().size();
    query->setPlainText(u"А какво е ACID?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && server.requests().size() == before + 4, 10'000);
    QVERIFY(!routeChip->text().contains(u"подробно"_s));
    QCOMPARE(server.requests().at(before).value("max_tokens"_L1).toInt(), 450);
}

void TestUi::windowBackground()
{
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\"]}"_s, 600, 10)};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1, 200, 300)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_background.json"_s);

    // Файловете: PNG, JPEG, анимиран GIF и „картинка“, която не е картинка.
    const QString png = m_dir.filePath(u"bg.png"_s);
    const QString jpeg = m_dir.filePath(u"bg.jpg"_s);
    const QString gif = m_dir.filePath(u"anim.gif"_s);
    const QString bad = m_dir.filePath(u"bad.png"_s);
    QVERIFY(wallpaper(QSize(1600, 1000)).save(png));
    QVERIFY(wallpaper(QSize(800, 500)).save(jpeg, "JPEG", 85));
    for (const auto &[file, bytes] : {std::pair{gif, twoFrameGif()}, std::pair{bad, QByteArray("not an image")}}) {
        QFile out(file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(bytes);
    }

    MainWindow window(path);
    window.resize(1240, 900);
    showHidden(&window);
    auto *background = window.findChild<BackgroundWidget *>(u"background"_s);
    auto *button = window.findChild<QPushButton *>(u"backgroundButton"_s);
    auto *optionsBar = window.findChild<QFrame *>(u"optionsBar"_s);
    auto *optionsButton = window.findChild<QPushButton *>(u"optionsButton"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *log = window.findChild<QPlainTextEdit *>(u"logView"_s);
    QVERIFY(background && button && optionsBar && optionsButton && query && send && answer && log);
    QCOMPARE(window.centralWidget(), background);
    QVERIFY(!background->hasImage());

    // „🖼 Фон“ е в „⚙ Опции“; менюто: избор на файл, три степени на приглушаване (средно по подразбиране), „Без фон“.
    QVERIFY(optionsBar->isAncestorOf(button));
    QVERIFY(button->menu());
    auto *choose = window.findChild<QAction *>(u"backgroundChoose"_s);
    auto *light = window.findChild<QAction *>(u"backgroundDim_light"_s);
    auto *medium = window.findChild<QAction *>(u"backgroundDim_medium"_s);
    auto *strong = window.findChild<QAction *>(u"backgroundDim_strong"_s);
    auto *none = window.findChild<QAction *>(u"backgroundNone"_s);
    QVERIFY(choose && light && medium && strong && none);
    QCOMPARE(choose->text(), u"Избери картинка (PNG, JPEG, GIF)…"_s);
    QVERIFY(medium->isChecked() && !light->isChecked() && !strong->isChecked());
    QVERIFY(!none->isEnabled());
    QCOMPARE(background->dim(), BackgroundWidget::Dim::Medium);
    QVERIFY(BackgroundWidget::dimOpacity(BackgroundWidget::Dim::Light) < BackgroundWidget::dimOpacity(BackgroundWidget::Dim::Medium)
            && BackgroundWidget::dimOpacity(BackgroundWidget::Dim::Medium) < BackgroundWidget::dimOpacity(BackgroundWidget::Dim::Strong));
    const QString panels = u", 0.86); }"_s;  // полупрозрачната основа на полетата и таблиците
    QVERIFY(!window.styleSheet().contains(panels));  // без фон панелите са плътни

    // PNG: запълва прозореца („cover“), помни се; панелите стават леко прозрачни.
    QVERIFY(window.setBackgroundFile(png));
    QVERIFY(background->hasImage() && !background->isAnimated());
    QCOMPARE(background->frameCount(), 1);
    QCOMPARE(background->scaledFrame().deviceIndependentSize().toSize(), background->size());
    QCOMPARE(QSettings().value(u"ui/background_path"_s).toString(), png);
    QVERIFY2(window.styleSheet().contains(panels), qPrintable(window.styleSheet()));
    QVERIFY(none->isEnabled());
    QVERIFY2(button->toolTip().contains(u"bg.png"_s) && button->toolTip().contains(u"приглушаване: средно"_s),
             qPrintable(button->toolTip()));
    QVERIFY2(window.statusBar()->currentMessage().startsWith(u"Фон: bg.png"_s),
             qPrintable(window.statusBar()->currentMessage()));
    // Размерът се следи.
    window.resize(1100, 820);
    QCoreApplication::processEvents();
    QCOMPARE(background->scaledFrame().deviceIndependentSize().toSize(), background->size());
    window.resize(1240, 900);
    QCoreApplication::processEvents();

    // Приглушаването: силно (запомня се).
    strong->trigger();
    QCOMPARE(background->dim(), BackgroundWidget::Dim::Strong);
    QCOMPARE(QSettings().value(u"ui/background_dim"_s).toString(), u"strong"_s);
    QVERIFY(strong->isChecked() && !medium->isChecked());
    QVERIFY2(button->toolTip().contains(u"приглушаване: силно"_s), qPrintable(button->toolTip()));
    medium->trigger();

    // Снимка с отговор и отворени „⚙ Опции“.
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    optionsButton->click();
    saveScreenshot(&window, u"ui_background_png.png"_s);
    optionsButton->click();

    // JPEG също.
    QVERIFY(window.setBackgroundFile(jpeg));
    QVERIFY(background->hasImage() && !background->isAnimated());

    // GIF: анимира се (кадрите се сменят), спира, докато прозорецът е минимизиран.
    QString gifError;
    QVERIFY2(window.setBackgroundFile(gif, &gifError), qPrintable(gifError));
    QVERIFY2(background->hasImage() && background->isAnimated(),
             qPrintable(u"кадри: %1"_s.arg(background->frameCount())));
    QCOMPARE(background->frameCount(), 2);
    QTRY_VERIFY(background->isPlaying());
    QSet<QRgb> colors;
    connect(background, &BackgroundWidget::frameChanged, this, [background, &colors] {
        const QImage frame = background->scaledFrame().toImage();
        colors.insert(frame.pixel(frame.width() / 2, frame.height() / 2) & 0xffffff);
    });
    QTRY_VERIFY_WITH_TIMEOUT(colors.contains(0xff0000) && colors.contains(0x0000ff), 3'000);
    QCOMPARE(background->scaledFrame().deviceIndependentSize().toSize(), background->size());
    QVERIFY2(window.statusBar()->currentMessage().contains(u"(анимация)"_s),
             qPrintable(window.statusBar()->currentMessage()));
    window.setWindowState(Qt::WindowMinimized);
    QVERIFY(!background->isPlaying());
    window.setWindowState(Qt::WindowNoState);
    QVERIFY(background->isPlaying());
    saveScreenshot(&window, u"ui_background_gif.png"_s);

    // Повреден и липсващ файл: съобщение, без фон, нищо не се помни.
    QString error;
    QVERIFY(!window.setBackgroundFile(bad, &error));
    QVERIFY2(error.contains(u"bad.png"_s), qPrintable(error));
    QVERIFY(!background->hasImage());
    QVERIFY(!QSettings().contains(u"ui/background_path"_s));
    QVERIFY(!window.styleSheet().contains(panels));
    QVERIFY2(window.statusBar()->currentMessage().startsWith(u"Фонът не е зареден: "_s),
             qPrintable(window.statusBar()->currentMessage()));
    QVERIFY(log->toPlainText().contains(u"⚠ Фон: "_s));
    QVERIFY(!window.setBackgroundFile(m_dir.filePath(u"missing.gif"_s), &error));
    QVERIFY2(error.contains(u"не съществува"_s), qPrintable(error));

    // Запомненият фон се зарежда при следващото пускане; изтрит файл → без фон и без грешка всеки път.
    QVERIFY(window.setBackgroundFile(png));
    strong->trigger();
    {
        MainWindow other(path);
        auto *otherBackground = other.findChild<BackgroundWidget *>(u"background"_s);
        QVERIFY(otherBackground && otherBackground->hasImage());
        QCOMPARE(otherBackground->imagePath(), png);
        QCOMPARE(otherBackground->dim(), BackgroundWidget::Dim::Strong);
    }
    const QString gone = m_dir.filePath(u"gone.png"_s);
    QVERIFY(QFile::copy(png, gone));
    QVERIFY(window.setBackgroundFile(gone));
    QVERIFY(QFile::remove(gone));
    {
        MainWindow other(path);
        auto *otherBackground = other.findChild<BackgroundWidget *>(u"background"_s);
        auto *otherLog = other.findChild<QPlainTextEdit *>(u"logView"_s);
        QVERIFY(otherBackground && otherLog);
        QVERIFY(!otherBackground->hasImage());
        QVERIFY2(otherLog->toPlainText().contains(u"⚠ Фон: файлът"_s), qPrintable(otherLog->toPlainText()));
        QVERIFY(!QSettings().contains(u"ui/background_path"_s));
    }

    // „Без фон“.
    QVERIFY(window.setBackgroundFile(png));
    none->trigger();
    QVERIFY(!background->hasImage());
    QVERIFY(!QSettings().contains(u"ui/background_path"_s));
    QVERIFY(!window.styleSheet().contains(panels));
    QVERIFY(!none->isEnabled());
}

void TestUi::profilePictures()
{
    const auto cleanup = qScopeGuard([] {
        clearSearchSettings();
        QFile::remove(Avatar::storagePath(Avatar::Role::User));
        QFile::remove(Avatar::storagePath(Avatar::Role::Bot));
    });
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\"]}"_s, 600, 10)};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1 + u"\n\n"_s + kRisk1, 200, 300)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_avatars.json"_s);

    // Снимките: моята — широка PNG 800×600, на бота — JPEG 500×500; и „картинка“, която не е картинка.
    const QString mine = m_dir.filePath(u"me.png"_s);
    const QString bots = m_dir.filePath(u"bot.jpg"_s);
    const QString bad = m_dir.filePath(u"not-a-picture.png"_s);
    QVERIFY(face(QSize(800, 600), QColor(0xf5, 0x9e, 0x0b)).save(mine));
    QVERIFY(face(QSize(500, 500), QColor(0x63, 0x66, 0xf1)).save(bots, "JPEG", 90));
    {
        QFile out(bad);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write("not an image");
    }

    MainWindow window(path);
    window.resize(1240, 760);
    showHidden(&window);
    auto *button = window.findChild<QPushButton *>(u"avatarButton"_s);
    auto *backgroundButton = window.findChild<QPushButton *>(u"backgroundButton"_s);
    auto *optionsBar = window.findChild<QFrame *>(u"optionsBar"_s);
    auto *optionsButton = window.findChild<QPushButton *>(u"optionsButton"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *log = window.findChild<QPlainTextEdit *>(u"logView"_s);
    QVERIFY(button && backgroundButton && optionsBar && optionsButton && query && send && answer && log);

    // „🧑 Профили ▾“ е в „⚙ Опции“, на реда „Изглед:“ до „🖼 Фон“: „Имена…“, двете снимки и „Махни …“
    // (забранени, докато няма снимка).
    QCOMPARE(button->text(), u"🧑 Профили"_s);
    QVERIFY(optionsBar->isAncestorOf(button));
    QCOMPARE(button->parentWidget(), backgroundButton->parentWidget());
    QVERIFY(button->menu());
    auto *chooseMine = window.findChild<QAction *>(u"avatarChoose_user"_s);
    auto *chooseBot = window.findChild<QAction *>(u"avatarChoose_bot"_s);
    auto *clearMine = window.findChild<QAction *>(u"avatarClear_user"_s);
    auto *clearBot = window.findChild<QAction *>(u"avatarClear_bot"_s);
    QVERIFY(chooseMine && chooseBot && clearMine && clearBot);
    QCOMPARE(chooseMine->text(), u"Моята снимка…"_s);
    QCOMPARE(chooseBot->text(), u"Снимката на бота…"_s);
    QCOMPARE(clearMine->text(), u"Махни моята снимка"_s);
    QCOMPARE(clearBot->text(), u"Махни снимката на бота"_s);
    QVERIFY(!clearMine->isEnabled() && !clearBot->isEnabled());
    QVERIFY(chooseMine->icon().isNull() && chooseBot->icon().isNull());
    QVERIFY2(button->toolTip().contains(u"Сега: ти — без име („Въпрос:“), без снимка; ИИ — Тракиа-Бенд, без снимка."_s), qPrintable(button->toolTip()));
    QVERIFY(window.avatarImage(Avatar::Role::User).isNull() && window.avatarImage(Avatar::Role::Bot).isNull());

    // Без снимки разговорът е както досега.
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY(documentImages(answer->document()).isEmpty());
    QVERIFY(answer->toPlainText().startsWith(u"Въпрос: Какво е транзакция в база данни?"_s));
    QVERIFY(!answer->toPlainText().contains(u"Тракиа-Бенд"_s));

    // Двете снимки: PNG копия 256×256 в папката на конфигурацията, изборът се помни, а разговорът се прерисува
    // веднага — моята снимка е пред „Въпрос:“, на бота — на ред „Тракиа-Бенд“ над отговора.
    QString error;
    QVERIFY2(window.setAvatarFile(Avatar::Role::User, mine, &error), qPrintable(error));
    QVERIFY2(window.setAvatarFile(Avatar::Role::Bot, bots, &error), qPrintable(error));
    QVERIFY2(window.statusBar()->currentMessage().startsWith(u"Снимката на бота: bot.jpg"_s),
             qPrintable(window.statusBar()->currentMessage()));
    for (const Avatar::Role role : {Avatar::Role::User, Avatar::Role::Bot}) {
        const QString copy = QSettings().value(Avatar::settingsKey(role)).toString();
        QCOMPARE(copy, Avatar::storagePath(role));
        QImageReader reader(copy);
        QCOMPARE(reader.format(), QByteArray("png"));
        QCOMPARE(reader.size(), QSize(Avatar::kStoredSide, Avatar::kStoredSide));
        QCOMPARE(window.avatarImage(role).size(), QSize(Avatar::kStoredSide, Avatar::kStoredSide));
    }
    QVERIFY(clearMine->isEnabled() && clearBot->isEnabled());
    QVERIFY(!chooseMine->icon().isNull() && !chooseBot->icon().isNull());
    QVERIFY2(button->toolTip().contains(u"Сега: ти — без име („Въпрос:“), със снимка; ИИ — Тракиа-Бенд, със снимка."_s), qPrintable(button->toolTip()));

    // Така изглеждат снимката и широкият интервал след нея (en space) в toPlainText().
    const QString picture = QString(QChar::ObjectReplacementCharacter) + QChar(0x2002);
    QCOMPARE(documentImages(answer->document()), QStringList({u"avatar:user"_s, u"avatar:bot"_s}));
    QString text = answer->toPlainText();
    QVERIFY2(text.startsWith(picture + u"Въпрос: Какво е транзакция в база данни?"_s), qPrintable(text));
    const qsizetype botLine = text.indexOf(picture + u"Тракиа-Бенд\n"_s);
    QVERIFY2(botLine > 0 && botLine < text.indexOf(u"Банков превод"_s), qPrintable(text));
    // Снимките са 40×40 логически пиксела (по-високи от реда); ресурсът е кръг (прозрачни ъгли) точно в
    // пикселите на екрана.
    constexpr int shownSide = 40;
    QCOMPARE(documentImageSizes(answer->document()), QList<QSizeF>(2, QSizeF(shownSide, shownSide)));
    const QVariant resource = answer->document()->resource(QTextDocument::ImageResource, QUrl(u"avatar:user"_s));
    const QImage circle = resource.typeId() == QMetaType::QPixmap ? resource.value<QPixmap>().toImage()
                                                                  : resource.value<QImage>();
    QVERIFY(!circle.isNull());
    QCOMPARE(circle.width(), int(std::ceil(shownSide * answer->devicePixelRatioF())));
    QCOMPARE(qAlpha(circle.pixel(0, 0)), 0);

    // Втори въпрос: снимки при всеки ход; най-новият въпрос (със снимката пред него) е в горния край.
    query->setPlainText(u"Напротив, дай пример с банков превод."_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().count(u"Въпрос:"_s) == 2, 10'000);
    QCOMPARE(documentImages(answer->document()),
             QStringList({u"avatar:user"_s, u"avatar:bot"_s, u"avatar:user"_s, u"avatar:bot"_s}));
    QTextBlock latest;
    for (QTextBlock block = answer->document()->lastBlock(); block.isValid() && !latest.isValid();
         block = block.previous()) {
        if (block.text().contains(u"Въпрос: Напротив"_s))
            latest = block;
    }
    QVERIFY(latest.isValid() && latest.text().startsWith(picture));
    QScrollBar *bar = answer->verticalScrollBar();
    QTRY_VERIFY(bar->maximum() > 0);  // разговорът е по-дълъг от прегледа
    QTRY_COMPARE(bar->value(),
                 qMin(bar->maximum(), int(answer->document()->documentLayout()->blockBoundingRect(latest).top())));
    QVERIFY(bar->value() > 0);
    optionsButton->click();
    saveScreenshot(&window, u"ui_avatars_options.png"_s);
    optionsButton->click();

    // Смяната на снимка не мести прегледа (не скача към последния въпрос).
    bar->setValue(0);
    QVERIFY2(window.setAvatarFile(Avatar::Role::User, mine, &error), qPrintable(error));
    QTest::qWait(50);
    QCOMPARE(bar->value(), 0);
    QCOMPARE(documentImages(answer->document()).size(), 4);
    // Снимка с целия първи ход (по-висок прозорец).
    window.resize(1240, 1000);
    QCoreApplication::processEvents();
    bar->setValue(0);
    saveScreenshot(&window, u"ui_avatars.png"_s);
    window.resize(1240, 760);

    // „Махни моята снимка“: остават само снимките на бота; копието се трие, изборът се забравя.
    clearMine->trigger();
    QCOMPARE(documentImages(answer->document()), QStringList({u"avatar:bot"_s, u"avatar:bot"_s}));
    QVERIFY(answer->toPlainText().startsWith(u"Въпрос: Какво е транзакция в база данни?"_s));
    QVERIFY(!QFileInfo::exists(Avatar::storagePath(Avatar::Role::User)));
    QVERIFY(!QSettings().contains(Avatar::settingsKey(Avatar::Role::User)));
    QVERIFY(!clearMine->isEnabled() && chooseMine->icon().isNull());

    // Повреден файл: грешка (и ред в лога), а снимката на бота остава.
    QVERIFY(!window.setAvatarFile(Avatar::Role::Bot, bad, &error));
    QVERIFY2(error.contains(u"not-a-picture.png"_s) && error.contains(u"не е картинка"_s), qPrintable(error));
    QVERIFY(!window.avatarImage(Avatar::Role::Bot).isNull());
    QVERIFY(QFileInfo::exists(Avatar::storagePath(Avatar::Role::Bot)));
    QVERIFY(log->toPlainText().contains(u"⚠ Снимката на бота не е сменена"_s));
    QCOMPARE(documentImages(answer->document()).size(), 2);

    // Нов прозорец: снимката на бота се помни, моята — не.
    {
        MainWindow other(path);
        QCOMPARE(other.avatarImage(Avatar::Role::Bot).size(), QSize(Avatar::kStoredSide, Avatar::kStoredSide));
        QVERIFY(other.avatarImage(Avatar::Role::User).isNull());
    }
    // Изтрито копие: ред в лога, ключът се трие, прозорецът е без снимка.
    QVERIFY(QFile::remove(Avatar::storagePath(Avatar::Role::Bot)));
    {
        MainWindow other(path);
        auto *otherLog = other.findChild<QPlainTextEdit *>(u"logView"_s);
        QVERIFY(otherLog);
        QVERIFY(other.avatarImage(Avatar::Role::Bot).isNull());
        QVERIFY(!QSettings().contains(Avatar::settingsKey(Avatar::Role::Bot)));
        QVERIFY2(otherLog->toPlainText().contains(u"⚠ Снимката на бота не е заредена"_s),
                 qPrintable(otherLog->toPlainText()));
        QVERIFY2(otherLog->toPlainText().contains(u"избери я пак от „⚙ Опции → 🧑 Профили“"_s),
                 qPrintable(otherLog->toPlainText()));
    }
}

void TestUi::namesAndChats()
{
    // Отделна папка за чатовете — тук се проверяват имената и броят на файловете.
    const QString chats = QDir::cleanPath(m_dir.filePath(u"chats-names"_s));
    QSettings().setValue(u"chats/folder"_s, chats);
    const auto cleanup = qScopeGuard([this] {
        clearSearchSettings();
        QSettings().setValue(u"chats/folder"_s, chatsFolder());
        QFile::remove(Avatar::storagePath(Avatar::Role::User));
        QFile::remove(Avatar::storagePath(Avatar::Role::Bot));
    });
    HiddenDialogs hiddenDialogs;  // „Имена…“ (exec()) — без да се появява на екрана
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\"]}"_s, 600, 10)};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1 + u"\n\n"_s + kRisk1, 200, 300)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_names.json"_s);

    MainWindow window(path);
    window.resize(1240, 760);
    showHidden(&window);
    auto *avatarButton = window.findChild<QPushButton *>(u"avatarButton"_s);
    auto *avatarMenu = window.findChild<QMenu *>(u"avatarMenu"_s);
    auto *namesAction = window.findChild<QAction *>(u"namesAction"_s);
    auto *chatButton = window.findChild<QPushButton *>(u"chatButton"_s);
    auto *chatMenu = window.findChild<QMenu *>(u"chatMenu"_s);
    auto *autosave = window.findChild<QAction *>(u"chatAutosave"_s);
    auto *saveNow = window.findChild<QAction *>(u"chatSaveNow"_s);
    auto *chooseFolder = window.findChild<QAction *>(u"chatChooseFolder"_s);
    auto *openFolder = window.findChild<QAction *>(u"chatOpenFolder"_s);
    auto *optionsBar = window.findChild<QFrame *>(u"optionsBar"_s);
    auto *optionsButton = window.findChild<QPushButton *>(u"optionsButton"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *newChat = window.findChild<QPushButton *>(u"newChatButton"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    auto *answerTitle = window.findChild<QLabel *>(u"answerTitle"_s);
    auto *answerOrigin = window.findChild<QLabel *>(u"answerOrigin"_s);
    auto *log = window.findChild<QPlainTextEdit *>(u"logView"_s);
    QVERIFY(avatarButton && avatarMenu && namesAction && chatButton && chatMenu && autosave && saveNow
            && chooseFolder && openFolder && optionsBar && optionsButton && query && send && newChat && answer
            && answerTitle && answerOrigin && log);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    QVERIFY(webSearch);
    selectSearchMode(webSearch, u"never"_s);  // без търсене: точно 3 заявки към worker-ите и 1 към Judge
    const auto status = [&window] { return window.statusBar()->currentMessage(); };
    const auto files = [](const QString &folder) { return QDir(folder).entryList(QDir::Files).size(); };

    // „🧑 Профили“ започва с „Имена…“; „Чатове: 💾 Записване: авто ▾“ е на същия ред („Изглед:“).
    QCOMPARE(avatarMenu->actions().value(0), namesAction);
    QCOMPARE(namesAction->text(), u"Имена…"_s);
    QVERIFY(optionsBar->isAncestorOf(chatButton));
    QCOMPARE(chatButton->parentWidget(), avatarButton->parentWidget());
    QCOMPARE(chatButton->text(), u"💾 Записване: авто"_s);
    QCOMPARE(chatButton->menu(), chatMenu);
    QCOMPARE(autosave->text(), u"Автоматично записване"_s);
    QVERIFY(autosave->isCheckable() && autosave->isChecked() && window.chatAutosave());
    QCOMPARE(saveNow->text(), u"Запази този чат сега"_s);
    QVERIFY(!saveNow->isEnabled());  // още няма разговор
    QCOMPARE(chooseFolder->text(), u"Папка за чатовете…"_s);
    QCOMPARE(window.chatFolder(), chats);
    QVERIFY2(openFolder->text().startsWith(u"Отвори папката ("_s) && openFolder->text().endsWith(u"chats-names)"_s),
             qPrintable(openFolder->text()));
    QVERIFY2(chatButton->toolTip().contains(QDir::toNativeSeparators(chats)), qPrintable(chatButton->toolTip()));
    QVERIFY(window.chatFilePath().isEmpty());
    QVERIFY(window.userName().isEmpty() && !window.sharesUserName());
    QCOMPARE(window.botName(), u"Тракиа-Бенд"_s);

    // „Имена…“: празни полета с подсказки; „ИИ да знае и моето име“ е забранена, докато няма твое име.
    QVERIFY(runModalDialog(&window, u"namesDialog"_s, namesAction, true, [&](QDialog *dialog) {
        auto *userEdit = dialog->findChild<QLineEdit *>(u"userNameEdit"_s);
        auto *botEdit = dialog->findChild<QLineEdit *>(u"botNameEdit"_s);
        auto *share = dialog->findChild<QCheckBox *>(u"shareUserName"_s);
        QVERIFY(userEdit && botEdit && share);
        QVERIFY(userEdit->text().isEmpty() && botEdit->text().isEmpty());
        QCOMPARE(userEdit->placeholderText(), u"празно — „Въпрос:“"_s);
        QCOMPARE(botEdit->placeholderText(), u"Тракиа-Бенд"_s);
        QCOMPARE(userEdit->maxLength(), Avatar::kMaxNameLength);
        QCOMPARE(botEdit->maxLength(), Avatar::kMaxNameLength);
        QVERIFY(!share->isEnabled() && !share->isChecked());
        QVERIFY2(share->toolTip().contains(u"(Mock)"_s), qPrintable(share->toolTip()));  // към кой доставчик
        userEdit->setText(u"Ивайло"_s);
        QVERIFY(share->isEnabled());
        botEdit->setText(u"  Орфей\t"_s);
        saveScreenshot(dialog, u"ui_names_dialog.png"_s);
    }));
    QCOMPARE(window.userName(), u"Ивайло"_s);
    QCOMPARE(window.botName(), u"Орфей"_s);  // без интервалите около името
    QVERIFY(!window.sharesUserName());
    QCOMPARE(QSettings().value(u"ui/user_name"_s).toString(), u"Ивайло"_s);
    QCOMPARE(QSettings().value(u"ui/bot_name"_s).toString(), u"Орфей"_s);
    QCOMPARE(QSettings().value(u"ui/share_user_name"_s).toBool(), false);
    QVERIFY2(status().startsWith(u"Имена: ти — Ивайло, ИИ — Орфей"_s), qPrintable(status()));
    QVERIFY2(avatarButton->toolTip().contains(u"Сега: ти — Ивайло, без снимка; ИИ — Орфей, без снимка."_s),
             qPrintable(avatarButton->toolTip()));
    // „Отказ“ не сменя нищо; диалогът започва с текущите имена.
    QVERIFY(runModalDialog(&window, u"namesDialog"_s, namesAction, false, [](QDialog *dialog) {
        auto *userEdit = dialog->findChild<QLineEdit *>(u"userNameEdit"_s);
        auto *botEdit = dialog->findChild<QLineEdit *>(u"botNameEdit"_s);
        QVERIFY(userEdit && botEdit);
        QCOMPARE(userEdit->text(), u"Ивайло"_s);
        QCOMPARE(botEdit->text(), u"Орфей"_s);
        userEdit->setText(u"Друго"_s);
    }));
    QCOMPARE(window.userName(), u"Ивайло"_s);

    // Първи въпрос: „Ивайло:“ пред въпроса и „Орфей“ над отговора; моделите научават само името на ИИ.
    const QString question1 = u"Какво е транзакция в база данни?"_s;
    const QDateTime askedFrom = QDateTime::currentDateTime();
    query->setPlainText(question1);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    const QDateTime askedTo = QDateTime::currentDateTime();
    QString text = answer->toPlainText();
    QVERIFY2(text.startsWith(u"Ивайло: "_s + question1), qPrintable(text));
    QVERIFY2(!text.contains(u"Въпрос:"_s), qPrintable(text));
    const qsizetype botLine = text.indexOf(u"\nОрфей\n"_s);
    QVERIFY2(botLine > 0 && botLine < text.indexOf(u"Банков превод"_s), qPrintable(text));
    QStringList workers = workerMessages(server, 0);
    QCOMPARE(workers.size(), 3);
    for (const QString &message : std::as_const(workers)) {
        QVERIFY2(message.contains(u"Асистентът се казва „Орфей“"_s), qPrintable(message));
        QVERIFY2(!message.contains(u"Ивайло"_s) && !message.contains(u"Потребителят се казва"_s), qPrintable(message));
    }
    QVERIFY(!judgeMessage(server, 0).contains(u"Ивайло"_s));

    // Записан веднага след отговора: „<дата> <час> <въпросът>.md“ в избраната папка; само ред в лога.
    const QString firstFile = window.chatFilePath();
    QVERIFY2(QFileInfo::exists(firstFile), qPrintable(firstFile));
    QCOMPARE(QFileInfo(firstFile).absolutePath(), chats);
    const QString name1 = QFileInfo(firstFile).fileName();
    QVERIFY2(name1 == ChatArchive::fileName(askedFrom, question1) || name1 == ChatArchive::fileName(askedTo, question1),
             qPrintable(name1));
    QCOMPARE(files(chats), 1);
    QVERIFY2(log->toPlainText().contains(u"💾 Чатът е записан: "_s + QDir::toNativeSeparators(firstFile)),
             qPrintable(log->toPlainText()));
    QVERIFY2(status().startsWith(u"Готово за"_s), qPrintable(status()));
    QVERIFY(saveNow->isEnabled());
    QVERIFY2(chatButton->toolTip().contains(u"Текущият чат: "_s + name1), qPrintable(chatButton->toolTip()));
    QString saved = readText(firstFile);
    QVERIFY2(saved.startsWith(u"# "_s + question1 + u"\n\n*Тракиа-Бенд · "_s), qPrintable(saved));
    QVERIFY2(saved.contains(u" · Mock · 1 въпрос*\n"_s), qPrintable(saved));
    QVERIFY2(saved.contains(u"\n**Ивайло** · "_s) && saved.contains(u"\n> "_s + question1 + u'\n'), qPrintable(saved));
    QVERIFY2(saved.contains(u"\n**Орфей** · "_s) && saved.contains(kExample1), qPrintable(saved));
    // Бележката: заглавието и произходът на отговора (както над него в прозореца) и цената.
    const QString note = u"\n*"_s + answerTitle->text() + u' ' + answerOrigin->text() + u" · $"_s;
    QVERIFY2(saved.contains(note), qPrintable(note + u"\n---\n"_s + saved));

    // Със снимки: снимката е пред „Ивайло:“ и пред реда „Орфей“.
    const QString mine = m_dir.filePath(u"names-me.png"_s);
    const QString bots = m_dir.filePath(u"names-bot.png"_s);
    QVERIFY(face(QSize(300, 300), QColor(0xf5, 0x9e, 0x0b)).save(mine));
    QVERIFY(face(QSize(300, 300), QColor(0x63, 0x66, 0xf1)).save(bots));
    QString error;
    QVERIFY2(window.setAvatarFile(Avatar::Role::User, mine, &error), qPrintable(error));
    QVERIFY2(window.setAvatarFile(Avatar::Role::Bot, bots, &error), qPrintable(error));
    const QString picture = QString(QChar::ObjectReplacementCharacter) + QChar(0x2002);
    text = answer->toPlainText();
    QVERIFY2(text.startsWith(picture + u"Ивайло: "_s + question1), qPrintable(text));
    QVERIFY2(text.contains(u"\n"_s + picture + u"Орфей\n"_s), qPrintable(text));
    QCOMPARE(documentImages(answer->document()), QStringList({u"avatar:user"_s, u"avatar:bot"_s}));
    QVERIFY2(avatarButton->toolTip().contains(u"Сега: ти — Ивайло, със снимка; ИИ — Орфей, със снимка."_s),
             qPrintable(avatarButton->toolTip()));

    // „ИИ да знае и моето име“: от следващия въпрос името ти е и в заявките към worker-ите (не и към Judge).
    QVERIFY(runModalDialog(&window, u"namesDialog"_s, namesAction, true, [&](QDialog *dialog) {
        auto *share = dialog->findChild<QCheckBox *>(u"shareUserName"_s);
        QVERIFY(share && share->isEnabled() && !share->isChecked());
        share->setChecked(true);
        saveScreenshot(dialog, u"ui_names_dialog_shared.png"_s);
    }));
    QVERIFY(window.sharesUserName());
    QCOMPARE(QSettings().value(u"ui/share_user_name"_s).toBool(), true);
    QVERIFY2(status().endsWith(u"(ИИ знае и твоето име)"_s), qPrintable(status()));
    qsizetype from = server.requests().size();
    query->setPlainText(u"Напротив, дай пример с банков превод."_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().count(u"Ивайло:"_s) == 2, 10'000);
    workers = workerMessages(server, from);
    QCOMPARE(workers.size(), 3);
    for (const QString &message : std::as_const(workers)) {
        QVERIFY2(message.contains(u"Асистентът се казва „Орфей“"_s)
                     && message.contains(u"Потребителят се казва „Ивайло“"_s),
                 qPrintable(message));
    }
    QVERIFY(!judgeMessage(server, from).contains(u"Ивайло"_s));
    QVERIFY2(log->toPlainText().contains(u"· името ти се праща на моделите"_s), qPrintable(log->toPlainText()));
    // Същият файл се обновява: вече с два въпроса.
    QCOMPARE(window.chatFilePath(), firstFile);
    QCOMPARE(files(chats), 1);
    saved = readText(firstFile);
    QVERIFY2(saved.contains(u" · Mock · 2 въпроса*\n"_s) && saved.count(u"\n**Ивайло** · "_s) == 2
                 && saved.contains(u"\n> Напротив, дай пример с банков превод.\n"_s),
             qPrintable(saved));
    // Най-новият въпрос (със снимката и името) — в горния край на прегледа.
    QTextBlock latest;
    for (QTextBlock block = answer->document()->lastBlock(); block.isValid() && !latest.isValid();
         block = block.previous()) {
        if (block.text().contains(u"Ивайло: Напротив"_s))
            latest = block;
    }
    QVERIFY(latest.isValid() && latest.text().startsWith(picture));
    QScrollBar *bar = answer->verticalScrollBar();
    QTRY_VERIFY(bar->maximum() > 0);
    QTRY_COMPARE(bar->value(),
                 qMin(bar->maximum(), int(answer->document()->documentLayout()->blockBoundingRect(latest).top())));
    QVERIFY(bar->value() > 0);
    // Снимки: разговорът с имената; „⚙ Опции“ с „Чатове:“; двете менюта.
    window.resize(1240, 1000);
    QCoreApplication::processEvents();
    bar->setValue(0);
    saveScreenshot(&window, u"ui_names.png"_s);
    window.resize(1240, 760);
    optionsButton->click();
    saveScreenshot(&window, u"ui_chats_options.png"_s);
    optionsButton->click();
    for (QMenu *menu : {avatarMenu, chatMenu}) {
        menu->ensurePolished();
        menu->adjustSize();
    }
    saveScreenshot(avatarMenu, u"ui_profiles_menu.png"_s);
    saveScreenshot(chatMenu, u"ui_chats_menu.png"_s);
    if (const QString shots = qEnvironmentVariable("MOA_UI_SCREENSHOT_DIR"); !shots.isEmpty()) {
        const QString copy = QDir(shots).filePath(u"ui_chat.md"_s);  // за преглед на файла
        QFile::remove(copy);
        QVERIFY(QFile::copy(firstFile, copy));
    }

    // Имена с markdown знаци: в прегледа — буквално и удебелени, без връзка.
    window.setNames(u"Ива *Звезда*"_s, u"Бот_1 [x](y)"_s, true);
    text = answer->toPlainText();
    QVERIFY2(text.startsWith(picture + u"Ива *Звезда*: "_s + question1), qPrintable(text));
    QVERIFY2(text.contains(u"\n"_s + picture + u"Бот_1 [x](y)\n"_s), qPrintable(text));
    const QTextCursor label = answer->document()->find(u"Ива *Звезда*:"_s);
    QVERIFY(!label.isNull() && label.charFormat().fontWeight() >= QFont::Bold);
    const QTextCursor botLabel = answer->document()->find(u"Бот_1 [x](y)"_s);
    QVERIFY(!botLabel.isNull() && !botLabel.charFormat().isAnchor());
    QVERIFY(!readText(firstFile).contains(u"Звезда"_s));  // още не е записано

    // „Нов разговор“: незаписаното (новите имена) се записва и съобщението казва къде; после — нов файл.
    newChat->click();
    QCOMPARE(status(), u"Нов разговор. Предишният е записан: "_s + name1);
    saved = readText(firstFile);
    QVERIFY2(saved.contains(u"\n**Ива \\*Звезда\\*** · "_s) && saved.contains(u"\n**Бот\\_1 \\[x\\](y)** · "_s),
             qPrintable(saved));
    QVERIFY(window.chatFilePath().isEmpty() && !saveNow->isEnabled());
    QVERIFY2(!chatButton->toolTip().contains(u"Текущият чат"_s), qPrintable(chatButton->toolTip()));
    window.setNames(u"Ивайло"_s, u"Орфей"_s, true);
    query->setPlainText(u"Какво е индекс в база данни?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    const QString secondFile = window.chatFilePath();
    QVERIFY2(QFileInfo::exists(secondFile) && secondFile != firstFile, qPrintable(secondFile));
    QVERIFY2(QFileInfo(secondFile).fileName().endsWith(u" Какво е индекс в база данни.md"_s), qPrintable(secondFile));
    QVERIFY(readText(secondFile).contains(u" · Mock · 1 въпрос*\n"_s));
    QCOMPARE(files(chats), 2);

    // Ръчно записване: бутонът казва „ръчно“; отговорът не създава файл, а „Нов разговор“ казва, че не е записан.
    autosave->trigger();
    QVERIFY(!window.chatAutosave() && !autosave->isChecked());
    QCOMPARE(chatButton->text(), u"💾 Записване: ръчно"_s);
    QCOMPARE(QSettings().value(u"chats/autosave"_s).toBool(), false);
    newChat->click();
    QCOMPARE(status(), u"Нов разговор. Предишният е записан: "_s + QFileInfo(secondFile).fileName());
    query->setPlainText(u"Кога да ползвам NoSQL?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY(window.chatFilePath().isEmpty());
    QCOMPARE(files(chats), 2);
    newChat->click();
    QCOMPARE(status(), u"Нов разговор. Предишният не е записан — записването е ръчно („💾 Записване“)."_s);
    QCOMPARE(files(chats), 2);
    // „Запази този чат сега“ — и при ръчно записване.
    query->setPlainText(u"Какво е нормализация?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY(saveNow->isEnabled());
    saveNow->trigger();
    const QString manualFile = window.chatFilePath();
    QVERIFY2(QFileInfo::exists(manualFile), qPrintable(manualFile));
    QCOMPARE(status(), u"💾 Чатът е записан: "_s + QFileInfo(manualFile).fileName());
    QCOMPARE(files(chats), 3);
    // Включването на автоматичното записване записва незаписаното веднага.
    query->setPlainText(u"А денормализация?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().count(u"Ивайло:"_s) == 2, 10'000);
    QVERIFY(!readText(manualFile).contains(u"А денормализация?"_s));
    autosave->trigger();
    QVERIFY(window.chatAutosave() && autosave->isChecked());
    QCOMPARE(chatButton->text(), u"💾 Записване: авто"_s);
    QVERIFY(readText(manualFile).contains(u"\n> А денормализация?\n"_s));

    // Друга папка (още я няма): текущият чат отива там при следващото записване, а старото копие остава.
    const QString otherFolder = QDir::cleanPath(m_dir.filePath(u"chats-other/подпапка"_s));
    window.setChatFolder(otherFolder);
    QCOMPARE(window.chatFolder(), otherFolder);
    QCOMPARE(QSettings().value(u"chats/folder"_s).toString(), otherFolder);
    QCOMPARE(status(), u"Чатовете ще се записват в „%1“."_s.arg(QDir::toNativeSeparators(otherFolder)));
    QVERIFY2(openFolder->text().endsWith(u"подпапка)"_s), qPrintable(openFolder->text()));
    saveNow->trigger();
    const QString movedFile = window.chatFilePath();
    QCOMPARE(QFileInfo(movedFile).absolutePath(), otherFolder);
    QCOMPARE(QFileInfo(movedFile).fileName(), QFileInfo(manualFile).fileName());
    QVERIFY(QFileInfo::exists(manualFile));

    // Папка, която не може да се създаде (пътят минава през файл): съобщение в лентата и в лога, без срив;
    // чатът остава незаписан, докато папката не е наред.
    const QString blockedFolder = QDir(movedFile).filePath(u"не-може"_s);
    window.setChatFolder(blockedFolder);
    query->setPlainText(u"Какво е първичен ключ?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().count(u"Ивайло:"_s) == 3, 10'000);
    QVERIFY2(status().startsWith(u"⚠ Чатът не е записан: папката „"_s), qPrintable(status()));
    QVERIFY2(log->toPlainText().contains(u"— избери друга папка от „⚙ Опции → 💾 Записване“"_s),
             qPrintable(log->toPlainText()));
    QCOMPARE(window.chatFilePath(), movedFile);  // последният успешен запис
    QVERIFY(!readText(movedFile).contains(u"Какво е първичен ключ?"_s));
    // „Нов разговор“ не скрива предупреждението: казва, че предишният не е записан, и защо.
    newChat->click();
    QCOMPARE(status(), u"Нов разговор. ⚠ Предишният не е записан: папката „%1“ не може да се създаде"_s
                           .arg(QDir::toNativeSeparators(blockedFolder)));
    QVERIFY(window.chatFilePath().isEmpty());
    query->setPlainText(u"Какво е външен ключ?"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY2(status().startsWith(u"⚠ Чатът не е записан: папката „"_s), qPrintable(status()));
    QVERIFY(window.chatFilePath().isEmpty());
    // Затваряне на прозореца: незаписаното се записва (папката отново е наред).
    window.setChatFolder(otherFolder);
    window.close();
    const QString closedFile = window.chatFilePath();
    QCOMPARE(QFileInfo(closedFile).absolutePath(), otherFolder);
    QVERIFY2(QFileInfo(closedFile).fileName().endsWith(u" Какво е външен ключ.md"_s), qPrintable(closedFile));
    QVERIFY(readText(closedFile).contains(u"\n> Какво е външен ключ?\n"_s));

    // Нов прозорец: имената, отметката, папката и записването се помнят; разговорът е нов.
    {
        MainWindow other(path);
        QCOMPARE(other.userName(), u"Ивайло"_s);
        QCOMPARE(other.botName(), u"Орфей"_s);
        QVERIFY(other.sharesUserName());
        QCOMPARE(other.chatFolder(), otherFolder);
        QVERIFY(other.chatAutosave());
        QVERIFY(other.chatFilePath().isEmpty());
        // Празни имена: „Въпрос:“ и „Тракиа-Бенд“ отново, ключовете се трият; без име няма и отметка.
        other.setNames(u" \n "_s, QString(), true);
        QVERIFY(other.userName().isEmpty() && !other.sharesUserName());
        QCOMPARE(other.botName(), u"Тракиа-Бенд"_s);
        QVERIFY(!QSettings().contains(u"ui/user_name"_s) && !QSettings().contains(u"ui/bot_name"_s));
        QCOMPARE(QSettings().value(u"ui/share_user_name"_s).toBool(), false);
        // Папката по подразбиране — ключът се трие.
        other.setChatFolder(ChatArchive::defaultFolder());
        QVERIFY(!QSettings().contains(u"chats/folder"_s));
        QCOMPARE(other.chatFolder(), ChatArchive::defaultFolder());
    }
    QVERIFY2(hiddenDialogs.messageBoxes().isEmpty(), qPrintable(hiddenDialogs.messageBoxes().join(u" | "_s)));
}

void TestUi::resizableQuestionAndAnswer()
{
    // Дръжката между въпроса и отговора: полето за въпроса е 92 px по подразбиране; влаченето надолу го
    // уголемява, нагоре — дава място на отговора, който взема останалото (и при по-висок прозорец).
    // Височината се помни, а двойният клик връща обичайната.
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\"]}"_s, 600, 10)};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1 + u"\n\n"_s + kRisk1, 200, 300)};
    });
    QVERIFY(server.start());
    const QString path = writeConfig(server.baseUrl(), u"ui_resize.json"_s);

    MainWindow window(path);
    window.resize(1240, 1000);
    showHidden(&window);
    auto *splitter = window.findChild<GripSplitter *>(u"questionSplitter"_s);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *length = window.findChild<QComboBox *>(u"lengthCombo"_s);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *stages = window.findChild<CollapsibleSection *>(u"stagesSection"_s);
    auto *answerTitle = window.findChild<QLabel *>(u"answerTitle"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    QVERIFY(splitter && query && send && length && webSearch && stages && answerTitle && answer);
    selectSearchMode(webSearch, u"never"_s);

    // Горе — полето, изборите под него и „Изпрати“; долу — „Етапи и цена“, заглавието и отговорът.
    QCOMPARE(splitter->orientation(), Qt::Vertical);
    QCOMPARE(splitter->count(), 2);
    QVERIFY(!splitter->childrenCollapsible());
    for (QWidget *above : std::initializer_list<QWidget *>{query, length, send})
        QVERIFY(splitter->widget(0)->isAncestorOf(above));
    for (QWidget *below : std::initializer_list<QWidget *>{stages, answerTitle, answer})
        QVERIFY(splitter->widget(1)->isAncestorOf(below));
    auto *handle = qobject_cast<GripSplitterHandle *>(splitter->handle(1));
    QVERIFY(handle && handle->isVisible());
    QCOMPARE(handle->cursor().shape(), Qt::SplitVCursor);
    QVERIFY2(handle->toolTip().contains(u"Двоен клик — обичайната височина"_s), qPrintable(handle->toolTip()));
    const auto top = [&window](const QWidget *widget) { return widget->mapTo(&window, QPoint(0, 0)).y(); };
    QVERIFY(top(handle) >= top(length) + length->height());  // под изборите…
    QVERIFY(top(handle) + handle->height() <= top(stages));  // …и над „Етапи и цена“

    // По подразбиране полето е 92 px (както досега), а отговорът взема останалото.
    QCOMPARE(query->height(), 92);
    QVERIFY(!QSettings().contains(u"ui/query_height"_s));
    const auto drag = [handle](int dy) {
        const QPoint grab = handle->rect().center();
        QTest::mousePress(handle, Qt::LeftButton, {}, grab);
        QTest::mouseMove(handle, grab + QPoint(0, dy));
        QTest::mouseRelease(handle, Qt::LeftButton, {}, grab + QPoint(0, dy));
    };

    // Надолу с 120 px: полето е по-високо точно с толкова, отговорът — по-нисък; височината се помни.
    const int answerHeight = answer->height();
    QVERIFY2(answerHeight - 120 >= answer->minimumSizeHint().height(), qPrintable(QString::number(answerHeight)));
    drag(120);
    QCOMPARE(query->height(), 92 + 120);
    QCOMPARE(answer->height(), answerHeight - 120);
    QCOMPARE(QSettings().value(u"ui/query_height"_s).toInt(), 92 + 120);

    // Въпрос на няколко реда и отговор: полето остава толкова високо — нищо не го връща.
    query->setPlainText(u"Какво е транзакция в база данни?\nДай пример с банков превод.\nИ кога е опасна?"_s);
    saveScreenshot(&window, u"ui_resize_question.png"_s);
    send->click();
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QCOMPARE(query->height(), 92 + 120);

    // Докрай нагоре: полето остава поне около два реда, а отговорът взема освободеното място.
    const int queryBeforeUp = query->height();
    const int answerBeforeUp = answer->height();
    drag(-2000);
    QCOMPARE(query->height(), query->minimumHeight());
    QVERIFY(query->minimumHeight() >= 2 * query->fontMetrics().lineSpacing());
    QCOMPARE(answer->height(), answerBeforeUp + queryBeforeUp - query->minimumHeight());
    saveScreenshot(&window, u"ui_resize_answer.png"_s);

    // Докрай надолу: отговорът не изчезва — спира на най-малката си височина.
    drag(2000);
    const int lowest = answer->height();
    QVERIFY2(lowest >= answer->minimumSizeHint().height() && lowest > 40, qPrintable(QString::number(lowest)));
    drag(100);
    QCOMPARE(answer->height(), lowest);

    // По-висок прозорец: полето запазва височината си, разликата отива за отговора.
    drag(-2000);
    drag(150);
    const int chosen = query->height();
    QCOMPARE(chosen, query->minimumHeight() + 150);
    const int answerBefore = answer->height();
    window.resize(1240, 1100);
    QTRY_COMPARE(answer->height(), answerBefore + 100);
    QCOMPARE(query->height(), chosen);
    QCOMPARE(QSettings().value(u"ui/query_height"_s).toInt(), chosen);

    // Нов прозорец: същата височина на полето.
    {
        MainWindow other(path);
        other.resize(1240, 1000);
        showHidden(&other);
        auto *otherQuery = other.findChild<QPlainTextEdit *>(u"queryEdit"_s);
        QVERIFY(otherQuery);
        QCOMPARE(otherQuery->height(), chosen);
    }

    // Двоен клик върху дръжката: обичайните 92 px, а запомнената височина се трие.
    QTest::mouseDClick(handle, Qt::LeftButton, {}, handle->rect().center());
    QTest::mouseRelease(handle, Qt::LeftButton, {}, handle->rect().center());
    QCOMPARE(query->height(), 92);
    QVERIFY(!QSettings().contains(u"ui/query_height"_s));
}

void TestUi::enterSendsQuestion()
{
    // Полето за въпроса — като в чат: Enter изпраща, Shift+Enter прави нов ред, Ctrl+Enter изпраща както
    // досега. Празно поле и Enter, докато тече заявка, не правят нищо.
    const auto cleanup = qScopeGuard(&TestUi::clearSearchSettings);
    int delayMs = 0;
    MockLlmServer server([&delayMs](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge-pro"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\", \"P3\"]}"_s, 600, 10),
                    delayMs};
        return {200, MockLlmServer::chatCompletion(kFacts1 + u"\n\n"_s + kExample1 + u"\n\n"_s + kRisk1, 200, 300),
                delayMs};
    });
    QVERIFY(server.start());
    MainWindow window(writeConfig(server.baseUrl(), u"ui_enter.json"_s));
    window.resize(1240, 900);
    showHidden(&window);
    auto *query = window.findChild<QPlainTextEdit *>(u"queryEdit"_s);
    auto *send = window.findChild<QPushButton *>(u"primary"_s);
    auto *webSearch = window.findChild<QComboBox *>(u"webSearchCombo"_s);
    auto *answer = window.findChild<QTextBrowser *>(u"answerView"_s);
    QVERIFY(query && send && webSearch && answer);
    selectSearchMode(webSearch, u"never"_s);
    QCOMPARE(query->placeholderText(), u"Задай въпрос… (Enter — изпращане, Shift+Enter — нов ред)"_s);

    // Празно поле (или само интервали): Enter не изпраща и не пише нищо.
    QTest::keyClick(query, Qt::Key_Return);
    QCOMPARE(query->toPlainText(), QString());
    query->setPlainText(u"   "_s);
    query->moveCursor(QTextCursor::End);
    QTest::keyClick(query, Qt::Key_Return);
    QCOMPARE(query->toPlainText(), u"   "_s);
    QVERIFY(server.requests().isEmpty());
    QVERIFY(send->isEnabled());

    // Shift+Enter — нов ред, без заявка; после Enter изпраща въпроса на двата реда.
    const QString twoLines = u"Какво е транзакция в база данни?\nДай пример с банков превод."_s;
    query->setPlainText(u"Какво е транзакция в база данни?"_s);
    query->moveCursor(QTextCursor::End);
    QTest::keyClick(query, Qt::Key_Return, Qt::ShiftModifier);
    query->insertPlainText(u"Дай пример с банков превод."_s);
    QCOMPARE(query->toPlainText(), twoLines);
    QVERIFY(server.requests().isEmpty());
    QTest::keyClick(query, Qt::Key_Return);
    QVERIFY(!send->isEnabled());  // заявката тръгва веднага
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && answer->toPlainText().contains(u"Банков превод"_s), 10'000);
    QVERIFY(query->toPlainText().isEmpty());  // като в чат: полето се изчиства след отговора
    const QStringList first = workerMessages(server, 0);
    QCOMPARE(first.size(), 3);
    for (const QString &message : first)
        QVERIFY2(message.contains(twoLines), qPrintable(message));

    // Ctrl+Enter — както досега.
    qsizetype from = server.requests().size();
    query->setPlainText(u"А при прехвърляне между две банки?"_s);
    QTest::keyClick(query, Qt::Key_Return, Qt::ControlModifier);
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled() && query->toPlainText().isEmpty(), 10'000);
    QCOMPARE(workerMessages(server, from).filter(u"А при прехвърляне между две банки?"_s).size(), 3);

    // Докато тече заявка, полето е само за четене: Enter не праща втори път, Shift+Enter не пише.
    delayMs = 300;
    from = server.requests().size();
    query->setPlainText(u"Кога транзакцията е опасна?"_s);
    query->moveCursor(QTextCursor::End);
    QTest::keyClick(query, Qt::Key_Enter, Qt::KeypadModifier);  // Enter до цифрите
    QVERIFY(!send->isEnabled() && query->isReadOnly());
    QTest::keyClick(query, Qt::Key_Return);
    QTest::keyClick(query, Qt::Key_Return, Qt::ControlModifier);
    QTest::keyClick(query, Qt::Key_Return, Qt::ShiftModifier);
    QCOMPARE(query->toPlainText(), u"Кога транзакцията е опасна?"_s);
    QTRY_VERIFY_WITH_TIMEOUT(send->isEnabled(), 10'000);
    QCOMPARE(workerMessages(server, from).filter(u"Кога транзакцията е опасна?"_s).size(), 3);
    QVERIFY(query->toPlainText().isEmpty());
}

QTEST_MAIN(TestUi)
#include "tst_ui.moc"
