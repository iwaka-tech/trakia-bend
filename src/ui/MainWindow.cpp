#include "MainWindow.h"

#include "BackgroundWidget.h"
#include "CollapsibleSection.h"
#include "GripSplitter.h"
#include "PortraitButton.h"
#include "QueryEdit.h"

#include <QAbstractTextDocumentLayout>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QLoggingCategory>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextImageFormat>
#include <QTime>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

Q_LOGGING_CATEGORY(lcMoa, "moa")

namespace {

// Менюто „Доставчик“: Qt::UserRole = път до конфигурацията, kPresetKeyRole = ключ на готовия доставчик.
constexpr int kPresetKeyRole = Qt::UserRole + 1;

// „🌐 Търсене“: auto | always | never. До 2026-12-07 беше отметка ("ui/web_search", bool).
constexpr auto kSearchModeKey = "ui/web_search_mode"_L1;
constexpr auto kLegacySearchKey = "ui/web_search"_L1;
// Отворена ли е лентата „⚙ Опции“ и таблицата „Модели“.
constexpr auto kOptionsOpenKey = "ui/options_open"_L1;
constexpr auto kModelsOpenKey = "ui/models_open"_L1;
// „🧠 Мислене“: "" (Авто — по вида и трудността) или none | low | medium | high.
constexpr auto kEffortModeKey = "ui/effort_mode"_L1;
// Отворен ли е разделът „Етапи и цена“ (чиповете и индикаторът за спестяването).
constexpr auto kStagesOpenKey = "ui/stages_open"_L1;
// „Покажи източниците“ (Дринов): уеб връзките под отговорите; по подразбиране са скрити.
constexpr auto kShowSourcesKey = "ui/show_sources"_L1;
// „📏 Отговор“: normal | detailed.
constexpr auto kAnswerLengthKey = "ui/answer_length"_L1;
// „🖼 Фон“: пътят до картинката (файлът не се копира) и приглушаването light | medium | strong.
constexpr auto kBackgroundPathKey = "ui/background_path"_L1;
constexpr auto kBackgroundDimKey = "ui/background_dim"_L1;
// С фон: непрозрачността на полетата, таблиците и лентата „⚙ Опции“ (картинката леко прозира).
constexpr double kPanelOpacity = 0.86;
// Портретите на „Нов разговор“ и „Копирай“, в пиксели (дизайнът е 64×64; в реда над отговора — по-малки).
constexpr int kPortraitSize = 52;
// Полето за въпроса: обичайната височина (двойният клик върху дръжката под него я връща) и най-малката —
// около два реда. Височината, до която го е плъзнал потребителят, се помни.
constexpr int kQueryDefaultHeight = 92;
constexpr int kQueryMinHeight = 60;
constexpr auto kQueryHeightKey = "ui/query_height"_L1;
// „🧑 Профили“: размерът на снимките в разговора (логически пиксели) и маркерите в markdown-а — знаци от
// частната зона на Unicode пред всеки въпрос и пред реда на бота. insertAvatars() ги заменя със снимките
// (или ги маха) и отбелязва реда на въпроса със свойство kQuestionBlockProperty.
constexpr int kAvatarSize = 40;
constexpr QChar kUserAvatarMarker(u'\xE000');
constexpr QChar kBotAvatarMarker(u'\xE001');
constexpr int kQuestionBlockProperty = QTextFormat::UserProperty + 1;
// „ИИ да знае и моето име“ (имената са в Avatar::nameSettingsKey).
constexpr auto kShareUserNameKey = "ui/share_user_name"_L1;
// „💾 Записване“: папката (празно — ChatArchive::defaultFolder()) и автоматичното записване (по подразбиране — да).
constexpr auto kChatFolderKey = "chats/folder"_L1;
constexpr auto kChatAutosaveKey = "chats/autosave"_L1;

// Името на приложението (заглавната лента) — и името на бота над отговорите, докато не е избрано друго.
QString appName()
{
    return Avatar::defaultBotName();
}

int avatarSlot(Avatar::Role role)
{
    return role == Avatar::Role::User ? 0 : 1;
}

QString avatarOwner(Avatar::Role role)
{
    return role == Avatar::Role::User ? u"Твоята снимка"_s : u"Снимката на бота"_s;
}

// Редът на въпроса в разговора („Въпрос: …“ или „<твоето име>: …“) — отбелязан от insertAvatars().
bool isQuestionBlock(const QTextBlock &block)
{
    return block.blockFormat().boolProperty(kQuestionBlockProperty);
}

// Дълъг път — съкратен в средата, за менюто „💾 Записване“ („&“ не е клавиш за бърз достъп).
QString menuPath(const QString &path)
{
    QString shown = QDir::toNativeSeparators(path);
    if (shown.size() > 56)
        shown = shown.left(22) + u'…' + shown.right(33);
    return shown.replace(u'&', u"&&"_s);
}

// „Светещ“ бутон: мек ореол в цвета на акцента, по-силен при посочване; изгасва, когато бутонът е забранен.
// hoverOnly — свети само при посочване, а превключвател („Покажи източниците“) — и докато е включен.
class GlowFilter : public QObject
{
public:
    GlowFilter(QPushButton *button, const QColor &color, bool hoverOnly = false)
        : QObject(button)
        , m_button(button)
        , m_effect(new QGraphicsDropShadowEffect)
        , m_color(color)
        , m_hoverOnly(hoverOnly)
    {
        m_effect->setOffset(0, 0);
        m_button->setGraphicsEffect(m_effect);  // бутонът поема ефекта
        m_button->installEventFilter(this);
        connect(m_button, &QAbstractButton::toggled, this, [this] { update(); });
        update();
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        switch (event->type()) {
        case QEvent::Enter:
            m_hover = true;
            update();
            break;
        case QEvent::Leave:
            m_hover = false;
            update();
            break;
        case QEvent::EnabledChange:
            update();
            break;
        default:
            break;
        }
        return QObject::eventFilter(watched, event);
    }

private:
    void update()
    {
        QColor color = m_color;
        color.setAlpha(m_hover ? 235 : 150);
        m_effect->setColor(color);
        m_effect->setBlurRadius(m_hover ? 30 : 16);
        const bool lit = m_hover || !m_hoverOnly || (m_button->isCheckable() && m_button->isChecked());
        m_effect->setEnabled(m_button->isEnabled() && lit);
    }

    QPushButton *m_button;
    QGraphicsDropShadowEffect *m_effect;
    QColor m_color;
    bool m_hoverOnly;
    bool m_hover = false;
};

// Запомненият режим; старата отметка се превежда веднъж: включена → Авто, изключена → Никога.
QString storedSearchMode()
{
    QSettings settings;
    QString mode = settings.value(kSearchModeKey).toString();
    if (mode.isEmpty() && settings.contains(kLegacySearchKey)) {
        mode = settings.value(kLegacySearchKey).toBool() ? u"auto"_s : u"never"_s;
        settings.setValue(kSearchModeKey, mode);
        settings.remove(kLegacySearchKey);
    }
    return (mode == "always"_L1 || mode == "never"_L1) ? mode : u"auto"_s;
}

QString modeDescription(const QString &mode)
{
    if (mode == "direct"_L1)
        return u"един модел отговаря директно, без Judge"_s;
    if (mode == "whole"_L1)
        return u"моделите пишат цели отговори, Judge избира един"_s;
    return u"три роли (факти · примери · рискове) → абзаци, Judge избира и подрежда"_s;
}

QString formatUsd(double value)
{
    const double a = std::abs(value);
    const int decimals = a >= 1.0 ? 2 : (a >= 0.01 ? 4 : 6);
    return (value < 0.0 ? u"−$"_s : u"$"_s) + QString::number(a, 'f', decimals);
}

QString formatTokens(qint64 n)
{
    return QLocale(QLocale::Bulgarian, QLocale::Bulgaria).toString(n);
}

QString shortModel(const QString &id)
{
    const QString tail = id.section(u'/', 1);
    return tail.isEmpty() ? id : tail;
}

QString elided(const QString &text, int maxChars)
{
    return text.size() > maxChars ? text.left(maxChars - 1) + u'…' : text;
}

QString settingsKeyForHost(const QString &host)
{
    return u"api_keys/"_s + (host.isEmpty() ? u"default"_s : host);
}

QString seconds(qint64 ms)
{
    return QString::number(double(ms) / 1000.0, 'f', 1) + u" s"_s;
}

QString workerChipLabel(int index, const QString &roleTitle)
{
    return u"W%1 · %2"_s.arg(index + 1).arg(roleTitle.section(u' ', 0, 0));
}

// Кой е решил маршрута — за подсказката на чипа и „Под капака“.
QString routeOrigin(const RouteDecision &route)
{
    const QString source = routeSourceText(route.source);
    if (route.reason.isEmpty())
        return source;
    if (route.source == RouteSource::Fallback)
        return u"резерва — "_s + route.reason;
    return route.reason.startsWith(source) ? route.reason : source + u": "_s + route.reason;
}

// Етикетът на worker-а в цената и в „Под капака“ според режима на заявката.
QString workerModeTitle(const QString &mode, const QString &roleTitle)
{
    if (mode == "direct"_L1)
        return u"директен отговор"_s;
    if (mode == "whole"_L1)
        return u"цял отговор"_s;
    return roleTitle;
}

// „$2 / $10“ — цените за 1M токена без излишни нули.
QString pricePair(const ModelPricing &pricing)
{
    return u"$%1 / $%2"_s.arg(QString::number(pricing.inputPerMillion, 'g', 6),
                              QString::number(pricing.outputPerMillion, 'g', 6));
}

// Усилието за „мислене“ от extra_params: {"reasoning": {"effort": ...}} (OpenRouter) или
// {"reasoning_effort": ...} (Concentrate / OpenAI). Празно = не е зададено.
QString reasoningEffort(const ModelSpec &model)
{
    const QString nested = model.extraParams.value("reasoning"_L1).toObject().value("effort"_L1).toString();
    return nested.isEmpty() ? model.extraParams.value("reasoning_effort"_L1).toString() : nested;
}

bool thinks(const ModelSpec &model)
{
    const QString effort = reasoningEffort(model);
    return !effort.isEmpty() && effort != "none"_L1;
}

QString judgeModelTooltip(const ModelSpec &model)
{
    QStringList lines{model.id, u"%1 за 1M токена (вход / изход)"_s.arg(pricePair(model.pricing))};
    if (model.isDecisionModel()) {
        lines << u"Decision модел (Decisions API): не пише текст, а оценява кандидатите с вероятности — "
                 u"при абзаци остават тези с вероятност ≥ %1, при цели отговори печели най-вероятният. "
                 u"Изходните токени не се таксуват."_s.arg(model.decisionThreshold, 0, 'f', 2);
        lines << u"Цената се сравнява с чат модел, защото Decision моделът не може да напише отговора сам."_s;
        return lines.join(u'\n');
    }
    if (thinks(model)) {
        lines << u"Мисли задължително (reasoning effort: %1): reasoning токените се таксуват като изход, "
                 u"затова всяка заявка струва повече."_s.arg(reasoningEffort(model));
    } else if (!reasoningEffort(model).isEmpty()) {
        lines << u"Без „мислене“ (reasoning effort: none)."_s;
    }
    if (model.maxTokensOverride > 0)
        lines << u"max_tokens: %1 (място за reasoning + JSON с ID-тата)"_s.arg(model.maxTokensOverride);
    return lines.join(u'\n');
}

// Слотът, чийто модел ползва рутерът или търсенето: "W1".."W3" или "Judge".
QString slotName(const AppConfig &config, const QString &role)
{
    if (role == "judge"_L1)
        return u"Judge"_s;
    for (int i = 0; i < config.workers.size(); ++i) {
        if (config.workers.at(i).role == role)
            return u"W%1"_s.arg(i + 1);
    }
    return u"W1"_s;
}

// Какви нива на „мислене“ приема моделът (от каталога — „⟳ Обнови моделите“) и какво праща обичайно
// (extra_params): напр. „none · low · high · max (обичайно none)“.
QString reasoningSupport(const ModelSpec &model)
{
    QString text;
    if (!model.reasoningKnown)
        text = u"неизвестно"_s;
    else if (model.reasoningEfforts.isEmpty())
        text = model.reasoningMandatory ? u"мисли винаги"_s : u"не мисли"_s;
    else
        text = (model.reasoningMandatory ? u"мисли винаги: "_s : QString()) + model.reasoningEfforts.join(u" · "_s);
    const QString usual = reasoningEffort(model);
    if (!usual.isEmpty())
        text += u" (обичайно %1)"_s.arg(usual);
    return text;
}

QString reasoningSupportTip(const ModelSpec &model)
{
    QStringList lines;
    if (!model.reasoningKnown) {
        lines << u"Каталогът на доставчика не казва какви нива приема моделът. Нивото, което иска видът на "
                 u"въпроса, се праща както е; ако моделът го откаже (HTTP 400), заявката се повтаря без него."_s;
    } else {
        lines << u"Нивата са от каталога на доставчика (записват се при „⟳ Обнови моделите“). Видът на въпроса "
                 u"иска ниво, а моделът получава най-близкото по-ниско, което приема."_s;
        if (model.reasoningMandatory)
            lines << u"Мисленето не може да се изключи: reasoning токените се таксуват като изход."_s;
    }
    if (!reasoningEffort(model).isEmpty())
        lines << u"„Обичайно“ е нивото от extra_params на модела — праща се, когато видът на въпроса не иска друго."_s;
    return lines.join(u'\n');
}

// Колонката „На последния въпрос“: изпратеното ниво, бележка (напр. „избрано medium“, ако е друго) и колко
// reasoning токена е изхарчил моделът. Бележката е преди токените, за да се вижда и в тясна колона.
QString effortUsedText(const QString &effort, qint64 reasoningTokens, const ModelSpec &model,
                       const QString &note = QString())
{
    QString text;
    if (!effort.isEmpty())
        text = effort;
    else if (model.reasoningKnown && model.reasoningEfforts.isEmpty() && !model.reasoningMandatory)
        text = u"не мисли"_s;
    else
        text = u"по подразбиране"_s;  // без поле за мислене в заявката — както моделът мисли сам
    if (!note.isEmpty())
        text += u" ("_s + note + u')';
    if (reasoningTokens > 0)
        text += u" · %1 reasoning токена"_s.arg(formatTokens(reasoningTokens));
    return text;
}

// Нивата на мислене по вид на въпроса (от профилите): „Код none / low / medium · Математика …“ и
// видовете без ниво — те мислят „обичайно“ (по extra_params на модела).
struct CategoryEfforts
{
    QStringList perCategory;
    QStringList usual;
};

CategoryEfforts categoryEfforts(const AppConfig &cfg)
{
    CategoryEfforts e;
    for (const QString &key : AppConfig::categoryKeys()) {
        const CategoryProfile *profile = cfg.category(key);
        if (profile && !profile->effort.isEmpty())
            e.perCategory << u"%1 %2"_s.arg(AppConfig::categoryShortTitle(key), profile->effort.join(u" / "_s));
        else
            e.usual << AppConfig::categoryShortTitle(key);
    }
    return e;
}

// Markdown импортът изчислява отстъпа между абзаците от размера на шрифта в точки;
// при шрифт в пиксели (стила по-долу) той става 0 и абзаците се сливат визуално.
void spaceParagraphs(QTextDocument *document, qreal bottomMarginPx)
{
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        if (block.textList())
            continue;  // елементите на списъци остават плътни
        QTextBlockFormat format = block.blockFormat();
        if (format.bottomMargin() >= bottomMarginPx)
            continue;
        format.setBottomMargin(bottomMarginPx);
        QTextCursor(block).setBlockFormat(format);
    }
}

void alignNumericHeaders(QTreeWidget *tree, int firstNumericColumn)
{
    for (int c = firstNumericColumn; c < tree->columnCount(); ++c)
        tree->headerItem()->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
}

} // namespace

MainWindow::MainWindow(const QString &configPath, QWidget *parent)
    : QMainWindow(parent)
    , m_configPath(configPath)
    , m_engine(new OrchestratorEngine(this))
    , m_checker(new ModelChecker(this))
{
    setWindowTitle(appName());
    resize(1180, 880);
    buildUi();
    applyStyle();

    connect(m_engine, &OrchestratorEngine::runStarted, this, &MainWindow::onRunStarted);
    connect(m_engine, &OrchestratorEngine::routeStarted, this, &MainWindow::onRouteStarted);
    connect(m_engine, &OrchestratorEngine::routeFinished, this, &MainWindow::onRouteFinished);
    connect(m_engine, &OrchestratorEngine::searchStarted, this, &MainWindow::onSearchStarted);
    connect(m_engine, &OrchestratorEngine::searchFinished, this, &MainWindow::onSearchFinished);
    connect(m_engine, &OrchestratorEngine::workerStarted, this, &MainWindow::onWorkerStarted);
    connect(m_engine, &OrchestratorEngine::workerFinished, this, &MainWindow::onWorkerFinished);
    connect(m_engine, &OrchestratorEngine::judgeStarted, this, &MainWindow::onJudgeStarted);
    connect(m_engine, &OrchestratorEngine::judgeFinished, this, &MainWindow::onJudgeFinished);
    connect(m_engine, &OrchestratorEngine::finished, this, &MainWindow::onRunFinished);
    connect(m_engine, &OrchestratorEngine::failed, this, &MainWindow::onRunFailed);
    connect(m_engine, &OrchestratorEngine::cancelled, this, &MainWindow::onRunCancelled);
    connect(m_engine, &OrchestratorEngine::logMessage, this, &MainWindow::appendLog);

    connect(m_checker, &ModelChecker::started, this, &MainWindow::onCheckerStarted);
    connect(m_checker, &ModelChecker::finished, this, &MainWindow::onCheckerFinished);
    connect(m_checker, &ModelChecker::configUpdated, this, &MainWindow::onConfigUpdated);
    connect(m_checker, &ModelChecker::logMessage, this, &MainWindow::appendLog);

    loadConfig();
    resetRunView();
    appendLog(u"Конфигурация: %1"_s.arg(QDir::toNativeSeparators(m_configPath)));
    // Фонът от предишното пускане; изтрит или повреден файл → съобщение и прозорец без фон.
    m_background->setDim(BackgroundWidget::dimFromKey(QSettings().value(kBackgroundDimKey).toString()));
    if (const QString stored = QSettings().value(kBackgroundPathKey).toString(); !stored.isEmpty())
        setBackgroundFile(stored);
    updateBackgroundMenu();
    // Имената и снимките от „🧑 Профили“, папката и записването от „💾 Записване“.
    {
        QSettings settings;
        m_userName = Avatar::cleanName(settings.value(Avatar::nameSettingsKey(Avatar::Role::User)).toString());
        m_botName = Avatar::cleanName(settings.value(Avatar::nameSettingsKey(Avatar::Role::Bot)).toString());
        m_shareUserName = settings.value(kShareUserNameKey, false).toBool() && !m_userName.isEmpty();
        m_chatFolder = settings.value(kChatFolderKey).toString().trimmed();
        m_chatAutosave = settings.value(kChatAutosaveKey, true).toBool();
    }
    restoreAvatars();
    updateChatMenu();
    populateProviderCombo();
    connect(m_providerCombo, &QComboBox::currentIndexChanged, this, &MainWindow::switchProvider);
    connect(m_judgeCombo, &QComboBox::currentIndexChanged, this, &MainWindow::switchJudge);

    if (m_config.checker.refreshOnStartup) {
        QTimer::singleShot(0, this, [this] {
            m_checkerUserInitiated = false;
            m_checker->refresh(m_configPath);
        });
    }
}

MainWindow::~MainWindow() = default;

void MainWindow::closeEvent(QCloseEvent *event)
{
    m_engine->cancel();
    m_checker->cancel();
    autosaveChat();  // обикновено вече е записан след последния отговор — тук само незаписаното
    QMainWindow::closeEvent(event);
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    // Едва сега частите на плъзгача имат истинските си размери (виж setQueryHeight).
    if (!m_queryHeightApplied) {
        m_queryHeightApplied = true;
        setQueryHeight(QSettings().value(kQueryHeightKey, kQueryDefaultHeight).toInt());
    }
}

void MainWindow::setQueryHeight(int height)
{
    // Горната част на плъзгача е полето плюс изборите под него (разликата е постоянна); долната — отговорът —
    // взема останалото. Ако прозорецът е нисък, плъзгачът смалява полето, а не отговора под минимума му.
    const QList<int> sizes = m_splitter->sizes();
    const int extra = m_questionPane->height() - m_queryEdit->height();
    const int top = extra + qMax(height, kQueryMinHeight);
    m_splitter->setSizes({top, qMax(1, sizes.value(0) + sizes.value(1) - top)});
}

// --------------------------------------------------------------- UI ----

void MainWindow::buildUi()
{
    // Централният widget рисува фона по избор („🖼 Фон“); без картинка е прозрачен.
    auto *central = new BackgroundWidget(this);
    central->setObjectName(u"background"_s);
    m_background = central;
    m_mainLayout = new QVBoxLayout(central);
    m_mainLayout->setContentsMargins(18, 14, 18, 8);
    m_mainLayout->setSpacing(10);

    // Моделите (стрелката „Модели“ показва таблицата); вдясно „⚙ Опции“. Името „Тракиа-Бенд“ е само
    // в заглавната лента на прозореца — не се повтаря тук.
    auto *header = new QHBoxLayout;
    auto *modelsRow = new QHBoxLayout;
    modelsRow->setSpacing(4);
    m_modelsToggle = new QToolButton;
    m_modelsToggle->setObjectName(u"modelsToggle"_s);
    m_modelsToggle->setText(u"Модели"_s);
    m_modelsToggle->setCheckable(true);
    m_modelsToggle->setArrowType(Qt::RightArrow);
    m_modelsToggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_modelsToggle->setAutoRaise(true);
    m_modelsToggle->setCursor(Qt::PointingHandCursor);
    m_modelsToggle->setToolTip(u"Показва или скрива таблицата с моделите: цена, нивата на мислене, които приемат, "
                               u"и с какво ниво е отговорил всеки на последния въпрос"_s);
    m_modelsLabel = new QLabel;
    m_modelsLabel->setObjectName(u"subtitle"_s);
    m_modelsLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    modelsRow->addWidget(m_modelsToggle);
    modelsRow->addWidget(m_modelsLabel, 1);
    header->addLayout(modelsRow, 1);

    m_optionsButton = new QPushButton;
    m_optionsButton->setObjectName(u"optionsButton"_s);
    m_optionsButton->setCheckable(true);
    m_optionsButton->setCursor(Qt::PointingHandCursor);
    header->addWidget(m_optionsButton, 0, Qt::AlignTop);
    m_mainLayout->addLayout(header);

    // „⚙ Опции“ — настройките, които не трябват при всеки въпрос.
    m_optionsBar = new QFrame;
    m_optionsBar->setObjectName(u"optionsBar"_s);
    auto *optionsLayout = new QVBoxLayout(m_optionsBar);
    optionsLayout->setContentsMargins(12, 8, 12, 8);
    optionsLayout->setSpacing(6);
    auto *optionsRow = new QHBoxLayout;
    optionsRow->setSpacing(8);
    auto *providerLabel = new QLabel(u"Доставчик:"_s);
    providerLabel->setObjectName(u"subtitle"_s);
    m_providerCombo = new QComboBox;
    m_providerCombo->setObjectName(u"providerCombo"_s);
    m_providerCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_providerCombo->setToolTip(u"Към кой API отиват заявките. Всеки доставчик има свой файл "
                                u"с модели и цени и свой API ключ (бутона вдясно)."_s);
    providerLabel->setBuddy(m_providerCombo);
    m_apiKeyButton = new QPushButton(u"API ключ…"_s);
    m_apiKeyButton->setObjectName(u"apiKeyButton"_s);
    m_configButton = new QPushButton(u"Конфигурация"_s);
    m_configButton->setObjectName(u"configButton"_s);
    m_configButton->setToolTip(u"Отваря папката с конфигурационния файл на доставчика"_s);
    auto *judgeLabel = new QLabel(u"Judge:"_s);
    judgeLabel->setObjectName(u"subtitle"_s);
    m_judgeCombo = new QComboBox;
    m_judgeCombo->setObjectName(u"judgeCombo"_s);
    m_judgeCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    judgeLabel->setBuddy(m_judgeCombo);
    m_refreshButton = new QPushButton(u"⟳ Обнови моделите"_s);
    m_refreshButton->setObjectName(u"refreshButton"_s);
    // „🖼 Фон ▾“: картинка зад прозореца (PNG, JPEG, GIF), колко да е приглушена, или без фон.
    m_backgroundButton = new QPushButton(u"🖼 Фон"_s);
    m_backgroundButton->setObjectName(u"backgroundButton"_s);
    auto *backgroundMenu = new QMenu(m_backgroundButton);
    backgroundMenu->setObjectName(u"backgroundMenu"_s);
    QAction *chooseAction = backgroundMenu->addAction(u"Избери картинка (PNG, JPEG, GIF)…"_s);
    chooseAction->setObjectName(u"backgroundChoose"_s);
    backgroundMenu->addSeparator();
    auto *dimGroup = new QActionGroup(backgroundMenu);
    const QList<std::pair<BackgroundWidget::Dim, QString>> dims{
        {BackgroundWidget::Dim::Light, u"Приглушаване: слабо"_s},
        {BackgroundWidget::Dim::Medium, u"Приглушаване: средно"_s},
        {BackgroundWidget::Dim::Strong, u"Приглушаване: силно"_s}};
    for (const auto &[dim, title] : dims) {
        QAction *action = backgroundMenu->addAction(title);
        action->setCheckable(true);
        action->setData(BackgroundWidget::dimKey(dim));
        action->setObjectName(u"backgroundDim_"_s + BackgroundWidget::dimKey(dim));
        dimGroup->addAction(action);
        m_dimActions << action;
        connect(action, &QAction::triggered, this, [this, dim] {
            m_background->setDim(dim);
            QSettings().setValue(kBackgroundDimKey, BackgroundWidget::dimKey(dim));
            updateBackgroundMenu();
        });
    }
    backgroundMenu->addSeparator();
    m_noBackgroundAction = backgroundMenu->addAction(u"Без фон"_s);
    m_noBackgroundAction->setObjectName(u"backgroundNone"_s);
    m_backgroundButton->setMenu(backgroundMenu);
    connect(chooseAction, &QAction::triggered, this, &MainWindow::chooseBackground);
    connect(m_noBackgroundAction, &QAction::triggered, this, [this] { setBackgroundFile(QString()); });
    // „🧑 Профили ▾“: имената и снимките — твоите до всеки въпрос, на бота — над всеки отговор.
    m_avatarButton = new QPushButton(u"🧑 Профили"_s);
    m_avatarButton->setObjectName(u"avatarButton"_s);
    auto *avatarMenu = new QMenu(m_avatarButton);
    avatarMenu->setObjectName(u"avatarMenu"_s);
    QAction *namesAction = avatarMenu->addAction(u"Имена…"_s);
    namesAction->setObjectName(u"namesAction"_s);
    connect(namesAction, &QAction::triggered, this, &MainWindow::editNames);
    avatarMenu->addSeparator();
    struct AvatarItem
    {
        Avatar::Role role;
        QString chooseTitle;
        QString clearTitle;
    };
    const AvatarItem avatarItems[] = {{Avatar::Role::User, u"Моята снимка…"_s, u"Махни моята снимка"_s},
                                      {Avatar::Role::Bot, u"Снимката на бота…"_s, u"Махни снимката на бота"_s}};
    for (const AvatarItem &item : avatarItems) {
        const Avatar::Role role = item.role;
        QAction *choose = avatarMenu->addAction(item.chooseTitle);
        choose->setObjectName(u"avatarChoose_"_s + Avatar::roleKey(role));
        connect(choose, &QAction::triggered, this, [this, role] { chooseAvatar(role); });
        m_avatarChooseActions[avatarSlot(role)] = choose;
    }
    avatarMenu->addSeparator();
    for (const AvatarItem &item : avatarItems) {
        const Avatar::Role role = item.role;
        QAction *clear = avatarMenu->addAction(item.clearTitle);
        clear->setObjectName(u"avatarClear_"_s + Avatar::roleKey(role));
        connect(clear, &QAction::triggered, this, [this, role] { setAvatarFile(role, QString()); });
        m_avatarClearActions[avatarSlot(role)] = clear;
    }
    m_avatarButton->setMenu(avatarMenu);
    // „💾 Записване ▾“: всеки разговор е .md файл в папка по избор; автоматично — след всеки отговор.
    m_chatButton = new QPushButton;
    m_chatButton->setObjectName(u"chatButton"_s);
    auto *chatMenu = new QMenu(m_chatButton);
    chatMenu->setObjectName(u"chatMenu"_s);
    m_chatAutosaveAction = chatMenu->addAction(u"Автоматично записване"_s);
    m_chatAutosaveAction->setObjectName(u"chatAutosave"_s);
    m_chatAutosaveAction->setCheckable(true);
    m_chatSaveAction = chatMenu->addAction(u"Запази този чат сега"_s);
    m_chatSaveAction->setObjectName(u"chatSaveNow"_s);
    chatMenu->addSeparator();
    QAction *chatFolderAction = chatMenu->addAction(u"Папка за чатовете…"_s);
    chatFolderAction->setObjectName(u"chatChooseFolder"_s);
    m_chatOpenAction = chatMenu->addAction(u"Отвори папката"_s);
    m_chatOpenAction->setObjectName(u"chatOpenFolder"_s);
    m_chatButton->setMenu(chatMenu);
    connect(m_chatAutosaveAction, &QAction::triggered, this, &MainWindow::setChatAutosave);
    connect(m_chatSaveAction, &QAction::triggered, this, [this] {
        QString why;
        if (saveChat(&why)) {
            statusBar()->showMessage(u"💾 Чатът е записан: %1"_s.arg(QFileInfo(m_chatFile).fileName()), 6'000);
            appendLog(u"💾 Чатът е записан: %1"_s.arg(QDir::toNativeSeparators(m_chatFile)));
        } else {
            statusBar()->showMessage(u"⚠ Чатът не е записан: %1"_s.arg(why), 15'000);
            appendLog(u"⚠ Чатът не е записан: %1"_s.arg(why));
            QMessageBox::warning(this, u"Записване на чата"_s, u"Чатът не е записан: %1."_s.arg(why));
        }
    });
    connect(chatFolderAction, &QAction::triggered, this, &MainWindow::chooseChatFolder);
    connect(m_chatOpenAction, &QAction::triggered, this, &MainWindow::openChatFolder);
    optionsRow->addWidget(providerLabel);
    optionsRow->addWidget(m_providerCombo);
    optionsRow->addWidget(m_apiKeyButton);
    optionsRow->addWidget(m_configButton);
    optionsRow->addSpacing(16);
    optionsRow->addWidget(judgeLabel);
    optionsRow->addWidget(m_judgeCombo);
    optionsRow->addStretch();
    optionsRow->addWidget(m_refreshButton);
    m_refreshHint = new QLabel;
    m_refreshHint->setObjectName(u"refreshHint"_s);
    m_refreshHint->setWordWrap(true);
    // „Изглед“ и „Чатове“ — на свой ред, за да не разширяват прозореца: фонът, профилите и записването.
    auto *appearanceRow = new QHBoxLayout;
    appearanceRow->setSpacing(8);
    auto *appearanceLabel = new QLabel(u"Изглед:"_s);
    appearanceLabel->setObjectName(u"subtitle"_s);
    auto *chatsLabel = new QLabel(u"Чатове:"_s);
    chatsLabel->setObjectName(u"subtitle"_s);
    appearanceRow->addWidget(appearanceLabel);
    appearanceRow->addWidget(m_backgroundButton);
    appearanceRow->addWidget(m_avatarButton);
    appearanceRow->addSpacing(24);
    appearanceRow->addWidget(chatsLabel);
    appearanceRow->addWidget(m_chatButton);
    appearanceRow->addStretch();
    optionsLayout->addLayout(optionsRow);
    optionsLayout->addWidget(m_refreshHint);
    optionsLayout->addLayout(appearanceRow);
    m_mainLayout->addWidget(m_optionsBar);

    // „Модели“: кой модел за какво е, цена и как „мисли“ — нивата, които приема, и с какво е отговорил.
    m_modelsPanel = new QFrame;
    m_modelsPanel->setObjectName(u"modelsPanel"_s);
    auto *modelsLayout = new QVBoxLayout(m_modelsPanel);
    modelsLayout->setContentsMargins(0, 0, 0, 0);
    modelsLayout->setSpacing(4);
    m_modelsTree = new QTreeWidget;
    m_modelsTree->setObjectName(u"modelsTree"_s);
    m_modelsTree->setHeaderLabels({u"Слот"_s, u"Модел"_s, u"Цена за 1M (вход / изход)"_s,
                                   u"Мислене: нива, които приема"_s, u"На последния въпрос"_s});
    m_modelsTree->setRootIsDecorated(false);
    m_modelsTree->setUniformRowHeights(true);
    m_modelsTree->setSelectionMode(QAbstractItemView::NoSelection);
    m_modelsTree->setFocusPolicy(Qt::NoFocus);
    // Колкото са редовете — без вертикален скрол.
    m_modelsTree->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_modelsTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_modelsTree->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    m_modelsTree->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_modelsTree->setColumnWidth(0, 215);
    m_modelsTree->setColumnWidth(1, 290);
    m_modelsTree->setColumnWidth(2, 200);
    m_modelsTree->setColumnWidth(3, 280);
    m_modelsTree->header()->setStretchLastSection(true);
    m_modelsTree->headerItem()->setToolTip(4, u"С какво ниво на мислене е отговорил моделът на последния въпрос "
                                              u"и колко reasoning токена е изхарчил"_s);
    m_effortLabel = new QLabel;
    m_effortLabel->setObjectName(u"effortLabel"_s);
    m_effortLabel->setWordWrap(true);
    modelsLayout->addWidget(m_modelsTree);
    modelsLayout->addWidget(m_effortLabel);
    m_mainLayout->addWidget(m_modelsPanel);

    // Заявка: полето и под него изборите за следващия въпрос; вдясно — „Изпрати“ и „Отказ“. Това е горната
    // част на плъзгача между въпроса и отговора (m_splitter): дръжката под изборите сменя височината на полето.
    m_questionPane = new QWidget;
    m_questionPane->setObjectName(u"questionPane"_s);
    auto *queryRow = new QHBoxLayout(m_questionPane);
    queryRow->setContentsMargins(0, 0, 0, 0);
    queryRow->setSpacing(m_mainLayout->spacing());  // както когато редът беше направо в общия layout
    auto *queryColumn = new QVBoxLayout;
    m_queryEdit = new QueryEdit;
    m_queryEdit->setObjectName(u"queryEdit"_s);
    m_queryEdit->setPlaceholderText(u"Задай въпрос… (Enter — изпращане, Shift+Enter — нов ред)"_s);
    m_queryEdit->setTabChangesFocus(true);
    m_queryEdit->setMinimumHeight(kQueryMinHeight);
    queryColumn->addWidget(m_queryEdit);
    auto *queryButtons = new QVBoxLayout;
    m_sendButton = new QPushButton(u"Изпрати"_s);
    m_sendButton->setObjectName(u"primary"_s);  // името се ползва и от стила
    m_sendButton->setCursor(Qt::PointingHandCursor);
    m_cancelButton = new QPushButton(u"Отказ"_s);
    m_cancelButton->setObjectName(u"cancelButton"_s);
    m_cancelButton->setEnabled(false);
    m_searchModeCombo = new QComboBox;
    m_searchModeCombo->setObjectName(u"webSearchCombo"_s);
    m_searchModeCombo->addItem(u"🌐 Търсене: Авто"_s, u"auto"_s);
    m_searchModeCombo->addItem(u"🌐 Търсене: Винаги"_s, u"always"_s);
    m_searchModeCombo->addItem(u"🌐 Търсене: Никога"_s, u"never"_s);
    m_searchModeCombo->setItemData(0, u"Търси се само когато въпросът иска актуални данни (цени, резултати, събития, "
                                      u"„днес“, скорошни години); код, задачи, текстове и разговор — без търсене."_s,
                                   Qt::ToolTipRole);
    m_searchModeCombo->setItemData(1, u"Търси при всеки въпрос (освен разговор)."_s, Qt::ToolTipRole);
    m_searchModeCombo->setItemData(2, u"Без търсене — по-бързо и по-евтино, но без актуални факти."_s, Qt::ToolTipRole);
    m_searchModeCombo->setCurrentIndex(qMax(0, m_searchModeCombo->findData(storedSearchMode())));
    m_categoryCombo = new QComboBox;
    m_categoryCombo->setObjectName(u"categoryCombo"_s);
    m_categoryCombo->addItem(u"🧭 Вид: Авто"_s, QString());
    for (const QString &key : AppConfig::categoryKeys())
        m_categoryCombo->addItem(u"🧭 "_s + AppConfig::categoryTitle(key), key);
    // Ръчното ниво замества нивото по вид и трудност — за worker-ите; Judge и рутерът не се променят.
    m_effortCombo = new QComboBox;
    m_effortCombo->setObjectName(u"effortCombo"_s);
    m_effortCombo->addItem(u"🧠 Мислене: Авто"_s, QString());
    m_effortCombo->addItem(u"🧠 Мислене: без (none)"_s, u"none"_s);
    m_effortCombo->addItem(u"🧠 Мислене: low"_s, u"low"_s);
    m_effortCombo->addItem(u"🧠 Мислене: medium"_s, u"medium"_s);
    m_effortCombo->addItem(u"🧠 Мислене: high"_s, u"high"_s);
    m_effortCombo->setItemData(1, u"Без мислене — най-бързо и най-евтино. Модел, който мисли задължително, получава "
                                  u"най-ниското си ниво."_s,
                               Qt::ToolTipRole);
    m_effortCombo->setItemData(2, u"Кратко мислене: малко reasoning токени — обикновено стига за код."_s,
                               Qt::ToolTipRole);
    m_effortCombo->setItemData(3, u"Повече мислене — по-бавно и по-скъпо; за трудни задачи."_s, Qt::ToolTipRole);
    m_effortCombo->setItemData(4, u"Най-много мислене — най-бавно и най-скъпо (reasoning токените се плащат като "
                                  u"изход); за най-трудните задачи."_s,
                               Qt::ToolTipRole);
    m_effortCombo->setCurrentIndex(qMax(0, m_effortCombo->findData(QSettings().value(kEffortModeKey).toString())));
    // Дължината на отговора: „Подробен“ дава на моделите повече място и време и ги моли за подробности.
    m_lengthCombo = new QComboBox;
    m_lengthCombo->setObjectName(u"lengthCombo"_s);
    m_lengthCombo->addItem(u"📏 Отговор: Обичаен"_s, u"normal"_s);
    m_lengthCombo->addItem(u"📏 Отговор: Подробен"_s, u"detailed"_s);
    m_lengthCombo->setItemData(0, u"Обичайната дължина според вида на въпроса — стегнато, по-бързо и по-евтино."_s,
                               Qt::ToolTipRole);
    m_lengthCombo->setItemData(1, u"По-дълъг отговор с обяснения и примери. Факти: три модела пишат цели отговори "
                                  u"(до %1 токена, %2 s), Judge избира един. Код, математика, стъпки и писане: "
                                  u"×2 токена и време. Разговор: ×4 токена, ×2 време. По-бавно и по-скъпо."_s
                                      .arg(OrchestratorEngine::kDetailedMaxTokens)
                                      .arg(OrchestratorEngine::kDetailedTimeoutMs / 1000),
                               Qt::ToolTipRole);
    m_lengthCombo->setToolTip(u"Дължина на отговора: Обичаен или Подробен (повече токени и време, с примери)."_s);
    m_lengthCombo->setCurrentIndex(qMax(0, m_lengthCombo->findData(QSettings().value(kAnswerLengthKey).toString())));
    auto *queryOptions = new QHBoxLayout;
    queryOptions->addWidget(m_searchModeCombo);
    queryOptions->addWidget(m_categoryCombo);
    queryOptions->addWidget(m_effortCombo);
    queryOptions->addWidget(m_lengthCombo);
    queryOptions->addStretch();
    queryColumn->addLayout(queryOptions);
    queryRow->addLayout(queryColumn, 1);
    m_sendButton->setMinimumWidth(170);
    queryButtons->addWidget(m_sendButton);
    queryButtons->addWidget(m_cancelButton);
    queryButtons->addStretch();
    queryRow->addLayout(queryButtons);

    // Етапи на оркестрацията: Маршрут → [Търсене →] W1 W2 W3 → Judge
    auto *stages = new QHBoxLayout;
    stages->setSpacing(8);
    m_routeChip = new QLabel;
    m_routeChip->setObjectName(u"chipRoute"_s);
    m_routeChip->setProperty("chip", true);
    stages->addWidget(m_routeChip);
    auto *routeArrow = new QLabel(u"→"_s);
    routeArrow->setObjectName(u"subtitle"_s);
    stages->addWidget(routeArrow);
    m_searchChip = new QLabel;
    m_searchChip->setObjectName(u"chipSearch"_s);
    m_searchChip->setProperty("chip", true);
    stages->addWidget(m_searchChip);
    m_searchArrow = new QLabel(u"→"_s);
    m_searchArrow->setObjectName(u"subtitle"_s);
    stages->addWidget(m_searchArrow);
    for (int i = 0; i < 3; ++i) {
        auto *chip = new QLabel;
        chip->setObjectName(u"chipW%1"_s.arg(i + 1));
        chip->setProperty("chip", true);
        m_workerChips << chip;
        stages->addWidget(chip);
    }
    auto *arrow = new QLabel(u"→"_s);
    arrow->setObjectName(u"subtitle"_s);
    stages->addWidget(arrow);
    m_judgeChip = new QLabel;
    m_judgeChip->setObjectName(u"chipJudge"_s);
    m_judgeChip->setProperty("chip", true);
    stages->addWidget(m_judgeChip);
    stages->addStretch();

    // Долната част на плъзгача: етапите, заглавието на отговора и самият отговор (той взема мястото).
    auto *answerPane = new QWidget;
    answerPane->setObjectName(u"answerPane"_s);
    auto *answerLayout = new QVBoxLayout(answerPane);
    answerLayout->setContentsMargins(0, 0, 0, 0);
    answerLayout->setSpacing(m_mainLayout->spacing());

    // Етапите и индикаторът за спестяването — в сгъваем раздел; стрелката го скрива, изборът се помни.
    m_stagesSection = new CollapsibleSection(u"Етапи и цена"_s);
    m_stagesSection->setObjectName(u"stagesSection"_s);
    auto *stagesPanel = new QWidget;
    auto *stagesLayout = new QVBoxLayout(stagesPanel);
    stagesLayout->setContentsMargins(0, 0, 0, 0);
    stagesLayout->setSpacing(10);
    stagesLayout->addLayout(stages);

    // Индикатор за реално спестени разходи
    auto *card = new QFrame;
    card->setObjectName(u"savingsCard"_s);
    auto *cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(16, 10, 16, 10);
    auto *cardLeft = new QVBoxLayout;
    cardLeft->setSpacing(0);
    m_savingsTitle = new QLabel(u"РЕАЛНО СПЕСТЕНИ РАЗХОДИ"_s);
    m_savingsTitle->setObjectName(u"cardTitle"_s);
    m_savingsValue = new QLabel(u"—"_s);
    m_savingsValue->setObjectName(u"savingsValue"_s);
    cardLeft->addWidget(m_savingsTitle);
    cardLeft->addWidget(m_savingsValue);
    m_savingsDetails = new QLabel;
    m_savingsDetails->setObjectName(u"savingsDetails"_s);
    m_savingsDetails->setWordWrap(true);
    m_savingsDetails->setTextInteractionFlags(Qt::TextSelectableByMouse);
    cardLayout->addLayout(cardLeft);
    cardLayout->addSpacing(24);
    cardLayout->addWidget(m_savingsDetails, 1);
    stagesLayout->addWidget(card);
    m_stagesSection->setContentWidget(stagesPanel);
    m_stagesSection->setExpanded(QSettings().value(kStagesOpenKey, true).toBool());
    answerLayout->addWidget(m_stagesSection);

    // Отговорът: заглавието казва как е получен (сглобен, избран, директен) и от кой модел е.
    auto *answerHeader = new QHBoxLayout;
    m_answerTitle = new QLabel(u"Отговор"_s);
    m_answerTitle->setObjectName(u"answerTitle"_s);
    m_answerOrigin = new QLabel;
    m_answerOrigin->setObjectName(u"answerOrigin"_s);
    m_answerOrigin->setVisible(false);
    m_conversationLabel = new QLabel;
    m_conversationLabel->setObjectName(u"conversationLabel"_s);
    m_conversationLabel->setVisible(false);
    // Бутоните с портрети — в чест на трима „предшественици“ на това, което правят.
    m_newChatButton = new PortraitButton(u"Нов разговор"_s, u":/icons/weizenbaum.png"_s, kPortraitSize);
    m_newChatButton->setObjectName(u"newChatButton"_s);
    m_newChatButton->setToolTip(u"<b>Нов разговор</b> — започва на чисто: следващият въпрос се изпраща без "
                                u"предишните.<br><br><i>В чест на Джоузеф Вайценбаум (1923–2008), създателя на "
                                u"ELIZA (1966) — първия чатбот.</i>"_s);
    m_newChatButton->setEnabled(false);
    // Превключвател: включен — пръстен и ореол около портрета.
    m_sourcesButton = new PortraitButton(u"Покажи източниците"_s, u":/icons/drinov.png"_s, kPortraitSize);
    m_sourcesButton->setObjectName(u"sourcesButton"_s);
    m_sourcesButton->setCheckable(true);
    m_sourcesButton->setChecked(QSettings().value(kShowSourcesKey, false).toBool());
    m_sourcesButton->setToolTip(u"<b>Покажи източниците</b> — под всеки отговор излизат уеб връзките, на които се "
                                u"опира; щракни пак, за да ги скриеш. Връзки има, когато е търсено в интернет "
                                u"(„🌐 Търсене“).<br><br><i>В чест на Марин Дринов (1838–1906): през юни 1879 г. по "
                                u"негово предложение библиотеката получава статут на държавно учреждение като "
                                u"Българска народна библиотека.</i>"_s);
    m_copyButton = new PortraitButton(u"Копирай"_s, u":/icons/sofroniy.png"_s, kPortraitSize);
    m_copyButton->setObjectName(u"copyButton"_s);
    m_copyButton->setToolTip(u"<b>Копирай</b> — копира последния отговор (с уеб източниците) като Markdown."
                             u"<br><br><i>В чест на Софроний Врачански (1739–1813): през 1765 г., още като Стойко "
                             u"Владиславов, той прави първия препис на „История славянобългарска“.</i>"_s);
    m_copyButton->setEnabled(false);
    answerHeader->addWidget(m_answerTitle);
    answerHeader->addWidget(m_answerOrigin);
    answerHeader->addWidget(m_conversationLabel);
    answerHeader->addStretch();
    answerHeader->addWidget(m_newChatButton);
    answerHeader->addWidget(m_sourcesButton);
    answerHeader->addWidget(m_copyButton);
    answerLayout->addLayout(answerHeader);

    m_answerView = new QTextBrowser;
    m_answerView->setObjectName(u"answerView"_s);
    // Връзките идват от модели и уеб страници: отваряме само http(s) във външния браузър —
    // никакви file:, javascript: и други схеми, и никаква навигация вътре в прегледа.
    m_answerView->setOpenLinks(false);
    answerLayout->addWidget(m_answerView, 1);

    // Плъзгачът: дръжката между двете части сменя височината на полето за въпроса, а отговорът взема
    // останалото — и при преоразмеряване на прозореца, защото само долната част се разтяга. Частите не
    // се свиват докрай: полето остава поне около два реда, а отговорът — колкото му трябва за скрола.
    m_splitter = new GripSplitter(Qt::Vertical);
    m_splitter->setObjectName(u"questionSplitter"_s);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setOpaqueResize(true);  // полетата се преоразмеряват, докато се влачи
    m_splitter->addWidget(m_questionPane);
    m_splitter->addWidget(answerPane);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setHandleToolTip(u"Плъзни надолу за по-голямо поле за въпроса, нагоре — за повече място за "
                                 u"отговора. Двоен клик — обичайната височина."_s);
    m_mainLayout->addWidget(m_splitter, 3);

    // „Под капака“
    m_debugSection = new CollapsibleSection(u"Под капака — абзаци, модели, Judge, лог"_s);
    m_debugSection->setObjectName(u"debugSection"_s);
    auto *tabs = new QTabWidget;
    tabs->setObjectName(u"debugTabs"_s);

    m_paragraphTree = new QTreeWidget;
    m_paragraphTree->setObjectName(u"paragraphTree"_s);
    m_paragraphTree->setHeaderLabels({u"ID"_s, u"Статус"_s, u"Източник (роля · модел)"_s, u"Токени"_s, u"Текст"_s});
    m_paragraphTree->setRootIsDecorated(false);
    m_paragraphTree->setAlternatingRowColors(true);
    m_paragraphTree->setUniformRowHeights(true);
    m_paragraphTree->header()->setStretchLastSection(true);
    m_paragraphTree->setColumnWidth(0, 50);
    m_paragraphTree->setColumnWidth(1, 110);
    m_paragraphTree->setColumnWidth(2, 300);
    m_paragraphTree->setColumnWidth(3, 70);
    tabs->addTab(m_paragraphTree, u"Абзаци"_s);

    m_callsTree = new QTreeWidget;
    m_callsTree->setObjectName(u"callsTree"_s);
    m_callsTree->setHeaderLabels({u"Роля"_s, u"Модел"_s, u"Статус"_s, u"Време"_s, u"Вход"_s, u"Изход"_s, u"Цена"_s});
    m_callsTree->setRootIsDecorated(false);
    m_callsTree->setAlternatingRowColors(true);
    m_callsTree->setColumnWidth(0, 200);
    m_callsTree->setColumnWidth(1, 300);
    m_callsTree->setColumnWidth(2, 150);
    alignNumericHeaders(m_callsTree, 3);  // време, вход, изход, цена — подравнени вдясно като стойностите
    tabs->addTab(m_callsTree, u"Модели и цена"_s);

    m_searchView = new QPlainTextEdit;
    m_searchView->setObjectName(u"searchView"_s);
    m_searchView->setReadOnly(true);
    m_searchView->setPlaceholderText(u"Тук се показва какво е намерило уеб търсенето: фактите, които получават "
                                     u"worker-ите и Judge, показаните източници и всички посетени страници."_s);
    tabs->addTab(m_searchView, u"Търсене"_s);

    m_judgeView = new QPlainTextEdit;
    m_judgeView->setObjectName(u"judgeView"_s);
    m_judgeView->setReadOnly(true);
    tabs->addTab(m_judgeView, u"Judge"_s);

    m_logView = new QPlainTextEdit;
    m_logView->setObjectName(u"logView"_s);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(3000);
    tabs->addTab(m_logView, u"Лог"_s);

    tabs->setMinimumHeight(220);
    m_debugSection->setContentWidget(tabs);
    m_mainLayout->addWidget(m_debugSection, 0);

    setCentralWidget(central);
    m_progress = new QProgressBar;
    m_progress->setRange(0, 0);  // неопределен прогрес
    m_progress->setTextVisible(false);
    m_progress->setFixedWidth(140);
    m_progress->setVisible(false);
    statusBar()->addPermanentWidget(m_progress);

    // Лентата „⚙ Опции“ е затворена, докато не я отвориш; таблицата „Модели“ — отворена.
    setOptionsOpen(QSettings().value(kOptionsOpenKey, false).toBool(), false);
    setModelsOpen(QSettings().value(kModelsOpenKey, true).toBool());

    // „Изпрати“ и „Нов разговор“ светят: ореол, по-силен при посочване; изгасва, когато бутонът е забранен.
    // „Копирай“ свети само при посочване, „Покажи източниците“ — и докато е включен.
    new GlowFilter(m_sendButton, QColor(0x63, 0x66, 0xf1));
    new GlowFilter(m_newChatButton, QColor(0x81, 0x8c, 0xf8));
    new GlowFilter(m_sourcesButton, QColor(0x81, 0x8c, 0xf8), true);
    new GlowFilter(m_copyButton, QColor(0x81, 0x8c, 0xf8), true);

    // Действия
    connect(m_optionsButton, &QPushButton::toggled, this, [this](bool open) { setOptionsOpen(open, true); });
    connect(m_modelsToggle, &QToolButton::toggled, this, [this](bool open) {
        setModelsOpen(open);
        QSettings().setValue(kModelsOpenKey, open);
    });
    connect(m_sendButton, &QPushButton::clicked, this, &MainWindow::sendQuery);
    connect(m_cancelButton, &QPushButton::clicked, this, &MainWindow::cancelQuery);
    connect(m_refreshButton, &QPushButton::clicked, this, &MainWindow::refreshModels);
    connect(m_apiKeyButton, &QPushButton::clicked, this, &MainWindow::editApiKey);
    connect(m_configButton, &QPushButton::clicked, this, &MainWindow::openConfigFolder);
    connect(m_copyButton, &QPushButton::clicked, this, &MainWindow::copyAnswer);
    connect(m_newChatButton, &QPushButton::clicked, this, &MainWindow::newConversation);
    connect(m_sourcesButton, &QPushButton::toggled, this, [this](bool shown) {
        QSettings().setValue(kShowSourcesKey, shown);
        renderAnswer();
    });
    connect(m_sourcesButton, &QPushButton::clicked, this, [this](bool shown) {
        m_sourcesButton->showBubble(shown ? u"Източници: показани"_s : u"Източници: скрити"_s);
    });
    connect(m_searchModeCombo, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue(kSearchModeKey, m_searchModeCombo->currentData().toString());
        updateSearchChipVisibility();
    });
    connect(m_categoryCombo, &QComboBox::currentIndexChanged, this, [this] {
        if (!m_engine->isBusy())
            resetChips();
    });
    connect(m_stagesSection, &CollapsibleSection::expandedChanged, this,
            [](bool open) { QSettings().setValue(kStagesOpenKey, open); });
    // Дръжката под полето за въпроса: новата височина се помни; двоен клик — обичайната.
    connect(m_splitter, &QSplitter::splitterMoved, this,
            [this] { QSettings().setValue(kQueryHeightKey, m_queryEdit->height()); });
    connect(m_splitter, &GripSplitter::handleDoubleClicked, this, [this] {
        QSettings().remove(kQueryHeightKey);
        setQueryHeight(kQueryDefaultHeight);
    });
    connect(m_effortCombo, &QComboBox::currentIndexChanged, this, [this] {
        QSettings().setValue(kEffortModeKey, m_effortCombo->currentData().toString());
        renderModels();  // редът под таблицата казва дали нивото е ръчно
    });
    connect(m_lengthCombo, &QComboBox::currentIndexChanged, this,
            [this] { QSettings().setValue(kAnswerLengthKey, m_lengthCombo->currentData().toString()); });
    connect(m_answerView, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        if (url.scheme() == "https"_L1 || url.scheme() == "http"_L1)
            QDesktopServices::openUrl(url);
    });
    connect(m_debugSection, &CollapsibleSection::expandedChanged, this, &MainWindow::updateDebugStretch);

    // Enter (и Ctrl+Enter) в полето изпраща; празно поле или заявка, която тече — sendQuery() не прави нищо.
    connect(m_queryEdit, &QueryEdit::sendRequested, this, &MainWindow::sendQuery);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escape, &QShortcut::activated, this, &MainWindow::cancelQuery);
}

void MainWindow::applyStyle()
{
    // Цветовете са подбрани да се четат и в светла, и в тъмна тема (Fusion следва палитрата на ОС).
    QString style = uR"(
        QLabel#subtitle { color: #8a94a6; }
        QLabel#sectionTitle, QLabel#answerTitle { font-size: 14px; font-weight: 600; }
        QPlainTextEdit, QTextBrowser, QTreeWidget { border: 1px solid #c3c9d4; border-radius: 8px; padding: 4px;
                                                    background: palette(base); }
        QTreeWidget { alternate-background-color: rgba(127, 127, 127, 0.10); }
        QTextBrowser { font-size: 14px; padding: 8px 10px; }
        QPushButton { padding: 6px 14px; border-radius: 6px; }
        QPushButton#primary { background: #4f46e5; color: white; font-weight: 600; border: none; padding: 9px 26px; }
        QPushButton#primary:hover { background: #6366f1; }
        QPushButton#primary:pressed { background: #4338ca; }
        QPushButton#primary:disabled { background: #a5b4fc; }
        QLabel[chip="true"] { border: 1px solid #94a3b8; border-radius: 11px; padding: 3px 10px; }
        QLabel[chip="true"][state="idle"] { color: #8a94a6; }
        QLabel[chip="true"][state="running"] { border-color: #f59e0b; color: #d97706; }
        QLabel[chip="true"][state="ok"] { border-color: #22c55e; color: #16a34a; }
        QLabel[chip="true"][state="warn"] { border-color: #f59e0b; color: #d97706; }
        QLabel[chip="true"][state="error"] { border-color: #ef4444; color: #dc2626; }
        QLabel[chip="true"][state="skipped"] { border-style: dashed; color: #8a94a6; }
        QFrame#savingsCard { border: 1px solid #a5b4fc; border-radius: 10px; background: rgba(79, 70, 229, 0.07); }
        QLabel#cardTitle { color: #8a94a6; font-size: 11px; font-weight: 600; }
        QLabel#savingsValue { font-size: 24px; font-weight: 700; }
        QLabel#savingsValue[state="good"] { color: #16a34a; }
        QLabel#savingsValue[state="bad"] { color: #dc2626; }
        QLabel#savingsDetails { color: #8a94a6; }
        QLabel#conversationLabel, QLabel#answerOrigin, QLabel#refreshHint, QLabel#effortLabel { color: #8a94a6; }
        QToolButton#sectionToggle { font-weight: 600; border: none; padding: 4px 2px; }
        QToolButton#modelsToggle { color: #8a94a6; border: none; padding: 0px 2px; }
        QFrame#optionsBar { border: 1px solid #c3c9d4; border-radius: 8px; }
        QPushButton#optionsButton { padding: 6px 12px; }
    )"_s;
    if (m_background && m_background->hasImage()) {
        // С фон: полетата, таблиците и лентата „⚙ Опции“ са леко прозрачни — картинката се вижда през тях,
        // а текстът остава четлив (основата им е в цвета на темата).
        const auto rgba = [](QColor color, double alpha) {
            return u"rgba(%1, %2, %3, %4)"_s.arg(color.red()).arg(color.green()).arg(color.blue()).arg(alpha);
        };
        const QPalette colors = QApplication::palette();
        style += u"QPlainTextEdit, QTextBrowser, QTreeWidget { background: %1; }\n"
                 u"QFrame#optionsBar { background: %2; }\n"_s
                     .arg(rgba(colors.color(QPalette::Base), kPanelOpacity),
                          rgba(colors.color(QPalette::Window), kPanelOpacity));
    }
    setStyleSheet(style);
}

bool MainWindow::setBackgroundFile(const QString &path, QString *error)
{
    QSettings settings;
    QString why;
    bool ok = true;
    if (path.isEmpty()) {
        m_background->clearImage();
        settings.remove(kBackgroundPathKey);
    } else {
        ok = m_background->setImageFile(path, &why);
        if (ok)
            settings.setValue(kBackgroundPathKey, path);
        else
            settings.remove(kBackgroundPathKey);  // при следващото пускане — без фон и без същото съобщение
    }
    applyStyle();
    updateBackgroundMenu();
    if (!ok) {
        statusBar()->showMessage(u"Фонът не е зареден: "_s + why, 15'000);
        appendLog(u"⚠ Фон: %1 — прозорецът остава без фон"_s.arg(why));
    } else if (!path.isEmpty()) {
        statusBar()->showMessage(u"Фон: %1%2"_s.arg(QFileInfo(path).fileName(),
                                                    m_background->isAnimated() ? u" (анимация)"_s : QString()),
                                 5'000);
    }
    if (error)
        *error = why;
    return ok;
}

void MainWindow::chooseBackground()
{
    const QString start = m_background->hasImage()
                              ? QFileInfo(m_background->imagePath()).absolutePath()
                              : QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString file = QFileDialog::getOpenFileName(this, u"Фон на прозореца"_s, start,
                                                      u"Картинки (*.png *.jpg *.jpeg *.gif)"_s);
    if (file.isEmpty())
        return;
    QString error;
    if (!setBackgroundFile(file, &error))
        QMessageBox::warning(this, u"Фон"_s, u"Картинката не е заредена: %1."_s.arg(error));
}

void MainWindow::updateBackgroundMenu()
{
    const QString current = BackgroundWidget::dimKey(m_background->dim());
    for (QAction *action : std::as_const(m_dimActions))
        action->setChecked(action->data().toString() == current);
    const bool has = m_background->hasImage();
    m_noBackgroundAction->setEnabled(has);
    const QString dimTitle = current == "light"_L1 ? u"слабо"_s : current == "strong"_L1 ? u"силно"_s : u"средно"_s;
    m_backgroundButton->setToolTip(
        has ? u"Фон: %1%2 · приглушаване: %3\nФайлът не се копира — ако го преместиш или изтриеш, прозорецът "
              u"остава без фон."_s
                  .arg(QDir::toNativeSeparators(m_background->imagePath()),
                       m_background->isAnimated() ? u" (анимация)"_s : QString(), dimTitle)
            : u"Фон на прозореца: картинка PNG, JPEG или анимиран GIF. Приглушаването (слабо, средно, силно) "
              u"пази текста четлив."_s);
}

bool MainWindow::setAvatarFile(Avatar::Role role, const QString &path, QString *error)
{
    const QString who = avatarOwner(role);
    QSettings settings;
    QString why;
    bool ok = true;
    if (path.isEmpty()) {
        m_avatarImages[avatarSlot(role)] = QImage();
        settings.remove(Avatar::settingsKey(role));
        QFile::remove(Avatar::storagePath(role));  // копието е на приложението; оригиналът не се пипа
        statusBar()->showMessage(u"%1 е махната."_s.arg(who), 4'000);
    } else {
        // Копие (квадрат до 256 px, PNG) в папката на конфигурацията; при грешка старото копие остава.
        const QString target = Avatar::storagePath(role);
        QImage stored;
        ok = Avatar::importFile(path, target, &why);
        if (ok) {
            stored = Avatar::readImage(target, &why);
            ok = !stored.isNull();
        }
        if (ok) {
            m_avatarImages[avatarSlot(role)] = stored;
            settings.setValue(Avatar::settingsKey(role), target);
            statusBar()->showMessage(u"%1: %2"_s.arg(who, QFileInfo(path).fileName()), 5'000);
        } else {
            statusBar()->showMessage(u"%1 не е сменена: %2"_s.arg(who, why), 15'000);
            appendLog(u"⚠ %1 не е сменена: %2 — остава предишната"_s.arg(who, why));
        }
    }
    updateAvatarMenu();
    refreshConversationView();
    if (error)
        *error = why;
    return ok;
}

QImage MainWindow::avatarImage(Avatar::Role role) const
{
    return m_avatarImages[avatarSlot(role)];
}

void MainWindow::chooseAvatar(Avatar::Role role)
{
    const QString title = role == Avatar::Role::User ? u"Моята профилна снимка"_s : u"Профилна снимка на бота"_s;
    const QString file = QFileDialog::getOpenFileName(
        this, title, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation), Avatar::fileDialogFilter());
    if (file.isEmpty())
        return;
    QString error;
    if (!setAvatarFile(role, file, &error))
        QMessageBox::warning(this, title, u"Снимката не е сменена: %1."_s.arg(error));
}

void MainWindow::restoreAvatars()
{
    QSettings settings;
    for (const Avatar::Role role : {Avatar::Role::User, Avatar::Role::Bot}) {
        const QString stored = settings.value(Avatar::settingsKey(role)).toString();
        if (stored.isEmpty())
            continue;
        QString why;
        const QImage image = Avatar::readImage(stored, &why);
        if (image.isNull()) {
            settings.remove(Avatar::settingsKey(role));  // при следващото пускане — без същото съобщение
            statusBar()->showMessage(u"%1 не е заредена: %2"_s.arg(avatarOwner(role), why), 15'000);
            appendLog(u"⚠ %1 не е заредена: %2 — избери я пак от „⚙ Опции → 🧑 Профили“"_s.arg(avatarOwner(role),
                                                                                                 why));
            continue;
        }
        m_avatarImages[avatarSlot(role)] = Avatar::squareCrop(image, Avatar::kStoredSide);
    }
    updateAvatarMenu();
}

void MainWindow::updateAvatarMenu()
{
    QStringList state;
    for (const Avatar::Role role : {Avatar::Role::User, Avatar::Role::Bot}) {
        const QImage &image = m_avatarImages[avatarSlot(role)];
        const bool has = !image.isNull();
        m_avatarChooseActions[avatarSlot(role)]->setIcon(has ? QIcon(QPixmap::fromImage(Avatar::circular(image, 64)))
                                                             : QIcon());
        m_avatarClearActions[avatarSlot(role)]->setEnabled(has);
        const QString photo = has ? u"със снимка"_s : u"без снимка"_s;
        state << (role == Avatar::Role::User
                      ? u"ти — %1, %2"_s.arg(m_userName.isEmpty() ? u"без име („Въпрос:“)"_s : m_userName, photo)
                      : u"ИИ — %1, %2"_s.arg(botName(), photo));
    }
    m_avatarButton->setToolTip(
        u"Профили в разговора: твоето име и снимка — пред всеки въпрос, а името и снимката на ИИ — над всеки "
        u"отговор.\nСега: %1.\nКартинката (%2) се изрязва на кръг и се пази като копие, така че оригиналът може "
        u"да се мести или трие."_s.arg(state.join(u"; "_s), Avatar::formatNames()));
}

void MainWindow::insertAvatars(QTextDocument *document) const
{
    const qreal dpr = m_answerView->devicePixelRatioF();
    for (const Avatar::Role role : {Avatar::Role::User, Avatar::Role::Bot}) {
        const QImage &image = m_avatarImages[avatarSlot(role)];
        QTextImageFormat format;
        if (!image.isNull()) {
            // Кръгът точно в пикселите на екрана (devicePixelRatio): остър и без мащабиране при рисуването.
            const QString name = u"avatar:"_s + Avatar::roleKey(role);
            QImage circle = Avatar::circular(image, int(std::ceil(kAvatarSize * dpr)));
            circle.setDevicePixelRatio(dpr);
            document->addResource(QTextDocument::ImageResource, QUrl(name), circle);
            format.setName(name);
            format.setWidth(kAvatarSize);
            format.setHeight(kAvatarSize);
            format.setVerticalAlignment(QTextCharFormat::AlignMiddle);
        }
        const QString marker(role == Avatar::Role::User ? kUserAvatarMarker : kBotAvatarMarker);
        for (QTextCursor cursor = document->find(marker); !cursor.isNull(); cursor = document->find(marker, cursor)) {
            QTextBlockFormat block = cursor.blockFormat();
            if (role == Avatar::Role::User)
                block.setProperty(kQuestionBlockProperty, true);  // за превъртането до последния въпрос
            else
                block.setBottomMargin(2.0);  // редът с името на бота стои плътно над отговора
            cursor.setBlockFormat(block);
            if (!image.isNull()) {
                cursor.insertImage(format);  // замества маркера; интервалът след него остава
            } else {
                // Без снимка: маркерът и интервалът след него (renderConversation ги слага заедно) изчезват.
                cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
            }
        }
    }
}

void MainWindow::refreshConversationView()
{
    if (m_shownTurns < 0)
        return;  // празен преглед (подсказката) или грешка без разговор — няма къде да има снимки
    const int scroll = m_answerView->verticalScrollBar()->value();
    renderConversation(m_shownQuestion, m_shownMarkdown, m_shownTurns, false);
    QTimer::singleShot(0, this, [this, scroll] { m_answerView->verticalScrollBar()->setValue(scroll); });
}

// ------------------------------------------------------------ имена ----

QString MainWindow::botName() const
{
    return m_botName.isEmpty() ? Avatar::defaultBotName() : m_botName;
}

void MainWindow::setNames(const QString &user, const QString &bot, bool shareUserName)
{
    m_userName = Avatar::cleanName(user);
    m_botName = Avatar::cleanName(bot);
    m_shareUserName = shareUserName && !m_userName.isEmpty();
    QSettings settings;
    const auto store = [&settings](const QString &key, const QString &value) {
        if (value.isEmpty())
            settings.remove(key);
        else
            settings.setValue(key, value);
    };
    store(Avatar::nameSettingsKey(Avatar::Role::User), m_userName);
    store(Avatar::nameSettingsKey(Avatar::Role::Bot), m_botName);
    settings.setValue(kShareUserNameKey, m_shareUserName);
    if (!m_chatTurns.isEmpty())
        m_chatDirty = true;  // записаният чат получава новите имена при следващото записване
    updateAvatarMenu();
    refreshConversationView();
    statusBar()->showMessage(
        u"Имена: ти — %1, ИИ — %2%3"_s.arg(m_userName.isEmpty() ? u"без име"_s : m_userName, botName(),
                                          m_shareUserName ? u" (ИИ знае и твоето име)"_s : QString()),
        6'000);
}

void MainWindow::editNames()
{
    QDialog dialog(this);
    dialog.setObjectName(u"namesDialog"_s);
    dialog.setWindowTitle(u"Имена"_s);
    auto *hint = new QLabel(u"Твоето име е пред всеки въпрос, а името на ИИ — над всеки отговор. Името на ИИ се "
                            u"казва и на моделите, за да се представят с него."_s);
    hint->setObjectName(u"subtitle"_s);
    hint->setWordWrap(true);
    auto *userEdit = new QLineEdit(m_userName);
    userEdit->setObjectName(u"userNameEdit"_s);
    userEdit->setMaxLength(Avatar::kMaxNameLength);
    userEdit->setPlaceholderText(u"празно — „Въпрос:“"_s);
    auto *botEdit = new QLineEdit(m_botName);
    botEdit->setObjectName(u"botNameEdit"_s);
    botEdit->setMaxLength(Avatar::kMaxNameLength);
    botEdit->setPlaceholderText(Avatar::defaultBotName());
    auto *share = new QCheckBox(u"ИИ да знае и моето име"_s);
    share->setObjectName(u"shareUserName"_s);
    share->setChecked(m_shareUserName);
    share->setToolTip(u"Името ти се праща към доставчика (%1) с всеки въпрос, за да може ИИ да се обръща към теб "
                      u"по име. Без отметката то е само в прозореца и в записаните чатове."_s
                          .arg(m_config.provider.name));
    const auto updateShare = [userEdit, share] { share->setEnabled(!userEdit->text().trimmed().isEmpty()); };
    connect(userEdit, &QLineEdit::textChanged, share, updateShare);
    updateShare();
    auto *form = new QFormLayout;
    form->addRow(u"Твоето име:"_s, userEdit);
    form->addRow(u"Името на ИИ:"_s, botEdit);
    form->addRow(QString(), share);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(hint);
    layout->addLayout(form);
    layout->addWidget(buttons);
    dialog.resize(460, dialog.sizeHint().height());
    if (dialog.exec() == QDialog::Accepted)
        setNames(userEdit->text(), botEdit->text(), share->isEnabled() && share->isChecked());
}

// ---------------------------------------------------------- чатове ----

QString MainWindow::chatFolder() const
{
    return m_chatFolder.isEmpty() ? ChatArchive::defaultFolder() : QDir::cleanPath(m_chatFolder);
}

void MainWindow::setChatFolder(const QString &folder)
{
    const QString chosen = folder.trimmed().isEmpty() ? QString() : QDir::cleanPath(QDir(folder.trimmed()).absolutePath());
    m_chatFolder = chosen.isEmpty() || ChatArchive::samePath(chosen, ChatArchive::defaultFolder()) ? QString() : chosen;
    QSettings settings;
    if (m_chatFolder.isEmpty())
        settings.remove(kChatFolderKey);
    else
        settings.setValue(kChatFolderKey, m_chatFolder);
    if (!m_chatTurns.isEmpty())
        m_chatDirty = true;  // текущият разговор отива в новата папка при следващото записване
    updateChatMenu();
    statusBar()->showMessage(u"Чатовете ще се записват в „%1“."_s.arg(QDir::toNativeSeparators(chatFolder())), 8'000);
}

void MainWindow::setChatAutosave(bool on)
{
    m_chatAutosave = on;
    QSettings().setValue(kChatAutosaveKey, on);
    updateChatMenu();
    statusBar()->showMessage(on ? u"Автоматично записване: след всеки отговор, при „Нов разговор“ и при затваряне."_s
                                : u"Автоматичното записване е изключено — „Запази този чат сега“ записва ръчно."_s,
                             8'000);
    if (on)
        autosaveChat();  // незаписаното досега — веднага
}

bool MainWindow::saveChat(QString *error)
{
    QString why;
    bool ok = false;
    if (m_chatTurns.isEmpty()) {
        why = u"няма разговор за записване"_s;
    } else {
        const QString folder = chatFolder();
        // Един файл на разговор: същият, докато папката е същата; иначе — ново име в новата папка.
        QString path = m_chatFile;
        if (path.isEmpty() || !ChatArchive::samePath(QFileInfo(path).absolutePath(), folder))
            path = ChatArchive::uniquePath(folder, ChatArchive::fileName(m_chatStarted, m_chatTurns.constFirst().question),
                                           m_chatFile);
        ok = ChatArchive::save(path, ChatArchive::toMarkdown(currentChat()), &why);
        if (ok) {
            m_chatFile = path;
            m_chatDirty = false;
        }
    }
    updateChatMenu();
    if (error)
        *error = why;
    return ok;
}

bool MainWindow::autosaveChat(QString *error)
{
    if (!m_chatAutosave || !m_chatDirty || m_chatTurns.isEmpty())
        return true;
    QString why;
    if (saveChat(&why)) {
        appendLog(u"💾 Чатът е записан: %1"_s.arg(QDir::toNativeSeparators(m_chatFile)));
        return true;
    }
    statusBar()->showMessage(u"⚠ Чатът не е записан: %1"_s.arg(why), 15'000);
    appendLog(u"⚠ Чатът не е записан: %1 — избери друга папка от „⚙ Опции → 💾 Записване“"_s.arg(why));
    if (error)
        *error = why;
    return false;
}

ChatArchive::Chat MainWindow::currentChat() const
{
    ChatArchive::Chat chat;
    chat.app = appName();
    chat.userName = m_userName;
    chat.botName = botName();
    chat.provider = m_config.provider.name;
    chat.startedAt = m_chatStarted;
    chat.turns = m_chatTurns;
    return chat;
}

void MainWindow::chooseChatFolder()
{
    // Диалогът тръгва от най-близката съществуваща папка (папката по подразбиране може още да я няма).
    QDir start(chatFolder());
    while (!start.exists() && start.cdUp()) {
    }
    const QString folder = QFileDialog::getExistingDirectory(this, u"Папка за чатовете"_s, start.absolutePath());
    if (!folder.isEmpty())
        setChatFolder(folder);
}

void MainWindow::openChatFolder()
{
    const QString folder = chatFolder();
    if (!QDir().mkpath(folder)) {
        QMessageBox::warning(this, u"Чатове"_s,
                             u"Папката „%1“ не може да се създаде."_s.arg(QDir::toNativeSeparators(folder)));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void MainWindow::updateChatMenu()
{
    const QString folder = QDir::toNativeSeparators(chatFolder());
    m_chatButton->setText(m_chatAutosave ? u"💾 Записване: авто"_s : u"💾 Записване: ръчно"_s);
    {
        const QSignalBlocker blocker(m_chatAutosaveAction);
        m_chatAutosaveAction->setChecked(m_chatAutosave);
    }
    m_chatSaveAction->setEnabled(!m_chatTurns.isEmpty());
    m_chatOpenAction->setText(u"Отвори папката (%1)"_s.arg(menuPath(folder)));
    QString tip = u"Всеки разговор се записва като .md файл (чете се във всеки редактор) в папката:\n%1\n"_s.arg(folder);
    tip += m_chatAutosave ? u"Автоматично: след всеки отговор, така че при „Нов разговор“ и при затваряне на прозореца "
                            u"чатът вече е записан."_s
                          : u"Ръчно: „Запази този чат сега“."_s;
    if (!m_chatFile.isEmpty())
        tip += u"\nТекущият чат: %1"_s.arg(QFileInfo(m_chatFile).fileName());
    m_chatButton->setToolTip(tip);
}

// ---------------------------------------------------- конфигурация ----

void MainWindow::loadConfig()
{
    QString error;
    if (!AppConfig::ensureConfigFile(m_configPath, &error))
        appendLog(u"⚠ %1"_s.arg(error));

    AppConfig config;
    if (!AppConfig::loadFile(m_configPath, &config, &error)) {
        QMessageBox::warning(this, u"Конфигурация"_s,
                             u"%1\n\nИзползва се вградената конфигурация по подразбиране "
                             u"(файлът не е променен)."_s.arg(error));
        config = AppConfig::builtInDefaults();
    }
    applyConfig(config);
}

void MainWindow::applyConfig(const AppConfig &config)
{
    m_config = config;
    m_engine->setConfig(config);

    QStringList workers;
    QStringList details;
    for (int i = 0; i < config.workers.size(); ++i) {
        const WorkerSlot &slot = config.workers.at(i);
        workers << shortModel(slot.model.id);
        details << u"W%1 %2: %3 ($%4 / $%5 за 1M)"_s.arg(i + 1)
                       .arg(AppConfig::roleTitle(slot.role), slot.model.id)
                       .arg(slot.model.pricing.inputPerMillion)
                       .arg(slot.model.pricing.outputPerMillion);
    }
    details << u"Judge: %1 ($%2 / $%3 за 1M)%4"_s.arg(config.judge.id)
                   .arg(config.judge.pricing.inputPerMillion)
                   .arg(config.judge.pricing.outputPerMillion)
                   .arg(config.judgePinned ? u" — избран ръчно"_s : QString());
    m_modelsLabel->setText(u"%1 · Workers: %2 · Judge: %3"_s.arg(config.provider.name,
                                                                 workers.join(u", "_s),
                                                                 shortModel(config.judge.id)));
    m_modelsLabel->setToolTip(details.join(u'\n'));

    // Какво сменя „Обнови моделите“: четирите слота. Видовете въпроси нямат свои модели.
    QStringList workerSlots;
    for (int i = 0; i < config.workers.size(); ++i) {
        workerSlots << u"W%1 %2"_s.arg(i + 1).arg(
            AppConfig::roleTitle(config.workers.at(i).role).section(u' ', 0, 0));
    }
    const QString catalogHost = QUrl(config.checker.sourceUrl).host();
    QString pick = config.judgePinned
                       ? u"за %1 (Judge е избран ръчно и не се сменя)"_s.arg(workerSlots.join(u", "_s))
                       : u"за %1 и Judge"_s.arg(workerSlots.join(u", "_s));
    pick = config.checker.autoApply ? u"избира най-изгодните модели "_s + pick
                                    : u"показва най-изгодните модели "_s + pick
                                          + u", без да ги сменя (model_checker.auto_apply: false)"_s;
    QStringList uses;
    if (config.router.enabled)
        uses << u"рутерът (🧭) е моделът на %1"_s.arg(slotName(config, config.router.modelRole));
    if (config.webSearch.isAvailable())
        uses << u"търсенето (🌐) — на %1"_s.arg(slotName(config, config.webSearch.searcher));
    const QString refreshText =
        u"⟳ Обнови моделите тегли каталога с цените (%1), %2 и записва цените и нивата на мислене. Видовете "
        u"въпроси (🧭 Код, Математика, …) нямат свои модели — ползват тези четири%3."_s
            .arg(catalogHost.isEmpty() ? config.checker.sourceUrl : catalogHost, pick,
                 uses.isEmpty() ? QString() : u"; "_s + uses.join(u", "_s));
    m_refreshHint->setText(refreshText);
    m_refreshButton->setToolTip(refreshText);
    renderModels();

    // Пътят до файла не се показва в лентата за състоянието — той е в подсказката на „Конфигурация“.
    QString configTip = u"Отваря папката с конфигурационния файл на доставчика:\n%1"_s.arg(
        QDir::toNativeSeparators(m_configPath));
    const QDateTime updated = QDateTime::fromString(config.checker.lastUpdated, Qt::ISODate);
    if (updated.isValid())
        configTip += u"\nЦени от %1"_s.arg(QLocale().toString(updated.toLocalTime(), QLocale::ShortFormat));
    m_configButton->setToolTip(configTip);

    if (!m_engine->isBusy())
        resetChips();
    updateApiKeyState();
    updateWebSearchState();
    updateCategoryState();
    updateEffortState();
    populateJudgeCombo();
}

void MainWindow::updateCategoryState()
{
    const QString modes = u"Разговор — един модел, без Judge и без търсене; Факти и обяснения — три роли → абзаци, "
                          u"Judge избира и подрежда; Код, Математика, Стъпки и таблици, Писане — три цели отговора, "
                          u"Judge избира най-добрия."_s;
    m_categoryCombo->setToolTip(
        m_config.router.enabled
            ? u"Авто: евтиният рутер (%1) определя вида на въпроса, нуждата от търсене и трудността; поздравите и "
              u"благодарностите се разпознават без него.\nРъчният избор пропуска анализа на вида — за проба на "
              u"режимите.\n%2"_s.arg(shortModel(m_config.routerModel().id), modes)
            : u"Рутерът е изключен (router.enabled: false): Авто = „Факти и обяснения“; поздравите се разпознават "
              u"локално.\nРъчният избор — за проба на режимите.\n%1"_s.arg(modes));
}

void MainWindow::updateEffortState()
{
    const CategoryEfforts e = categoryEfforts(m_config);
    QString autoText = e.perCategory.isEmpty()
                           ? u"Авто: видовете въпроси не искат ниво — всеки модел мисли „обичайно“ (по extra_params)."_s
                           : u"Авто: по вида и трудността (1 / 2 / 3) — %1"_s.arg(e.perCategory.join(u" · "_s));
    if (!e.perCategory.isEmpty() && !e.usual.isEmpty())
        autoText += u"; %1 — „обичайно“ за всеки модел."_s.arg(e.usual.join(u", "_s));
    else if (!e.perCategory.isEmpty())
        autoText += u"."_s;
    m_effortCombo->setItemData(0, autoText, Qt::ToolTipRole);
    m_effortCombo->setToolTip(
        u"Колко да „мислят“ worker-ите, преди да отговорят.\n%1\nРъчното ниво важи за всички worker-и на "
        u"следващите въпроси, при всеки вид. Всеки модел получава най-близкото ниво, което приема (виж таблицата "
        u"„Модели“). Judge и рутерът не се променят.\nПо-високо ниво = по-бавно и по-скъпо: reasoning токените се "
        u"плащат като изход."_s.arg(autoText));
}

SearchMode MainWindow::searchMode() const
{
    const QString mode = m_searchModeCombo->currentData().toString();
    return mode == "always"_L1 ? SearchMode::Always : mode == "never"_L1 ? SearchMode::Never : SearchMode::Auto;
}

QString MainWindow::workerTitle(int index) const
{
    if (m_routeKnown && m_route.mode == "whole"_L1)
        return u"Отговор"_s;
    if (m_routeKnown && m_route.mode == "direct"_L1)
        return u"Разговор"_s;
    return index >= 0 && index < m_config.workers.size() ? AppConfig::roleTitle(m_config.workers.at(index).role)
                                                         : QString();
}

void MainWindow::populateJudgeCombo()
{
    const QSignalBlocker blocker(m_judgeCombo);
    m_judgeCombo->clear();

    const QString autoId = m_config.autoJudgeId();
    m_judgeCombo->addItem(autoId.isEmpty() ? u"Авто (ModelChecker)"_s : u"Авто · %1"_s.arg(shortModel(autoId)),
                          QString());
    m_judgeCombo->setItemData(
        0,
        u"ModelChecker избира Judge при всяка проверка на цените: най-евтиния от семействата в "
        u"model_checker.judge.allow, само сред модели с изключено „мислене“.%1"_s
            .arg(autoId.isEmpty() ? u"\nИзборът ще стане при следващата проверка."_s : u"\nСега: %1"_s.arg(autoId)),
        Qt::ToolTipRole);
    for (const JudgeOption &option : std::as_const(m_config.judgeOptions)) {
        m_judgeCombo->addItem(u"%1 · %2%3"_s.arg(option.title, pricePair(option.model.pricing),
                                                 option.model.isDecisionModel() ? u" · вероятности"_s
                                                 : thinks(option.model)         ? u" · мисли"_s
                                                                                : QString()),
                              option.model.id);
        m_judgeCombo->setItemData(m_judgeCombo->count() - 1, judgeModelTooltip(option.model), Qt::ToolTipRole);
    }

    int current = 0;
    if (m_config.judgePinned && m_config.judge.isValid()) {
        current = m_judgeCombo->findData(m_config.judge.id);
        if (current < 1) {  // вписан ръчно в конфигурацията, не е от judge_options
            m_judgeCombo->addItem(u"Ръчно · %1"_s.arg(shortModel(m_config.judge.id)), m_config.judge.id);
            current = m_judgeCombo->count() - 1;
            m_judgeCombo->setItemData(current, judgeModelTooltip(m_config.judge), Qt::ToolTipRole);
        }
    }
    m_judgeCombo->setCurrentIndex(current);
    updateJudgeComboState();
}

void MainWindow::updateJudgeComboState()
{
    const bool hasOptions = !m_config.judgeOptions.isEmpty();
    m_judgeCombo->setEnabled(hasOptions && !m_engine->isBusy() && !m_checker->isRunning());
    QString tip = hasOptions
                      ? u"Кой модел подбира абзаците. „Авто“ = изборът на ModelChecker; другите са от "
                        u"judge_options в конфигурацията и ModelChecker не ги сменя."_s
                      : u"%1 няма варианти за Judge (judge_options в конфигурацията) — Judge се избира "
                        u"от ModelChecker или в полето judge."_s.arg(m_config.provider.name);
    if (hasOptions && m_checker->isRunning())
        tip += u"\nИзчакай проверката на цените (ModelChecker) да завърши."_s;
    m_judgeCombo->setToolTip(tip);
}

void MainWindow::switchJudge(int index)
{
    if (index < 0)
        return;
    if (m_engine->isBusy() || m_checker->isRunning()) {  // менюто е забранено тогава — за всеки случай
        populateJudgeCombo();
        return;
    }

    const QString modelId = m_judgeCombo->itemData(index).toString();
    const bool toAuto = modelId.isEmpty();
    if (toAuto ? !m_config.judgePinned : (m_config.judgePinned && m_config.judge.id == modelId))
        return;  // вече е избран (вкл. ръчно вписания модел)

    // Изборът се прилага върху файла такъв, какъвто е на диска (може да е редактиран отвън);
    // файл, който не се чете (тогава се ползват вградените настройки), не се презаписва.
    AppConfig config;
    QString error;
    if (!AppConfig::loadFile(m_configPath, &config, &error)) {
        QMessageBox::warning(this, u"Judge"_s, u"%1\n\nJudge не е сменен."_s.arg(error));
        populateJudgeCombo();
        return;
    }
    bool restored = false;
    if (toAuto) {
        restored = config.unpinJudge();
    } else if (!config.pinJudge(modelId)) {
        applyConfig(config);  // вариантът е махнат от файла междувременно — показваме файла
        return;
    }

    // Записваме веднага: ModelChecker чете файла и при следващата проверка не сменя закачения Judge.
    if (!config.saveFile(m_configPath, &error)) {
        QMessageBox::warning(this, u"Judge"_s, u"%1\n\nJudge не е сменен."_s.arg(error));
        populateJudgeCombo();
        return;
    }
    applyConfig(config);

    if (m_config.judgePinned) {
        const JudgeOption *option = m_config.currentJudgeOption();
        appendLog(u"Judge: %1 (%2, %3 за 1M) — избран ръчно, ModelChecker няма да го сменя"_s.arg(
            option ? option->title : m_config.judge.id, m_config.judge.id, pricePair(m_config.judge.pricing)));
        statusBar()->showMessage(thinks(m_config.judge)
                                     ? u"Judge: %1 — мисли задължително, затова всяка заявка струва повече"_s.arg(
                                           option ? option->title : m_config.judge.id)
                                     : u"Judge: %1"_s.arg(option ? option->title : m_config.judge.id),
                                 12'000);
        return;
    }
    appendLog(restored ? u"Judge: Авто — %1 (последният избор на ModelChecker)"_s.arg(m_config.judge.id)
                       : u"Judge: Авто — ModelChecker ще избере Judge при следващата проверка на цените"_s);
    statusBar()->showMessage(u"Judge: Авто (ModelChecker)"_s, 12'000);
    if (m_config.checker.refreshOnStartup) {  // актуален избор и цени веднага
        m_checkerUserInitiated = false;
        m_checker->refresh(m_configPath);
    }
}

void MainWindow::updateWebSearchState()
{
    const WebSearchSettings &search = m_config.webSearch;
    const bool available = search.isAvailable();
    m_searchModeCombo->setEnabled(available && !m_engine->isBusy());
    updateSearchChipVisibility();
    if (!available) {
        m_searchModeCombo->setToolTip(u"%1 няма настроено уеб търсене (секция web_search в конфигурацията)."_s
                                          .arg(m_config.provider.name));
        return;
    }
    m_searchModeCombo->setToolTip(
        u"Авто: търси се само когато въпросът иска актуални данни — решават рутерът и думи като „днес“ или "
        u"скорошна година; Винаги / Никога — ръчно.\n"
        u"Преди worker-ите моделът на „%1“ (%2) търси веднъж в интернет и извлича факти с източници; "
        u"тях получават worker-ите и Judge. Източниците се показват под отговора.\n"
        u"Цена: ~%3 на търсене + входните токени на намерените страници; таймаут на търсенето %4 "
        u"(worker-ите тръгват след него)."_s
            .arg(AppConfig::roleTitle(search.searcher), shortModel(m_config.webSearchModel().id),
                 formatUsd(search.pricePerRequest), seconds(search.timeoutMs)));
}

void MainWindow::updateApiKeyState()
{
    QString source;
    QString key = m_config.apiKeyFromEnvironment();
    if (!key.isEmpty()) {
        source = u"от променливата на средата %1"_s.arg(m_config.provider.apiKeyEnv);
    } else {
        key = storedApiKey();
        if (!key.isEmpty())
            source = u"запазен локално"_s;
    }
    m_engine->setApiKey(key);
    const QString provider = u"%1 (%2)"_s.arg(m_config.provider.name, m_config.providerHost());
    m_apiKeyButton->setText(key.isEmpty() ? u"⚠ API ключ…"_s : u"API ключ ✓"_s);
    m_apiKeyButton->setToolTip(key.isEmpty() ? u"Няма API ключ за %1 — натисни, за да го въведеш"_s.arg(provider)
                                             : u"Ключ за %1 — %2"_s.arg(provider, source));
    updateOptionsButton();
    if (key.isEmpty() && !m_optionsButton->isChecked())
        setOptionsOpen(true, false);  // без ключ нищо не работи — „⚠ API ключ…“ трябва да се вижда
}

void MainWindow::updateOptionsButton()
{
    const bool keyMissing = !m_engine->hasApiKey();
    m_optionsButton->setText(u"⚙ Опции%1 %2"_s.arg(keyMissing ? u" ⚠"_s : QString(),
                                                   m_optionsButton->isChecked() ? u"▴"_s : u"▾"_s));
    m_optionsButton->setToolTip(
        keyMissing ? u"Няма API ключ за %1 — въведи го с „⚠ API ключ…“ в опциите"_s.arg(m_config.provider.name)
                   : u"Доставчик (%1), API ключ, конфигурация, Judge и „⟳ Обнови моделите“"_s.arg(
                         m_config.provider.name));
}

void MainWindow::setOptionsOpen(bool open, bool remember)
{
    if (m_optionsButton->isChecked() != open) {
        const QSignalBlocker blocker(m_optionsButton);
        m_optionsButton->setChecked(open);
    }
    m_optionsBar->setVisible(open);
    updateOptionsButton();
    if (remember)
        QSettings().setValue(kOptionsOpenKey, open);
}

void MainWindow::setModelsOpen(bool open)
{
    if (m_modelsToggle->isChecked() != open) {
        const QSignalBlocker blocker(m_modelsToggle);
        m_modelsToggle->setChecked(open);
    }
    m_modelsToggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    m_modelsPanel->setVisible(open);
}

void MainWindow::renderModels()
{
    const AppConfig &cfg = m_config;
    m_modelsTree->clear();
    // Резултатът на последния въпрос важи само за същите модели (доставчикът може да е сменен оттогава).
    const bool hasRun = m_lastResult.runId > 0;
    const RouteDecision &route = m_lastResult.route;
    const auto duties = [&cfg](const QString &role) {
        QStringList list;
        if (cfg.router.enabled && cfg.router.modelRole == role)
            list << u"рутер"_s;
        if (cfg.webSearch.isAvailable() && cfg.webSearch.searcher == role)
            list << u"търсене"_s;
        return list.isEmpty() ? QString() : u" + "_s + list.join(u", "_s);
    };
    const auto addRow = [this](const QStringList &cells, const ModelSpec &model, const QString &lastTip) {
        auto *item = new QTreeWidgetItem(m_modelsTree, cells);
        const QString extra = model.extraParams.isEmpty()
                                  ? QString()
                                  : u"\nextra_params: "_s
                                        + QString::fromUtf8(QJsonDocument(model.extraParams).toJson(QJsonDocument::Compact));
        item->setToolTip(1, model.id + extra);
        item->setToolTip(3, reasoningSupportTip(model));
        item->setToolTip(4, lastTip);
        if (!model.reasoningKnown)
            item->setForeground(3, palette().color(QPalette::Disabled, QPalette::Text));
    };

    for (int i = 0; i < cfg.workers.size(); ++i) {
        const WorkerSlot &slot = cfg.workers.at(i);
        QString last = u"—"_s;
        QString lastTip = u"Още няма въпрос с този модел."_s;
        for (const WorkerResult &w : std::as_const(m_lastResult.workers)) {
            if (!hasRun || w.index != i || w.model != slot.model.id)
                continue;
            if (w.status == CallStatus::Skipped) {
                last = u"не участва"_s;
                lastTip = u"„%1“ ползва други worker-и."_s.arg(route.categoryTitle);
            } else if (w.status != CallStatus::Ok) {
                last = callStatusText(w.status);
                lastTip = w.error;
            } else {
                lastTip = u"Вид: %1 · трудност %2"_s.arg(route.categoryTitle).arg(route.difficulty);
                if (route.effortManual)
                    lastTip += u"\nМислене: %1 — избрано ръчно („🧠 Мислене“)"_s.arg(route.effort);
                QString note;
                if (!route.effort.isEmpty() && w.effort != route.effort) {
                    note = (route.effortManual ? u"избрано %1"_s : u"видът иска %1"_s).arg(route.effort);
                    lastTip += w.retried ? u"\nМоделът отказа нивото (HTTP 400) — повторен опит без него."_s
                                         : u"\nМоделът не приема „%1“ — получи най-близкото ниво, което приема."_s.arg(
                                               route.effort);
                }
                last = effortUsedText(w.effort, w.usage.reasoningTokens, slot.model, note);
                if (w.usage.reasoningTokens > 0)
                    lastTip += u"\n%1 reasoning токена (платени като изход)"_s.arg(formatTokens(w.usage.reasoningTokens));
            }
        }
        addRow({u"W%1 · %2%3"_s.arg(i + 1).arg(AppConfig::roleTitle(slot.role).section(u' ', 0, 0), duties(slot.role)),
                slot.model.id, pricePair(slot.model.pricing), reasoningSupport(slot.model), last},
               slot.model, lastTip);
    }

    QString judgeLast = u"—"_s;
    QString judgeTip = u"Още няма въпрос с този Judge."_s;
    const JudgeOutcome &j = m_lastResult.judge;
    if (hasRun && j.model == cfg.judge.id) {
        if (j.status == CallStatus::Skipped) {
            judgeLast = u"не е викан"_s;
            judgeTip = selectionMethodText(j.method);
        } else if (j.status != CallStatus::Ok) {
            judgeLast = callStatusText(j.status);
            judgeTip = j.error;
        } else {
            judgeLast = effortUsedText(j.effort, j.usage.reasoningTokens, cfg.judge);
            judgeTip = u"Judge мисли по своите настройки (extra_params), не по вида на въпроса."_s;
        }
    }
    addRow({u"Judge%1%2"_s.arg(cfg.judgePinned ? u" · ръчно"_s : QString(), duties(u"judge"_s)), cfg.judge.id,
            pricePair(cfg.judge.pricing), reasoningSupport(cfg.judge), judgeLast},
           cfg.judge, judgeTip);

    // Нивата по вид на въпроса: видът иска ниво според трудността; другите — „обичайно“ на модела.
    // Ръчното ниво („🧠 Мислене“) ги замества за всички видове.
    const QString manual = m_effortCombo ? m_effortCombo->currentData().toString() : QString();
    QString effortText;
    if (!manual.isEmpty()) {
        effortText = u"Мислене: избрано ръчно — %1 за всички worker-и при всеки вид въпрос („🧠 Мислене“; "
                     u"„Авто“ връща нивата по вид)."_s.arg(manual);
    } else {
        const CategoryEfforts e = categoryEfforts(cfg);
        effortText = e.perCategory.isEmpty()
                         ? u"Видовете въпроси не искат ниво на мислене — всеки модел мисли „обичайно“."_s
                         : u"Мислене по вид на въпроса (трудност 1 / 2 / 3): %1."_s.arg(e.perCategory.join(u" · "_s));
        if (!e.perCategory.isEmpty() && !e.usual.isEmpty())
            effortText += u" %1 — „обичайно“ за всеки модел."_s.arg(e.usual.join(u", "_s));
    }
    effortText += u" Моделът получава най-близкото ниво, което приема; Judge и рутерът мислят „обичайно“."_s;
    m_effortLabel->setText(effortText);
}

QString MainWindow::storedApiKey() const
{
    QSettings settings;
    return settings.value(settingsKeyForHost(m_config.providerHost())).toString().trimmed();
}

void MainWindow::editApiKey()
{
    const QString host = m_config.providerHost();
    QString hint = u"API ключ за %1 (%2).\nЗапазва се локално (QSettings) само за този потребител."_s
                       .arg(m_config.provider.name, host);
    if (!m_config.provider.apiKeyEnv.isEmpty())
        hint += u"\nПроменливата на средата %1 има предимство, ако е зададена."_s.arg(m_config.provider.apiKeyEnv);
    hint += u"\nДруг доставчик се избира от менюто „Доставчик“ горе."_s;

    bool ok = false;
    const QString key = QInputDialog::getText(this, u"API ключ — %1"_s.arg(m_config.provider.name), hint,
                                              QLineEdit::Password, storedApiKey(), &ok).trimmed();
    if (!ok)
        return;
    QSettings settings;
    if (key.isEmpty())
        settings.remove(settingsKeyForHost(host));
    else
        settings.setValue(settingsKeyForHost(host), key);
    updateApiKeyState();
}

void MainWindow::populateProviderCombo()
{
    const QSignalBlocker blocker(m_providerCombo);
    m_providerCombo->clear();
    if (!AppConfig::presetForPath(m_configPath)) {
        // Файл от --config: остава в менюто, за да може да се върнеш към него.
        m_providerCombo->addItem(u"%1 · %2"_s.arg(m_config.provider.name, QFileInfo(m_configPath).fileName()),
                                 m_configPath);
        m_providerCombo->setItemData(0, QDir::toNativeSeparators(m_configPath), Qt::ToolTipRole);
    }
    for (const AppConfig::ProviderPreset &preset : AppConfig::providerPresets()) {
        const QString path = AppConfig::presetConfigPath(preset);
        m_providerCombo->addItem(preset.title, path);
        const int row = m_providerCombo->count() - 1;
        m_providerCombo->setItemData(row, preset.key, kPresetKeyRole);
        m_providerCombo->setItemData(row, QDir::toNativeSeparators(path), Qt::ToolTipRole);
    }
    selectProviderItem(m_configPath);
}

void MainWindow::selectProviderItem(const QString &configPath)
{
    const QSignalBlocker blocker(m_providerCombo);
    const AppConfig::ProviderPreset *preset = AppConfig::presetForPath(configPath);
    for (int i = 0; i < m_providerCombo->count(); ++i) {
        const bool match = preset ? m_providerCombo->itemData(i, kPresetKeyRole).toString() == preset->key
                                  : m_providerCombo->itemData(i).toString() == configPath;
        if (match) {
            m_providerCombo->setCurrentIndex(i);
            return;
        }
    }
}

void MainWindow::switchProvider(int index)
{
    const QString path = m_providerCombo->itemData(index).toString();
    if (path.isEmpty() || path == m_configPath)
        return;
    if (m_engine->isBusy()) {  // менюто е забранено по време на заявка — за всеки случай
        selectProviderItem(m_configPath);
        return;
    }

    // Файлът на доставчика се създава от вградения му шаблон при първия избор.
    QString error;
    AppConfig config;
    if (!AppConfig::ensureConfigFile(path, &error) || !AppConfig::loadFile(path, &config, &error)) {
        QMessageBox::warning(this, u"Доставчик"_s,
                             u"%1\n\nОстава досегашният доставчик (%2)."_s.arg(error, m_config.provider.name));
        selectProviderItem(m_configPath);
        return;
    }

    if (m_checker->isRunning()) {
        // Проверката е за досегашния файл — резултатът ѝ вече не е нужен.
        m_checkerUserInitiated = false;
        m_checker->cancel();
        m_refreshButton->setText(u"⟳ Обнови моделите"_s);
        m_refreshButton->setEnabled(true);
        updateJudgeComboState();
        appendLog(u"ModelChecker: прекъснат заради смяната на доставчика."_s);
    }

    const QString presetKey = m_providerCombo->itemData(index, kPresetKeyRole).toString();
    if (!presetKey.isEmpty())
        AppConfig::rememberPresetKey(presetKey);  // и при следващото стартиране без --config
    m_configPath = path;
    applyConfig(config);
    appendLog(u"Доставчик: %1 (%2) · конфигурация: %3"_s.arg(m_config.provider.name, m_config.providerHost(),
                                                             QDir::toNativeSeparators(m_configPath)));
    statusBar()->showMessage(m_engine->hasApiKey()
                                 ? u"Доставчик: %1"_s.arg(m_config.provider.name)
                                 : u"Доставчик: %1 — въведи API ключ с бутона „API ключ…“"_s.arg(m_config.provider.name),
                             12'000);

    if (m_config.checker.refreshOnStartup) {  // както при стартиране: актуални цени и модели
        m_checkerUserInitiated = false;
        m_checker->refresh(m_configPath);
    }
}

void MainWindow::openConfigFolder()
{
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_configPath).absolutePath()));
}

// ------------------------------------------------------- заявки ----

void MainWindow::sendQuery()
{
    const QString question = m_queryEdit->toPlainText().trimmed();
    if (question.isEmpty() || m_engine->isBusy())
        return;
    if (!m_engine->hasApiKey()) {
        editApiKey();
        if (!m_engine->hasApiKey())
            return;
    }
    resetRunView();
    m_pendingQuestion = question;
    m_pendingAskedAt = QDateTime::currentDateTime();
    RunOptions options;
    options.search = searchMode();
    options.category = m_categoryCombo->currentData().toString();
    options.effort = m_effortCombo->currentData().toString();
    options.detailed = m_lengthCombo->currentData().toString() == "detailed"_L1;
    // „🧑 Профили → Имена…“: името на ИИ — винаги, щом е избрано; твоето — само с „ИИ да знае и моето име“.
    m_engine->setNames(m_botName, m_shareUserName ? m_userName : QString());
    renderConversation(question, u"_⏳ Анализ на въпроса…_"_s, int(m_conversation.size()));
    // Моделите получават и разговора досега: уточнения като „Напротив, …“ се разбират.
    m_engine->start(question, options, m_conversation);  // при грешка → failed() → onRunFailed()
}

void MainWindow::newConversation()
{
    if (m_engine->isBusy())
        return;
    // Предишният разговор — записан (обикновено вече е, след последния отговор).
    QString why;
    const bool saved = autosaveChat(&why);
    QString message = u"Нов разговор — предишните въпроси вече не се изпращат."_s;
    if (!saved)  // предупреждението остава в лентата, вместо да го скрие „Нов разговор“
        message = u"Нов разговор. ⚠ Предишният не е записан: %1"_s.arg(why);
    else if (!m_chatTurns.isEmpty() && !m_chatDirty && !m_chatFile.isEmpty())
        message = u"Нов разговор. Предишният е записан: %1"_s.arg(QFileInfo(m_chatFile).fileName());
    else if (!m_chatTurns.isEmpty() && !m_chatAutosave)
        message = u"Нов разговор. Предишният не е записан — записването е ръчно („💾 Записване“)."_s;
    m_conversation.clear();
    m_turnSources.clear();
    m_chatTurns.clear();
    m_chatStarted = QDateTime();
    m_chatFile.clear();
    m_chatDirty = false;
    m_pendingQuestion.clear();
    resetRunView();
    updateConversationState();
    updateChatMenu();
    m_queryEdit->setFocus();
    statusBar()->showMessage(message, 8'000);
}

void MainWindow::updateConversationState()
{
    const int turns = int(m_conversation.size());
    m_newChatButton->setEnabled(turns > 0 && !m_engine->isBusy());
    m_conversationLabel->setVisible(turns > 0);
    m_conversationLabel->setText(turns == 1 ? u"· разговор: 1 въпрос"_s : u"· разговор: %1 въпроса"_s.arg(turns));
    m_conversationLabel->setToolTip(
        u"Следващият въпрос се изпраща заедно с последните %1 въпроса и отговора, затова моделите разбират "
        u"уточнения като „Напротив, …“.\n„Нов разговор“ започва на чисто."_s.arg(OrchestratorEngine::kHistoryTurns));
}

void MainWindow::cancelQuery()
{
    if (m_engine->isBusy())
        m_engine->cancel();
}

void MainWindow::copyAnswer()
{
    if (!m_hasResult || m_lastResult.finalAnswer.isEmpty())
        return;
    QString text = m_lastResult.finalAnswer;
    const QString sources = OrchestratorEngine::sourcesMarkdown(m_lastResult.sources);
    if (!sources.isEmpty())
        text += u"\n\n"_s + sources;
    QApplication::clipboard()->setText(text);
    m_copyButton->showBubble(u"Копирано"_s);
    statusBar()->showMessage(u"Отговорът е копиран."_s, 2500);
}

void MainWindow::setBusy(bool busy)
{
    m_sendButton->setEnabled(!busy);
    m_cancelButton->setEnabled(busy);
    m_progress->setVisible(busy);
    m_queryEdit->setReadOnly(busy);
    m_refreshButton->setEnabled(!busy && !m_checker->isRunning());
    m_providerCombo->setEnabled(!busy);
    m_searchModeCombo->setEnabled(!busy && m_config.webSearch.isAvailable());
    m_categoryCombo->setEnabled(!busy);
    m_effortCombo->setEnabled(!busy);
    m_lengthCombo->setEnabled(!busy);
    m_judgeCombo->setEnabled(!busy && !m_checker->isRunning() && !m_config.judgeOptions.isEmpty());
    m_newChatButton->setEnabled(!busy && !m_conversation.isEmpty());
}

void MainWindow::updateSearchChipVisibility()
{
    const bool on = m_config.webSearch.isAvailable() && searchMode() != SearchMode::Never;
    m_searchChip->setVisible(on);
    m_searchArrow->setVisible(on);
}

void MainWindow::resetChips()
{
    // Чиповете са кратки (без имената на моделите — те са в подсказките и в таблицата „Модели“), за да се
    // събират в реда и на по-тесен екран.
    const QString manual = m_categoryCombo->currentData().toString();
    const QString routerModel = m_config.routerModel().id;
    if (!manual.isEmpty()) {
        setChip(m_routeChip, u"idle"_s, u"🧭 %1 · ръчно"_s.arg(AppConfig::categoryShortTitle(manual)),
                u"Видът на въпроса е избран ръчно; рутерът се пита само за трудността и търсенето."_s);
    } else if (m_config.router.enabled) {
        setChip(m_routeChip, u"idle"_s, u"🧭 Маршрут · %1"_s.arg(slotName(m_config, m_config.router.modelRole)),
                u"%1\nопределя вида на въпроса, нуждата от търсене и трудността; поздравите се разпознават без него"_s
                    .arg(routerModel));
    } else {
        setChip(m_routeChip, u"idle"_s, u"🧭 Маршрут · изключен"_s,
                u"router.enabled: false — въпросите са „Факти и обяснения“; поздравите се разпознават локално"_s);
    }
    const QString searchModel = m_config.webSearchModel().id;
    setChip(m_searchChip, u"idle"_s, u"🌐 Търсене · %1"_s.arg(slotName(m_config, m_config.webSearch.searcher)),
            u"%1\nтърси веднъж в интернет преди worker-ите; фактите получават трите worker-а и Judge"_s
                .arg(searchModel));
    updateSearchChipVisibility();
    for (int i = 0; i < m_workerChips.size() && i < m_config.workers.size(); ++i) {
        const WorkerSlot &slot = m_config.workers.at(i);
        setChip(m_workerChips.at(i), u"idle"_s, workerChipLabel(i, AppConfig::roleTitle(slot.role)), slot.model.id);
    }
    setChip(m_judgeChip, u"idle"_s, u"Judge"_s, m_config.judge.id);
}

void MainWindow::resetRunView()
{
    m_hasResult = false;
    m_copyButton->setEnabled(false);
    m_answerView->setMarkdown(QString());
    m_shownTurns = -1;
    m_answerView->setPlaceholderText(
        u"Тук ще се появи отговорът.\n\n"
        u"0) 🧭 Анализ: поздравите се разпознават веднага; за останалото евтин рутер определя вида на въпроса, "
        u"нуждата от търсене и трудността.\n"
        u"1) 🌐 При нужда (или „Търсене: Винаги“) един модел първо търси в интернет; фактите получават всички.\n"
        u"2) Факти и обяснения: три евтини модела отговарят паралелно (факти · примери · рискове), отговорите "
        u"се разделят на абзаци [P1]…[Pn], а силният модел само избира и подрежда ID-тата.\n"
        u"3) Код, математика, стъпки и писане: три модела пишат цели отговори, силният модел избира един.\n"
        u"4) Разговор: един модел отговаря директно, без Judge.\n\n"
        u"Следващите въпроси продължават разговора, докато не натиснеш „Нов разговор“."_s);
    m_savingsTitle->setText(u"РЕАЛНО СПЕСТЕНИ РАЗХОДИ"_s);
    m_savingsValue->setText(u"—"_s);
    m_savingsValue->setProperty("state", QString());
    m_savingsValue->style()->unpolish(m_savingsValue);
    m_savingsValue->style()->polish(m_savingsValue);
    m_savingsDetails->setText(u"Изчислява се след всяка заявка от реалните usage токени и цените в models_config.json: "
                              u"оркестрацията срещу силния модел, ако би отговорил сам."_s);
    m_savingsDetails->setToolTip(QString());
    updateAnswerHeader();
    m_paragraphTree->clear();
    m_callsTree->clear();
    m_searchView->clear();
    m_judgeView->clear();
    resetChips();
}

void MainWindow::setChip(QLabel *chip, const QString &state, const QString &text, const QString &tooltip)
{
    chip->setText(text);
    chip->setToolTip(tooltip);
    chip->setProperty("state", state);
    chip->style()->unpolish(chip);
    chip->style()->polish(chip);
}

void MainWindow::onRunStarted(int runId, const QString &question)
{
    Q_UNUSED(question);
    m_routeKnown = false;
    setBusy(true);
    statusBar()->showMessage(u"Заявка #%1: анализ на въпроса…"_s.arg(runId));
}

void MainWindow::onRouteStarted(const QString &model)
{
    setChip(m_routeChip, u"running"_s, u"🧭 Анализ ⏳"_s,
            model + u"\nопределя вида на въпроса, нуждата от търсене и трудността"_s);
    statusBar()->showMessage(u"Анализ на въпроса (%1)…"_s.arg(shortModel(model)));
}

void MainWindow::onRouteFinished(const RouteDecision &route)
{
    m_route = route;
    m_routeKnown = true;

    const bool routerFailed = route.status != CallStatus::Skipped && route.status != CallStatus::Ok;
    const QString state = (route.source == RouteSource::Fallback || routerFailed) ? u"warn"_s
                          : route.source == RouteSource::Default                 ? u"idle"_s
                                                                                 : u"ok"_s;
    // Трудността е оценена само ако рутерът е отговорил; иначе е служебната 2 и не се показва.
    const bool assessed = route.status == CallStatus::Ok && route.category != "chat"_L1;
    QString text = u"🧭 "_s + AppConfig::categoryShortTitle(route.category);
    if (route.source == RouteSource::Manual)
        text += u" · ръчно"_s;
    if (assessed)
        text += u" · трудност %1"_s.arg(route.difficulty);
    if (route.detailed)
        text += u" · подробно"_s;
    QStringList tip;
    tip << route.categoryTitle;
    tip << u"Решено от: %1"_s.arg(routeOrigin(route));
    tip << u"Режим: %1"_s.arg(modeDescription(route.mode));
    if (route.detailed)
        tip << (route.detailedFromParagraphs
                    ? u"📏 Подробен отговор: вместо абзаци трите модела пишат цели отговори (до %1 токена), Judge "
                      u"избира един"_s.arg(OrchestratorEngine::kDetailedMaxTokens)
                    : u"📏 Подробен отговор: повече токени и време, указание „подробно“"_s);
    if (!route.effort.isEmpty())
        tip << (route.effortManual
                    ? u"Мислене: %1 — избрано ръчно („🧠 Мислене“); всеки модел получава най-близкото поддържано ниво"_s
                    : u"Усилие за мислене: %1 (всеки модел получава най-близкото поддържано ниво)"_s)
                   .arg(route.effort);
    tip << u"Търсене: %1 (%2)"_s.arg(route.search ? u"да"_s : u"не"_s, route.searchReason);
    if (route.status != CallStatus::Skipped) {
        tip << u"Рутер: %1 · %2 · %3 · вход %4 / изход %5 токена%6"_s.arg(
            route.model, callStatusText(route.status), seconds(route.latencyMs),
            formatTokens(route.usage.promptTokens), formatTokens(route.usage.completionTokens),
            route.usage.reported ? QString() : u" (оценка)"_s);
        if (!route.raw.trimmed().isEmpty())
            tip << QString() << elided(route.raw.trimmed(), 400);
        else if (!route.error.isEmpty())
            tip << route.error;
    }
    setChip(m_routeChip, state, text, tip.join(u'\n'));

    // Търсенето: при „Авто“ се вижда, че е пропуснато; при „Никога“ чипът изобщо не се показва.
    if (!route.search) {
        const bool show = m_config.webSearch.isAvailable() && searchMode() != SearchMode::Never;
        m_searchChip->setVisible(show);
        m_searchArrow->setVisible(show);
        if (show)
            setChip(m_searchChip, u"idle"_s, u"🌐 Без търсене"_s,
                    u"Не е търсено: "_s + route.searchReason
                        + u"\nЗа търсене при всеки въпрос избери „🌐 Търсене: Винаги“."_s);
    }

    for (int i = 0; i < m_workerChips.size() && i < m_config.workers.size(); ++i) {
        const QString &modelId = m_config.workers.at(i).model.id;
        if (route.workers.contains(i)) {
            setChip(m_workerChips.at(i), u"idle"_s, workerChipLabel(i, workerTitle(i)), modelId);
        } else {
            setChip(m_workerChips.at(i), u"skipped"_s, u"W%1 · —"_s.arg(i + 1),
                    u"%1\nне участва в „%2“"_s.arg(modelId, route.categoryTitle));
        }
    }
    if (route.mode == "direct"_L1)
        setChip(m_judgeChip, u"skipped"_s, u"Judge — не е нужен"_s,
                u"Разговор: един модел отговаря директно, без Judge."_s);

    const int count = int(route.workers.size());
    QString progress;
    if (route.mode == "direct"_L1)
        progress = u"_⏳ Един модел отговаря…_"_s;
    else if (route.mode == "whole"_L1)
        progress = route.search ? u"_⏳ Търсене в интернет, после %1 цели отговора и Judge…_"_s.arg(count)
                                : u"_⏳ %1 модела пишат цели отговори, Judge избира най-добрия…_"_s.arg(count);
    else
        progress = route.search ? u"_⏳ Търсене в интернет, после %1 модела и Judge…_"_s.arg(count)
                                : u"_⏳ %1 модела отговарят, Judge избира абзаците…_"_s.arg(count);
    renderConversation(m_pendingQuestion, progress, int(m_conversation.size()));
    statusBar()->showMessage(u"%1 · %2"_s.arg(route.categoryTitle, modeDescription(route.mode)));
}

void MainWindow::onSearchStarted(const QString &model)
{
    m_searchChip->setVisible(true);
    m_searchArrow->setVisible(true);
    setChip(m_searchChip, u"running"_s, u"🌐 Търсене ⏳"_s,
            model + u"\nтърси в интернет; worker-ите тръгват след него"_s);
    statusBar()->showMessage(u"Търсене в интернет (%1)…"_s.arg(shortModel(model)));
}

void MainWindow::onSearchFinished(const SearchResult &s)
{
    QString tooltip = s.model;
    if (s.searchCount > 0)
        tooltip += s.searchCount == 1 ? u" · 1 търсене"_s : u" · %1 търсения"_s.arg(s.searchCount);
    if (s.used) {
        const QString sources = s.sources.size() == 1 ? u"1 източник"_s : u"%1 източника"_s.arg(s.sources.size());
        setChip(m_searchChip, u"ok"_s, u"🌐 Търсене ✓ %1 · %2"_s.arg(seconds(s.latencyMs), sources),
                tooltip + u"\nфактите получават трите worker-а и Judge (виж „Под капака“ → „Търсене“)\n\n"_s
                    + elided(s.content, 900));
    } else if (s.status == CallStatus::Ok) {
        setChip(m_searchChip, u"warn"_s, u"🌐 Търсене — не потърси"_s,
                tooltip + u"\nмоделът не потърси в интернет (0 търсения според доставчика) — текстът му е по памет "
                          u"и не се ползва; worker-ите отговарят без факти от търсенето, търсене не е таксувано"_s);
    } else {
        setChip(m_searchChip, s.status == CallStatus::Empty ? u"warn"_s : u"error"_s,
                u"🌐 Търсене ✗ %1"_s.arg(callStatusText(s.status)),
                tooltip + u"\n"_s + s.error + u"\nworker-ите отговарят без факти от търсенето"_s);
    }
    renderSearch(s);
    const qsizetype workers = m_routeKnown ? m_route.workers.size() : m_config.workers.size();
    statusBar()->showMessage(u"%1 worker модела отговарят%2…"_s.arg(workers)
                                 .arg(s.used ? u" с фактите от търсенето"_s : QString()));
}

void MainWindow::onWorkerStarted(int index, const QString &model, bool grounded)
{
    if (index < 0 || index >= m_workerChips.size())
        return;
    const QString title = workerTitle(index);
    setChip(m_workerChips.at(index), u"running"_s, u"%1 ⏳"_s.arg(workerChipLabel(index, title)),
            grounded ? model + u"\nс фактите от търсенето"_s : model);
}

void MainWindow::onWorkerFinished(const WorkerResult &r)
{
    if (r.index < 0 || r.index >= m_workerChips.size())
        return;
    const QString label = workerChipLabel(r.index, workerTitle(r.index));
    if (r.status == CallStatus::Ok) {
        const ModelSpec model = m_config.workers.value(r.index).model;
        setChip(m_workerChips.at(r.index), r.truncated ? u"warn"_s : u"ok"_s,
                u"%1 ✓ %2"_s.arg(label, seconds(r.latencyMs)),
                u"%1\n%2 изходни токена%3 · мислене: %4%5"_s.arg(r.model)
                    .arg(r.usage.completionTokens)
                    .arg(r.truncated ? u" · отрязан от max_tokens"_s : QString(),
                         effortUsedText(r.effort, r.usage.reasoningTokens, model),
                         r.grounded ? u"\nс фактите от търсенето"_s : QString()));
    } else {
        setChip(m_workerChips.at(r.index), u"error"_s,
                u"%1 ✗ %2"_s.arg(label, callStatusText(r.status)),
                u"%1\n%2"_s.arg(r.model, r.error));
    }
}

void MainWindow::onJudgeStarted(const QString &model, int candidateCount)
{
    m_judgeChip->setProperty("candidates", candidateCount);
    if (m_routeKnown && m_route.mode == "whole"_L1) {
        setChip(m_judgeChip, u"running"_s, u"Judge · избира 1 от %1 ⏳"_s.arg(candidateCount), model);
        statusBar()->showMessage(u"Judge %1 избира най-добрия от %2 цели отговора…"_s.arg(shortModel(model))
                                     .arg(candidateCount));
        return;
    }
    setChip(m_judgeChip, u"running"_s, u"Judge · сортира %1 абзаца ⏳"_s.arg(candidateCount), model);
    statusBar()->showMessage(u"Judge %1 подрежда %2 кандидат-абзаца…"_s.arg(shortModel(model)).arg(candidateCount));
}

void MainWindow::onJudgeFinished(const JudgeOutcome &j)
{
    const bool whole = m_routeKnown && m_route.mode == "whole"_L1;
    switch (j.method) {
    case SelectionMethod::Json:
    case SelectionMethod::Regex:
    case SelectionMethod::Decisions:
        setChip(m_judgeChip, j.method == SelectionMethod::Regex ? u"warn"_s : u"ok"_s,
                whole ? u"Judge ✓ избра %1 · %2"_s.arg(j.finalOrder.value(0), seconds(j.latencyMs))
                      : u"Judge ✓ %1 от %2 · %3"_s.arg(j.finalOrder.size())
                            .arg(m_judgeChip->property("candidates").toInt())
                            .arg(seconds(j.latencyMs)),
                u"%1\n%2 изходни токена%3 · %4"_s.arg(j.model)
                    .arg(j.usage.completionTokens)
                    .arg(j.usage.reasoningTokens > 0 ? u" (%1 от тях reasoning)"_s.arg(j.usage.reasoningTokens)
                                                     : QString())
                    .arg(selectionMethodText(j.method)));
        break;
    case SelectionMethod::SingleCandidate:
        setChip(m_judgeChip, u"skipped"_s, u"Judge — не е нужен"_s, selectionMethodText(j.method));
        break;
    case SelectionMethod::Rejected:
        setChip(m_judgeChip, u"warn"_s, u"Judge ✗ няма надежден отговор"_s,
                u"%1\nвсички %2 абзаца са отхвърлени като ненадеждни · %3"_s.arg(j.model)
                    .arg(m_judgeChip->property("candidates").toInt())
                    .arg(seconds(j.latencyMs)));
        break;
    default:
        setChip(m_judgeChip, u"warn"_s,
                whole ? u"Judge ⚠ резерва: %1"_s.arg(j.finalOrder.value(0, u"—"_s)) : u"Judge ⚠ резервен ред"_s,
                u"%1\n%2"_s.arg(j.model, j.error.isEmpty() ? selectionMethodText(j.method) : j.error));
        break;
    }
}

void MainWindow::onRunFinished(const OrchestrationResult &result)
{
    m_lastResult = result;
    m_hasResult = true;
    m_conversation << ConversationTurn{result.question, result.finalAnswer};
    m_turnSources << sourcesSection(result);
    // За записания чат: времената, уеб връзките (и при скрити източници) и как е получен отговорът.
    ChatArchive::Turn turn;
    turn.askedAt = m_pendingAskedAt.isValid() ? m_pendingAskedAt : QDateTime::currentDateTime();
    turn.answeredAt = QDateTime::currentDateTime();
    turn.question = result.question;
    turn.answer = result.finalAnswer;
    turn.sources = OrchestratorEngine::sourcesMarkdown(result.sources);
    turn.note = answerNote(result);
    if (m_chatTurns.isEmpty())
        m_chatStarted = turn.askedAt;
    m_chatTurns << turn;
    m_chatDirty = true;
    m_pendingQuestion.clear();
    m_pendingAskedAt = QDateTime();
    m_queryEdit->clear();  // като в чат: следващият въпрос продължава разговора
    setBusy(false);
    updateConversationState();
    m_copyButton->setEnabled(!result.finalAnswer.isEmpty());

    renderAnswer();
    updateAnswerHeader();
    renderSavings(result.cost);
    renderParagraphs(result.paragraphs);
    renderCalls(result);
    renderJudge(result.judge);
    renderModels();
    updateChatMenu();
    QString message;
    if (result.judge.method == SelectionMethod::Rejected) {
        message = u"Готово за %1 · Judge отхвърли всички %2 абзаца — няма надежден отговор"_s
                      .arg(seconds(result.totalLatencyMs))
                      .arg(result.paragraphs.size());
    } else if (result.route.mode == "direct"_L1) {
        message = u"Готово за %1 · %2 — директен отговор от W%3, без Judge"_s
                      .arg(seconds(result.totalLatencyMs), result.route.categoryTitle)
                      .arg(OrchestratorEngine::answerWorkers(result).value(0) + 1);
    } else if (result.route.mode == "whole"_L1) {
        message = u"Готово за %1 · %2 — Judge избра отговора на W%3 (%4) от %5"_s
                      .arg(seconds(result.totalLatencyMs), result.route.categoryTitle)
                      .arg(OrchestratorEngine::answerWorkers(result).value(0) + 1)
                      .arg(result.judge.finalOrder.value(0, u"—"_s))
                      .arg(result.paragraphs.size());
    } else {
        message = u"Готово за %1 · %2 от %3 абзаца в отговора"_s.arg(seconds(result.totalLatencyMs))
                      .arg(result.judge.finalOrder.size())
                      .arg(result.paragraphs.size());
    }
    if (!result.sources.isEmpty() && result.judge.method != SelectionMethod::Rejected)
        message += u" · %1 уеб източника"_s.arg(result.sources.size());
    statusBar()->showMessage(message, 15'000);
    // След „Готово …“: ако записването не успее, съобщението за това остава видимо в лентата.
    autosaveChat();
}

void MainWindow::onRunFailed(const QString &message)
{
    setBusy(false);
    if (m_conversation.isEmpty()) {
        m_answerView->setHtml(u"<p style='color:#dc2626'><b>Заявката не беше изпълнена.</b></p><p>%1</p>"_s
                                  .arg(message.toHtmlEscaped().replace(u'\n', u"<br>"_s)));
        m_shownTurns = -1;
    } else {  // разговорът остава; неуспешният въпрос не влиза в него (може да се изпрати пак)
        QString details = message;
        details.replace(u'\n', u"  \n"_s);
        renderConversation(m_pendingQuestion, u"**Заявката не беше изпълнена.**\n\n"_s + details,
                           int(m_conversation.size()));
    }
    if (!m_engine->hasApiKey())
        updateApiKeyState();
    statusBar()->showMessage(message.section(u'\n', 0, 0), 15'000);
}

void MainWindow::onRunCancelled()
{
    setBusy(false);
    if (m_conversation.isEmpty()) {
        m_answerView->setMarkdown(QString());  // отново подсказката
        m_shownTurns = -1;
    } else
        renderConversation(m_pendingQuestion, u"_Заявката е отказана._"_s, int(m_conversation.size()));
    if (m_routeChip->property("state").toString() == "running"_L1)
        setChip(m_routeChip, u"error"_s, m_routeChip->text().replace(u"⏳"_s, u"✗ отказ"_s), m_routeChip->toolTip());
    if (m_searchChip->property("state").toString() == "running"_L1)
        setChip(m_searchChip, u"error"_s, m_searchChip->text().replace(u"⏳"_s, u"✗ отказ"_s), m_searchChip->toolTip());
    for (QLabel *chip : std::as_const(m_workerChips)) {
        if (chip->property("state").toString() == "running"_L1)
            setChip(chip, u"error"_s, chip->text().replace(u"⏳"_s, u"✗ отказ"_s), chip->toolTip());
    }
    if (m_judgeChip->property("state").toString() == "running"_L1)
        setChip(m_judgeChip, u"error"_s, u"Judge ✗ отказ"_s, m_judgeChip->toolTip());
    statusBar()->showMessage(u"Заявката е отказана."_s, 5'000);
}

// ------------------------------------------------------ рендиране ----

void MainWindow::updateAnswerHeader()
{
    if (!m_hasResult) {
        m_answerTitle->setText(u"Отговор"_s);
        m_answerOrigin->clear();
        m_answerOrigin->setToolTip(QString());
        m_answerOrigin->setVisible(false);
        return;
    }
    const AnswerHeader header = answerHeader(m_lastResult);
    m_answerTitle->setText(header.title);
    m_answerOrigin->setText(header.origin);
    m_answerOrigin->setToolTip(header.tip);
    m_answerOrigin->setVisible(true);
}

QString MainWindow::answerNote(const OrchestrationResult &result) const
{
    const AnswerHeader header = answerHeader(result);
    return header.title + u' ' + header.origin + u" · "_s + formatUsd(result.cost.orchestrationUsd);
}

MainWindow::AnswerHeader MainWindow::answerHeader(const OrchestrationResult &r) const
{
    const JudgeOutcome &j = r.judge;
    const QList<int> workers = OrchestratorEngine::answerWorkers(r);
    const auto modelOf = [&r](int index) {
        for (const Paragraph &p : r.paragraphs) {
            if (p.workerIndex == index)
                return p.model;
        }
        return QString();
    };
    const int first = workers.value(0, -1);
    const QString firstName = u"W%1 %2"_s.arg(first + 1).arg(elided(shortModel(modelOf(first)), 28));

    QString title;
    QString origin;
    QString tip;
    if (j.method == SelectionMethod::Rejected) {
        title = u"Отговор"_s;
        origin = u"· няма надежден — Judge отхвърли всички %1 абзаца"_s.arg(r.paragraphs.size());
        tip = u"Judge %1 прегледа отговорите на worker-ите и не намери нищо, на което да се разчита."_s.arg(j.model);
    } else if (r.route.mode == "direct"_L1) {
        title = u"Директен отговор"_s;
        origin = u"· %1, без Judge"_s.arg(firstName);
        tip = u"„%1“: един модел (%2) отговаря директно — Judge не участва."_s.arg(r.route.categoryTitle,
                                                                                 modelOf(first));
    } else if (r.route.mode == "whole"_L1) {
        title = u"Избран отговор"_s;
        if (j.method == SelectionMethod::SingleCandidate)
            origin = u"· %1 — единственият, без Judge"_s.arg(firstName);
        else if (j.method == SelectionMethod::Fallback)
            origin = u"· %1 — резервен избор (Judge не върна валиден избор)"_s.arg(firstName);
        else
            origin = u"· %1, избран от Judge"_s.arg(firstName);
        tip = u"Отговорът е написан от %1 (%2) — цял, както го е дал моделът.\nJudge %3 само избира един от %4 "
              u"цели отговора; той не пише отговора."_s.arg(u"W%1"_s.arg(first + 1), modelOf(first), j.model)
                  .arg(r.paragraphs.size());
    } else {
        title = u"Сглобен отговор"_s;
        QStringList names;
        QStringList models;
        for (const int index : workers) {
            names << u"W%1"_s.arg(index + 1);
            models << u"W%1 %2"_s.arg(index + 1).arg(modelOf(index));
        }
        if (j.method == SelectionMethod::SingleCandidate)
            origin = u"· един абзац от %1, без Judge"_s.arg(firstName);
        else if (j.method == SelectionMethod::Fallback)
            origin = u"· всички %1 абзаца в резервен ред (Judge не върна валиден избор)"_s.arg(j.finalOrder.size());
        else
            origin = u"· %1 от %2 абзаца от %3, подредени от Judge"_s.arg(j.finalOrder.size())
                         .arg(r.paragraphs.size())
                         .arg(names.join(u", "_s));
        tip = u"Абзаците са написани от worker моделите:\n%1\nJudge %2 само избира и подрежда абзаците; той не "
              u"пише текст. „Покажи източниците“ показва кой абзац от кого е."_s.arg(models.join(u'\n'), j.model);
    }
    return {title, origin, tip};
}

void MainWindow::renderAnswer()
{
    if (!m_hasResult)
        return;
    const OrchestrationResult &r = m_lastResult;
    QString markdown;
    if (r.judge.method == SelectionMethod::Rejected) {
        QStringList hints;
        if (r.searched)
            hints << u"Дори с уеб търсене няма достатъчно данни — формулирай въпроса по-конкретно."_s;
        else if (r.webSearch)
            hints << u"Уеб търсенето беше поискано, но не даде факти (моделът не потърси, върна празен отговор "
                     u"или заявката се провали — виж „Под капака“ → „Търсене“). Опитай пак."_s;
        else if (m_config.webSearch.isAvailable() && searchMode() == SearchMode::Never)
            hints << u"Търсенето е изключено — избери „🌐 Търсене: Авто“ или „Винаги“ и опитай пак: преди "
                     u"worker-ите ще се потърсят актуални факти."_s;
        else if (m_config.webSearch.isAvailable())
            hints << u"Не е търсено в интернет (%1) — избери „🌐 Търсене: Винаги“ и опитай пак: преди worker-ите "
                     u"ще се потърсят актуални факти."_s.arg(r.route.searchReason);
        else
            hints << u"За %1 няма настроено уеб търсене — избери OpenRouter или Concentrate от менюто „Доставчик“."_s
                         .arg(m_config.provider.name);
        hints << u"Добави във въпроса фактите, които знаеш (дати, имена, числа)."_s;
        hints << u"Отхвърлените отговори са в „Под капака“ → „Абзаци“."_s;
        markdown = u"**Няма надежден отговор.**\n\nJudge прегледа %1 абзаца и не намери нито един, на който "
                   u"може да се разчита: твърденията са непроверими, противоречиви или вероятно неверни.\n\n- "_s
                       .arg(r.paragraphs.size())
                   + hints.join(u"\n- "_s);
    } else {
        // Кой модел е написал кой абзац — в „Под капака“ → „Абзаци“ и в заглавието над отговора.
        markdown = r.finalAnswer;
        const QString sources = m_sourcesButton->isChecked() ? m_turnSources.value(m_conversation.size() - 1)
                                                              : QString();
        if (!sources.isEmpty())
            markdown += u"\n\n"_s + sources;
    }
    // Последният ход в m_conversation е този резултат — по-старите са над него.
    renderConversation(r.question, markdown, int(qMax<qsizetype>(0, m_conversation.size() - 1)));
}

QString MainWindow::sourcesSection(const OrchestrationResult &r) const
{
    if (r.finalAnswer.trimmed().isEmpty())
        return {};  // няма отговор — подсказките са в самия текст
    const QString links = OrchestratorEngine::sourcesMarkdown(r.sources);
    if (!links.isEmpty())
        return links;
    QString note;
    if (r.searched)
        note = u"Няма уеб източници — търсенето не върна връзки за този отговор."_s;
    else if (r.webSearch)
        note = u"Няма уеб източници — търсенето беше поискано, но не даде факти (виж „Под капака“ → „Търсене“)."_s;
    else if (m_config.webSearch.isAvailable())
        note = u"Няма уеб източници — този отговор е без търсене в интернет. За връзки избери „🌐 Търсене: "
               u"Винаги“."_s;
    else
        note = u"Няма уеб източници — за %1 няма настроено уеб търсене (OpenRouter и Concentrate го имат, "
               u"менюто „Доставчик“ в „⚙ Опции“)."_s.arg(m_config.provider.name);
    return u"*"_s + note + u"*"_s;
}

void MainWindow::renderConversation(const QString &question, const QString &latestMarkdown, int previousTurns,
                                    bool scrollToLatest)
{
    m_shownQuestion = question;
    m_shownMarkdown = latestMarkdown;
    m_shownTurns = previousTurns;
    // Без суров HTML: текстът е от модели (и от уеб страници при търсене).
    const auto features =
        QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) | QTextDocument::MarkdownNoHTML;
    // Профилите: маркер + по-широк интервал (en space) пред всеки въпрос и пред реда на бота. insertAvatars()
    // заменя маркера със снимката (без снимка маха и двата знака) и отбелязва реда на въпроса. Интервалът
    // държи „**“ след него винаги в началото на дума, каквото и да е името. Маркерите се махат от текста
    // (въпроси, отговори, източници), за да не може модел или уеб страница да вмъкне снимка.
    const auto clean = [](QString text) {
        text.remove(kUserAvatarMarker);
        text.remove(kBotAvatarMarker);
        return text;
    };
    const bool botAvatar = !m_avatarImages[avatarSlot(Avatar::Role::Bot)].isNull();
    const QChar gap(0x2002);
    const QString userLabel = m_userName.isEmpty() ? u"Въпрос"_s : ChatArchive::escapeMarkdown(m_userName);
    const QString questionLabel = QString(kUserAvatarMarker) + gap + u"**"_s + userLabel + u":** "_s;
    // Редът на бота — щом има снимка или избрано име (иначе разговорът изглежда както без профили).
    const QString botLine = botAvatar || !m_botName.isEmpty()
                                ? QString(kBotAvatarMarker) + gap + u"**"_s + ChatArchive::escapeMarkdown(botName())
                                      + u"**\n\n"_s
                                : QString();
    const auto questionQuote = [&](const QString &text) {
        QStringList lines = clean(text).trimmed().split(u'\n');
        for (QString &line : lines)
            line = u"> "_s + line;
        lines.first() = u"> "_s + questionLabel + lines.first().mid(2);
        return lines.join(u'\n');
    };
    QString markdown;
    const int count = qBound(0, previousTurns, int(m_conversation.size()));
    const bool showSources = m_sourcesButton->isChecked();
    for (int i = 0; i < count; ++i) {
        const ConversationTurn &turn = m_conversation.at(i);
        const QString sources = showSources ? clean(m_turnSources.value(i)) : QString();
        markdown += questionQuote(turn.question) + u"\n\n"_s + botLine
                    + (turn.answer.trimmed().isEmpty() ? u"_Няма надежден отговор._"_s : clean(turn.answer).trimmed())
                    + (sources.isEmpty() ? QString() : u"\n\n"_s + sources) + u"\n\n---\n\n"_s;
    }
    if (!question.trimmed().isEmpty())
        markdown += questionQuote(question) + u"\n\n"_s;
    if (!latestMarkdown.trimmed().isEmpty())
        markdown += botLine + clean(latestMarkdown);

    QTextDocument *document = m_answerView->document();
    document->setMarkdown(markdown, features);  // изчиства и ресурсите — снимките се добавят наново
    spaceParagraphs(document, 10.0);
    insertAvatars(document);
    if (count == 0 || !scrollToLatest)
        return;
    // Най-новият въпрос — в горния край на прегледа (след като layout-ът е готов).
    QTimer::singleShot(0, this, [this] {
        QTextDocument *doc = m_answerView->document();
        for (QTextBlock block = doc->lastBlock(); block.isValid(); block = block.previous()) {
            if (isQuestionBlock(block)) {
                m_answerView->verticalScrollBar()->setValue(int(doc->documentLayout()->blockBoundingRect(block).top()));
                return;
            }
        }
    });
}

void MainWindow::renderSearch(const SearchResult &s)
{
    QStringList lines;
    lines << u"Модел: %1 · %2 · %3 · вход %4 / изход %5 токена%6%7"_s
                 .arg(s.model, callStatusText(s.status), seconds(s.latencyMs), formatTokens(s.usage.promptTokens),
                      formatTokens(s.usage.completionTokens),
                      s.searchCount < 0      ? QString()
                      : s.searchCount == 1 ? u" · 1 търсене"_s
                                           : u" · %1 търсения"_s.arg(s.searchCount),
                      s.retried ? u" · повторен опит с по-малко параметри"_s : QString());
    if (s.used)
        lines << u"Фактите са подадени на трите worker-а и на Judge (без адресите на връзките)."_s;
    else if (s.status == CallStatus::Ok)
        lines << u"Моделът не потърси в интернет (0 търсения според доставчика) — текстът му е по памет и НЕ е "
                 u"подаден на worker-ите."_s;
    else
        lines << u"Търсенето не даде факти: %1 — worker-ите отговориха без тях."_s.arg(s.error);
    if (!s.content.isEmpty())
        lines << QString() << u"Факти (както ги върна моделът):"_s << s.content;
    const auto list = [&lines](const QString &title, const QList<WebSource> &sources) {
        if (sources.isEmpty())
            return;
        lines << QString() << title.arg(sources.size());
        for (const WebSource &source : sources)
            lines << u"• "_s + source.url + (source.title.isEmpty() ? QString() : u" — "_s + source.title);
    };
    list(u"Показани под отговора (%1):"_s, s.sources);
    list(u"Посетени при търсенето (%1):"_s, s.consulted);
    m_searchView->setPlainText(lines.join(u'\n'));
}

void MainWindow::renderSavings(const CostReport &cost)
{
    const auto requests = [](qsizetype n) { return n == 1 ? u"1 заявка"_s : u"%1 заявки"_s.arg(n); };
    if (!cost.comparable) {
        // Няма отговор → няма с какво да се сравни.
        m_savingsTitle->setText(u"РЕАЛНО СПЕСТЕНИ РАЗХОДИ"_s);
        m_savingsValue->setText(u"—"_s);
        m_savingsValue->setProperty("state", QString());
        m_savingsValue->style()->unpolish(m_savingsValue);
        m_savingsValue->style()->polish(m_savingsValue);
        m_savingsDetails->setText(u"Платени <b>%1</b> — вход %2 / изход %3 токена (%4)<br>"
                                  u"Няма отговор, затова няма и сравнение със силния модел."_s
                                      .arg(formatUsd(cost.orchestrationUsd), formatTokens(cost.totalInputTokens),
                                           formatTokens(cost.totalOutputTokens), requests(cost.lines.size())));
        m_savingsDetails->setToolTip(QString());
        return;
    }
    // Без отрицателни „спестявания“: при по-скъпа оркестрация заглавието го казва, а сумата е разликата.
    const bool good = cost.savingsUsd >= 0.0;
    m_savingsTitle->setText(good ? u"РЕАЛНО СПЕСТЕНИ РАЗХОДИ"_s : u"ОРКЕСТРАЦИЯТА Е ПО-СКЪПА С"_s);
    m_savingsValue->setText(u"%1  (%2%)"_s.arg(formatUsd(std::abs(cost.savingsUsd)),
                                               QString::number(std::abs(cost.savingsPercent), 'f', 1)));
    m_savingsValue->setProperty("state", good ? u"good"_s : u"bad"_s);
    m_savingsValue->style()->unpolish(m_savingsValue);
    m_savingsValue->style()->polish(m_savingsValue);

    const QString strong = shortModel(cost.baselineModel).toHtmlEscaped();
    QStringList lines;
    lines << u"Оркестрация: <b>%1</b> — вход %2 / изход %3 токена (%4)"_s
                 .arg(formatUsd(cost.orchestrationUsd), formatTokens(cost.totalInputTokens),
                      formatTokens(cost.totalOutputTokens), requests(cost.lines.size()));
    lines << u"За сравнение — ако %1 отговори сам: <b>%2</b> — вход %3 / изход %4 токена%5"_s
                 .arg(strong, formatUsd(cost.baselineUsd), formatTokens(cost.baselineInputTokens),
                      formatTokens(cost.baselineOutputTokens),
                      cost.webSearchUsd > 0.0 ? u" + уеб търсене %1"_s.arg(formatUsd(cost.webSearchUsd))
                                              : QString());
    QString projection = u"При 1000 заявки: %1 %2"_s.arg(good ? u"спестени"_s : u"надплатени"_s,
                                                         formatUsd(std::abs(cost.savingsUsd) * 1000.0));
    if (cost.anyEstimated)
        projection += u" · ~ част от токените са оценка (API не върна usage)"_s;
    if (cost.abortedCalls > 0)
        projection += u" · %1 прекъснати заявки с неизвестна цена"_s.arg(cost.abortedCalls);
    lines << projection;
    m_savingsDetails->setText(lines.join(u"<br>"_s));
    QString tooltip = u"Сравнението е хипотетично: колко би струвало, ако силният модел (%1) сам напише отговор "
                      u"със същата дължина. Отговорът, който виждаш, е от worker моделите — Judge само избира.\n"
                      u"Токени за сравнението: %2."_s.arg(cost.baselineModel, cost.baselineMethod);
    if (cost.webSearchUsd > 0.0)
        tooltip += u"\nЗаявката е с уеб търсене, затова и сравнението включва едно търсене."_s;
    m_savingsDetails->setToolTip(tooltip);
}

void MainWindow::renderParagraphs(const QList<Paragraph> &paragraphs)
{
    m_paragraphTree->clear();
    // Първо избраните в реда на отговора, после отхвърлените.
    QList<Paragraph> ordered = paragraphs;
    std::stable_sort(ordered.begin(), ordered.end(), [](const Paragraph &a, const Paragraph &b) {
        if (a.selected != b.selected)
            return a.selected;
        return a.selected ? a.position < b.position : false;
    });

    const QColor dim = palette().color(QPalette::Disabled, QPalette::Text);
    const QString mode = m_hasResult ? m_lastResult.route.mode : QString();
    for (const Paragraph &p : std::as_const(ordered)) {
        auto *item = new QTreeWidgetItem(m_paragraphTree);
        QString preview = p.text;
        preview.replace(u'\n', u' ');
        item->setText(0, p.id);
        // Цял отговор (режими whole и direct) се избира или не; абзаците се подреждат.
        if (p.whole)
            item->setText(1, p.selected ? u"✓ избран"_s : u"✗ не е избран"_s);
        else
            item->setText(1, p.selected ? u"✓ взет · #%1"_s.arg(p.position + 1) : u"✗ отхвърлен"_s);
        item->setText(2, u"W%1 %2 · %3%4%5"_s.arg(p.workerIndex + 1)
                             .arg(p.whole ? workerModeTitle(mode, p.roleTitle) : p.roleTitle, shortModel(p.model),
                                  p.webGrounded ? u" · 🌐"_s : QString(),
                                  p.truncated ? u" · отрязан"_s : QString()));
        item->setText(3, (p.tokensEstimated ? u"~"_s : QString()) + QString::number(p.tokens));
        item->setText(4, preview);
        item->setToolTip(4, p.text);
        item->setToolTip(2, p.truncated ? p.model + u"\nотговорът е прекъснат от max_tokens"_s : p.model);
        if (p.selected) {
            item->setForeground(1, QColor(0x16, 0xa3, 0x4a));
        } else {
            for (int c = 0; c < m_paragraphTree->columnCount(); ++c)
                item->setForeground(c, dim);
        }
    }
}

void MainWindow::renderCalls(const OrchestrationResult &result)
{
    m_callsTree->clear();
    const CostReport &cost = result.cost;
    const auto addRow = [this](const QStringList &cells, const QString &tooltip, const QColor &color = QColor()) {
        auto *item = new QTreeWidgetItem(m_callsTree, cells);
        for (int c = 0; c < cells.size(); ++c) {
            item->setToolTip(c, tooltip);
            if (color.isValid())
                item->setForeground(c, color);
        }
        for (int c = 3; c < cells.size(); ++c)
            item->setTextAlignment(c, Qt::AlignRight | Qt::AlignVCenter);
        return item;
    };

    int lineIndex = 0;
    const auto priceText = [](const CostLine &line) {
        return line.aborted ? u"?"_s : formatUsd(line.costUsd) + (line.providerBilled ? u" ✓"_s : QString());
    };
    const RouteDecision &route = result.route;
    if (route.status != CallStatus::Skipped && lineIndex < cost.lines.size()) {  // рутерът е първият ред
        const CostLine &line = cost.lines.at(lineIndex++);
        const QString est = line.estimated ? u"~"_s : QString();
        QString tooltip = route.raw.trimmed().isEmpty() ? route.error : route.raw.trimmed();
        if (route.retried)
            tooltip += u"\n(повторен опит с по-малко параметри)"_s;
        tooltip += u"\n\n%1 · трудност %2 · търсене: %3 (%4)\nРешено от: %5\nНе влиза в базовата линия: силният "
                   u"модел би отговорил директно, без анализ."_s
                       .arg(route.categoryTitle)
                       .arg(route.difficulty)
                       .arg(route.search ? u"да"_s : u"не"_s, route.searchReason, routeOrigin(route));
        addRow({u"🧭 Рутер"_s, route.model, callStatusText(route.status), seconds(route.latencyMs),
                est + formatTokens(line.inputTokens), est + formatTokens(line.outputTokens), priceText(line)},
               tooltip, route.status == CallStatus::Ok ? QColor() : QColor(0xd9, 0x77, 0x06));
    }
    const SearchResult &s = result.search;
    if (s.status != CallStatus::Skipped && lineIndex < cost.lines.size()) {  // после търсенето
        const CostLine &line = cost.lines.at(lineIndex++);
        const QString est = line.estimated ? u"~"_s : QString();
        QString tooltip = s.status == CallStatus::Ok ? elided(s.content, 1200) : s.error;
        if (s.retried)
            tooltip += u"\n(повторен опит с по-малко параметри)"_s;
        if (s.status == CallStatus::Ok && !s.searched) {
            tooltip += u"\n\nМоделът не потърси (0 търсения според доставчика) — текстът е по памет, не е подаден "
                       u"на worker-ите и търсене не е таксувано."_s;
        } else if (s.used) {
            tooltip += s.sources.isEmpty() ? u"\n\nБез показани източници"_s
                                           : u"\n\nИзточници (%1):"_s.arg(s.sources.size());
            for (const WebSource &source : s.sources)
                tooltip += u"\n• "_s + elided(source.url, 120);
        }
        if (s.searched && !line.providerBilled && !line.aborted)
            tooltip += u"\nЦената включва ~%1 за търсенето (от конфигурацията)."_s
                           .arg(formatUsd(qMax(1, s.searchCount) * m_config.webSearch.pricePerRequest));
        QString status = callStatusText(s.status);
        if (s.status == CallStatus::Ok && !s.searched)
            status += u" · не потърси"_s;
        addRow({u"🌐 Търсене"_s, s.model, status, seconds(s.latencyMs), est + formatTokens(line.inputTokens),
                est + formatTokens(line.outputTokens),
                line.aborted ? u"?"_s : formatUsd(line.costUsd) + (line.providerBilled ? u" ✓"_s : QString())},
               tooltip, s.used ? QColor() : QColor(0xd9, 0x77, 0x06));
    }
    for (const WorkerResult &w : result.workers) {
        if (w.status == CallStatus::Skipped)
            continue;  // не участва в категорията — не е викан и няма ред в цената
        const CostLine line = lineIndex < cost.lines.size() ? cost.lines.at(lineIndex) : CostLine{};
        ++lineIndex;
        const QString est = line.estimated ? u"~"_s : QString();
        const QString price = priceText(line);
        QString tooltip = w.status == CallStatus::Ok ? elided(w.content, 1200) : w.error;
        if (w.retried)
            tooltip += u"\n(повторен опит с по-малко параметри)"_s;
        if (w.grounded)
            tooltip += u"\n\nПисал е с фактите от търсенето."_s;
        addRow({u"W%1 · %2"_s.arg(w.index + 1).arg(workerModeTitle(route.mode, w.roleTitle)), w.model,
                callStatusText(w.status) + (w.truncated ? u" (отрязан)"_s : QString()),
                seconds(w.latencyMs), est + formatTokens(line.inputTokens), est + formatTokens(line.outputTokens), price},
               tooltip, w.status == CallStatus::Ok ? QColor() : QColor(0xdc, 0x26, 0x26));
    }
    const JudgeOutcome &j = result.judge;
    if (j.status != CallStatus::Skipped && lineIndex < cost.lines.size()) {
        const CostLine &line = cost.lines.at(lineIndex);
        const QString est = line.estimated ? u"~"_s : QString();
        addRow({route.mode == "whole"_L1 ? u"Judge (избор на отговор)"_s : u"Judge (сортиране)"_s, j.model,
                callStatusText(j.status), seconds(j.latencyMs), est + formatTokens(line.inputTokens),
                est + formatTokens(line.outputTokens), priceText(line)},
               j.error.isEmpty() ? j.rawContent : j.error);
    }

    QFont bold = m_callsTree->font();
    bold.setBold(true);
    auto *total = addRow({u"Общо оркестрация"_s, QString(), QString(), seconds(result.totalLatencyMs),
                          formatTokens(cost.totalInputTokens), formatTokens(cost.totalOutputTokens),
                          formatUsd(cost.orchestrationUsd)},
                         u"✓ = сума, отчетена от доставчика (usage.cost / cost.total); "
                         u"иначе — токени × цена от конфигурацията"_s);
    auto *baseline = addRow({u"Сравнение: ако отговори сам"_s, cost.baselineModel, QString(), QString(),
                             formatTokens(cost.baselineInputTokens), formatTokens(cost.baselineOutputTokens),
                             cost.comparable ? formatUsd(cost.baselineUsd) : u"—"_s},
                            cost.comparable
                                ? u"Хипотетично: силният модел пише сам отговор със същата дължина — не е викан и "
                                  u"отговорът не е от него.\n"_s
                                      + cost.baselineMethod
                                      + (cost.webSearchUsd > 0.0
                                             ? u"\n+ уеб търсене %1"_s.arg(formatUsd(cost.webSearchUsd))
                                             : QString())
                                : u"Няма отговор → няма с какво да се сравни."_s);
    for (int c = 0; c < m_callsTree->columnCount(); ++c) {
        total->setFont(c, bold);
        baseline->setFont(c, bold);
    }
}

void MainWindow::renderJudge(const JudgeOutcome &j)
{
    QStringList lines;
    lines << u"Модел: %1"_s.arg(j.model);
    lines << u"Статус: %1 · %2 · вход %3 / изход %4 токена%5%6"_s.arg(
        callStatusText(j.status), seconds(j.latencyMs), formatTokens(j.usage.promptTokens),
        formatTokens(j.usage.completionTokens),
        j.usage.reasoningTokens > 0 ? u" (от тях %1 reasoning)"_s.arg(formatTokens(j.usage.reasoningTokens))
                                    : QString(),
        j.usage.reported ? QString() : u" (оценка)"_s);
    lines << u"Метод на избора: %1"_s.arg(selectionMethodText(j.method));
    lines << u"Финален ред: %1"_s.arg(j.finalOrder.join(u", "_s));
    if (!j.parse.unknownIds.isEmpty())
        lines << u"Несъществуващи ID-та (игнорирани): %1"_s.arg(j.parse.unknownIds.join(u", "_s));
    if (!j.error.isEmpty())
        lines << u"Бележка/грешка: %1"_s.arg(j.error);
    if (j.retried)
        lines << u"Повторен опит без response_format/extra_params след HTTP 400."_s;
    lines << QString() << u"——— Суров отговор на Judge ———"_s << (j.rawContent.isEmpty() ? u"(няма)"_s : j.rawContent);
    lines << QString() << u"——— Изпратено към Judge (user съобщение) ———"_s
          << (j.requestPreview.isEmpty() ? u"(Judge не е извикан)"_s : j.requestPreview);
    m_judgeView->setPlainText(lines.join(u'\n'));
}

void MainWindow::updateDebugStretch(bool expanded)
{
    m_mainLayout->setStretchFactor(m_debugSection, expanded ? 2 : 0);
}

// ------------------------------------------------------ ModelChecker ----

void MainWindow::refreshModels()
{
    if (m_checker->isRunning())
        return;
    m_checkerUserInitiated = true;
    m_checker->refresh(m_configPath);
}

void MainWindow::onCheckerStarted(const QString &url)
{
    m_refreshButton->setEnabled(false);
    m_refreshButton->setText(u"⟳ Проверка…"_s);
    updateJudgeComboState();  // проверката презаписва файла — изборът на Judge изчаква
    statusBar()->showMessage(u"ModelChecker: изтегляне на цените от %1…"_s.arg(url));
}

void MainWindow::onCheckerFinished(const ModelCheckReport &report)
{
    m_refreshButton->setText(u"⟳ Обнови моделите"_s);
    m_refreshButton->setEnabled(!m_engine->isBusy());
    updateJudgeComboState();
    statusBar()->showMessage(report.ok ? u"ModelChecker: %1"_s.arg(report.summary())
                                       : u"ModelChecker: %1"_s.arg(report.error),
                             12'000);
    if (!m_checkerUserInitiated)
        return;
    m_checkerUserInitiated = false;

    if (!report.ok) {
        QMessageBox::warning(this, u"Обнови моделите"_s, report.error);
        return;
    }
    QString text = u"<p>%1</p>"_s.arg(report.summary().toHtmlEscaped());
    if (!report.changes.isEmpty()) {
        text += u"<p><b>Промени в models_config.json:</b></p><ul>"_s;
        for (const QString &c : report.changes)
            text += u"<li>%1</li>"_s.arg(c.toHtmlEscaped());
        text += u"</ul>"_s;
    }
    if (!report.warnings.isEmpty()) {
        text += u"<p><b>Бележки:</b></p><ul>"_s;
        for (const QString &w : report.warnings)
            text += u"<li>%1</li>"_s.arg(w.toHtmlEscaped());
        text += u"</ul>"_s;
    }
    QMessageBox box(QMessageBox::Information, u"Обнови моделите"_s, text, QMessageBox::Ok, this);
    box.setTextFormat(Qt::RichText);
    box.exec();
}

void MainWindow::onConfigUpdated(const AppConfig &config)
{
    applyConfig(config);
}

void MainWindow::appendLog(const QString &line)
{
    m_logView->appendPlainText(u"[%1] %2"_s.arg(QTime::currentTime().toString(u"HH:mm:ss"_s), line));
    m_logView->verticalScrollBar()->setValue(m_logView->verticalScrollBar()->maximum());
    qCInfo(lcMoa).noquote() << line;  // и в „Application Output“ на Qt Creator / stderr
}
