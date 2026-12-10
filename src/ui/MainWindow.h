#pragma once

#include "AppConfig.h"
#include "Avatar.h"
#include "ChatArchive.h"
#include "ModelChecker.h"
#include "OrchestratorEngine.h"

#include <QDateTime>
#include <QImage>
#include <QMainWindow>

class BackgroundWidget;
class CollapsibleSection;
class GripSplitter;
class PortraitButton;
class QueryEdit;
class QAction;
class QCloseEvent;
class QComboBox;
class QFrame;
class QLabel;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QShowEvent;
class QTextBrowser;
class QTextDocument;
class QToolButton;
class QTreeWidget;
class QVBoxLayout;

// Само визуализация: цялата логика е в OrchestratorEngine и ModelChecker.
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(const QString &configPath, QWidget *parent = nullptr);
    ~MainWindow() override;

    // „🖼 Фон“: картинката зад прозореца (PNG, JPEG или анимиран GIF), без диалог; празен път = без фон.
    // Изборът се помни. При липсващ или повреден файл връща false (причината — в *error, в лентата за
    // състоянието и в лога) и прозорецът остава без фон.
    bool setBackgroundFile(const QString &path, QString *error = nullptr);

    // „🧑 Профили“: твоята снимка (до въпросите) или на бота (над отговорите), без диалог; празен път =
    // махни снимката. Картинката се изрязва на квадрат и се пази като PNG копие (Avatar::storagePath), а
    // изборът се помни. При грешка връща false (причината — в *error, в лентата за състоянието и в лога),
    // а предишната снимка остава.
    bool setAvatarFile(Avatar::Role role, const QString &path, QString *error = nullptr);
    QImage avatarImage(Avatar::Role role) const;  // запазената снимка (до 256 × 256); празна = няма

    // „🧑 Профили → Имена…“ без диалог: твоето име (празно — „Въпрос:“), името на ИИ (празно — „Тракиа-Бенд“)
    // и дали твоето име да се праща на моделите. Почиства ги (Avatar::cleanName) и ги помни.
    void setNames(const QString &userName, const QString &botName, bool shareUserName);
    QString userName() const { return m_userName; }  // празно — без име
    QString botName() const;                          // избраното или Avatar::defaultBotName()
    bool sharesUserName() const { return m_shareUserName; }

    // „💾 Записване“: папката за чатовете (празно — ChatArchive::defaultFolder()) и автоматичното
    // записване (след всеки отговор, при „Нов разговор“ и при затваряне). Изборът се помни.
    void setChatFolder(const QString &folder);
    QString chatFolder() const;
    void setChatAutosave(bool on);
    bool chatAutosave() const { return m_chatAutosave; }
    // Записва текущия разговор в неговия файл (ChatArchive::fileName в chatFolder()). Без разговор или при
    // грешка връща false, а причината е в *error.
    bool saveChat(QString *error = nullptr);
    QString chatFilePath() const { return m_chatFile; }  // файлът на текущия разговор; празно — още не е записан

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;  // първото показване: запомнената височина на полето

private slots:
    void sendQuery();
    void cancelQuery();
    void refreshModels();
    void switchProvider(int index);  // менюто „Доставчик“ → друг конфигурационен файл
    void switchJudge(int index);     // менюто „Judge“ → вариант от judge_options или „Авто“
    void editApiKey();
    void openConfigFolder();
    void copyAnswer();
    void newConversation();  // „Нов разговор“: предишните въпроси вече не се изпращат

    void onRunStarted(int runId, const QString &question);
    void onRouteStarted(const QString &model);
    void onRouteFinished(const RouteDecision &route);
    void onSearchStarted(const QString &model);
    void onSearchFinished(const SearchResult &result);
    void onWorkerStarted(int index, const QString &model, bool grounded);
    void onWorkerFinished(const WorkerResult &result);
    void onJudgeStarted(const QString &model, int candidateCount);
    void onJudgeFinished(const JudgeOutcome &outcome);
    void onRunFinished(const OrchestrationResult &result);
    void onRunFailed(const QString &message);
    void onRunCancelled();

    void onCheckerStarted(const QString &url);
    void onCheckerFinished(const ModelCheckReport &report);
    void onConfigUpdated(const AppConfig &config);

    void appendLog(const QString &line);

private:
    void buildUi();
    void applyStyle();
    void loadConfig();
    void applyConfig(const AppConfig &config);
    void populateProviderCombo();
    void selectProviderItem(const QString &configPath);  // без сигнал за смяна
    void populateJudgeCombo();     // от m_config: „Авто“, judge_options и евентуално ръчно вписан Judge
    void updateJudgeComboState();  // забранено по време на заявка и на проверка на цените
    void updateApiKeyState();
    // „⚙ Опции“: доставчик, API ключ, конфигурация, Judge и „Обнови моделите“. remember — запомни
    // избора (QSettings); без ключ лентата се отваря сама, без да се запомня.
    void setOptionsOpen(bool open, bool remember);
    void updateOptionsButton();
    void setModelsOpen(bool open);  // стрелката „Модели“: таблицата с моделите и нивата на мислене
    // Височината на полето за въпроса (горната част на плъзгача); отговорът взема останалото място.
    void setQueryHeight(int height);
    void chooseBackground();        // „🖼 Фон → Избери картинка…“: диалог за файл
    void updateBackgroundMenu();    // отметката на приглушаването, „Без фон“ и подсказката на бутона
    void chooseAvatar(Avatar::Role role);  // „Моята снимка… / Снимката на бота…“: диалог за файл
    void restoreAvatars();                 // снимките от предишното пускане (изтрито копие → съобщение)
    void updateAvatarMenu();               // иконките, „Махни …“ и подсказката на бутона
    void editNames();                      // „Имена…“: диалог с двете имена и отметката
    // Маркерите в разговора (виж renderConversation): профилните снимки, ако ги има (иначе маркерът се
    // маха), редът на всеки въпрос се отбелязва (kQuestionBlockProperty), а редът на бота — плътно над отговора.
    void insertAvatars(QTextDocument *document) const;
    void refreshConversationView();        // прерисува показания разговор, без да мести прегледа
    void chooseChatFolder();               // „Папка за чатовете…“: диалог за папка
    void openChatFolder();                 // „Отвори папката“ (създава я, ако я няма)
    void updateChatMenu();                 // текстът на „💾 Записване“, отметката, пътят и подсказката
    // Автоматичното записване: при включено записване и незаписани ходове. Успехът — в лога, грешката —
    // и в лентата за състоянието. false (и защо — в error) само когато опитът за запис не е успял.
    bool autosaveChat(QString *error = nullptr);
    ChatArchive::Chat currentChat() const;
    void renderModels();            // таблицата „Модели“ от m_config и последния резултат
    void updateAnswerHeader();      // „Сглобен / Избран / Директен отговор“ и от кой модел е
    struct AnswerHeader
    {
        QString title;   // „Сглобен отговор“
        QString origin;  // „· 3 от 3 абзаца от W1, подредени от Judge“
        QString tip;
    };
    AnswerHeader answerHeader(const OrchestrationResult &result) const;
    // За записания чат: заглавието на отговора и цената — „Сглобен отговор · … · $0.0089“.
    QString answerNote(const OrchestrationResult &result) const;
    void updateWebSearchState();  // наличност и подсказка според web_search на доставчика
    void updateCategoryState();   // подсказката на „Категория“ според router в конфигурацията
    void updateEffortState();     // подсказката на „🧠 Мислене“: нивата по вид от профилите в конфигурацията
    // „🌐 Търсене“: Авто / Винаги / Никога; без настроено търсене при доставчика — Никога.
    SearchMode searchMode() const;
    QString storedApiKey() const;
    void setBusy(bool busy);
    void resetRunView();
    void resetChips();
    void updateSearchChipVisibility();  // чипът „Търсене“ — освен при „Никога“ (и без търсене)
    // Етикетът на worker чипа: ролята (абзаци), „Отговор“ (цели отговори) или „Разговор“.
    QString workerTitle(int index) const;
    void updateConversationState();     // „разговор: N въпроса“ и бутона „Нов разговор“
    void setChip(QLabel *chip, const QString &state, const QString &text, const QString &tooltip = QString());
    // Разговорът като чат: първите previousTurns от m_conversation, после question и latestMarkdown;
    // най-новият въпрос се превърта в горния край на прегледа (освен при scrollToLatest = false).
    // Профилите: твоето име (или „Въпрос:“) и снимка — пред всеки въпрос; името на бота и снимката му —
    // на ред над всеки отговор (редът го има, щом има снимка или избрано име).
    void renderConversation(const QString &question, const QString &latestMarkdown, int previousTurns,
                            bool scrollToLatest = true);
    void renderAnswer();
    // „Покажи източниците“: уеб връзките под отговора или бележка защо няма (без търсене и т.н.).
    QString sourcesSection(const OrchestrationResult &result) const;
    void renderSearch(const SearchResult &search);
    void renderSavings(const CostReport &cost);
    void renderParagraphs(const QList<Paragraph> &paragraphs);
    void renderCalls(const OrchestrationResult &result);
    void renderJudge(const JudgeOutcome &judge);
    void updateDebugStretch(bool expanded);

    QString m_configPath;
    AppConfig m_config;
    OrchestratorEngine *m_engine = nullptr;
    ModelChecker *m_checker = nullptr;
    bool m_checkerUserInitiated = false;
    bool m_hasResult = false;
    OrchestrationResult m_lastResult;
    QList<ConversationTurn> m_conversation;  // въпросите и отговорите досега (последният = m_lastResult)
    QStringList m_turnSources;               // за всеки ход в m_conversation: sourcesSection() на резултата
    QString m_pendingQuestion;               // въпросът на текущата заявка
    QDateTime m_pendingAskedAt;              // кога е изпратен
    RouteDecision m_route;                   // маршрутът на текущата (или последната) заявка
    bool m_routeKnown = false;               // routeFinished е дошъл за текущата заявка

    BackgroundWidget *m_background = nullptr;  // централният widget: фонът по избор („🖼 Фон“)
    QPushButton *m_backgroundButton = nullptr;
    QList<QAction *> m_dimActions;             // „Приглушаване: слабо / средно / силно“
    QAction *m_noBackgroundAction = nullptr;
    // „🧑 Профили“; индекс 0 — твоята снимка, 1 — на бота (Avatar::Role).
    QPushButton *m_avatarButton = nullptr;
    QImage m_avatarImages[2];                // празна = без снимка
    QAction *m_avatarChooseActions[2] = {};  // „Моята снимка…“, „Снимката на бота…“ (с иконката)
    QAction *m_avatarClearActions[2] = {};   // „Махни моята снимка“, „Махни снимката на бота“
    QString m_userName;                      // празно — „Въпрос:“
    QString m_botName;                       // празно — Avatar::defaultBotName()
    bool m_shareUserName = false;            // „ИИ да знае и моето име“
    // „💾 Записване“ и текущият разговор като файл.
    QPushButton *m_chatButton = nullptr;
    QAction *m_chatAutosaveAction = nullptr;
    QAction *m_chatSaveAction = nullptr;
    QAction *m_chatOpenAction = nullptr;
    QString m_chatFolder;                    // празно — ChatArchive::defaultFolder()
    bool m_chatAutosave = true;
    QList<ChatArchive::Turn> m_chatTurns;    // за всеки ход в m_conversation: времената, връзките, бележката
    QDateTime m_chatStarted;                 // първият въпрос на разговора — за името на файла
    QString m_chatFile;                      // файлът на разговора след първото записване
    bool m_chatDirty = false;                // има ходове (или имена), които още не са във файла
    // Какво показва разговорът сега — аргументите на последното renderConversation (за прерисуване след
    // смяна на снимка); m_shownTurns < 0 — прегледът е празен или показва друго.
    QString m_shownQuestion;
    QString m_shownMarkdown;
    int m_shownTurns = -1;
    QVBoxLayout *m_mainLayout = nullptr;
    QLabel *m_modelsLabel = nullptr;
    QToolButton *m_modelsToggle = nullptr;  // стрелката „Модели“
    QFrame *m_modelsPanel = nullptr;
    QTreeWidget *m_modelsTree = nullptr;
    QLabel *m_effortLabel = nullptr;        // нивата на мислене по вид на въпроса
    QPushButton *m_optionsButton = nullptr;
    QFrame *m_optionsBar = nullptr;
    QLabel *m_refreshHint = nullptr;        // какво прави „Обнови моделите“
    QComboBox *m_providerCombo = nullptr;
    QComboBox *m_judgeCombo = nullptr;
    QPushButton *m_refreshButton = nullptr;
    QPushButton *m_apiKeyButton = nullptr;
    QPushButton *m_configButton = nullptr;
    // Плъзгачът между въпроса и отговора: горе — полето, изборите под него и „Изпрати“; долу — „Етапи и
    // цена“, заглавието и отговорът. Дръжката сменя височината на полето (помни се, kQueryHeightKey).
    GripSplitter *m_splitter = nullptr;
    QWidget *m_questionPane = nullptr;
    bool m_queryHeightApplied = false;  // запомнената височина е приложена (при първото показване)
    QueryEdit *m_queryEdit = nullptr;  // Enter изпраща, Shift+Enter — нов ред
    QPushButton *m_sendButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QComboBox *m_searchModeCombo = nullptr;  // „🌐 Търсене: Авто ▾“ (Авто / Винаги / Никога)
    QComboBox *m_categoryCombo = nullptr;    // „🧭 Авто“ или ръчно избрана категория
    QComboBox *m_effortCombo = nullptr;      // „🧠 Мислене: Авто ▾“ (Авто / none / low / medium / high)
    QComboBox *m_lengthCombo = nullptr;      // „📏 Отговор: Обичаен ▾“ (Обичаен / Подробен)
    QProgressBar *m_progress = nullptr;
    QLabel *m_routeChip = nullptr;
    QLabel *m_searchChip = nullptr;
    QLabel *m_searchArrow = nullptr;
    QList<QLabel *> m_workerChips;
    QLabel *m_judgeChip = nullptr;
    QLabel *m_savingsTitle = nullptr;
    QLabel *m_savingsValue = nullptr;
    QLabel *m_savingsDetails = nullptr;
    QLabel *m_answerTitle = nullptr;
    QLabel *m_answerOrigin = nullptr;  // от кой worker/модел е последният отговор и кой го е избрал
    QLabel *m_conversationLabel = nullptr;
    PortraitButton *m_newChatButton = nullptr;  // Джоузеф Вайценбаум (ELIZA)
    QTextBrowser *m_answerView = nullptr;
    PortraitButton *m_sourcesButton = nullptr;  // Марин Дринов (Българската народна библиотека, 1879)
    PortraitButton *m_copyButton = nullptr;  // Софроний Врачански (първият препис на „История славянобългарска“)
    CollapsibleSection *m_debugSection = nullptr;
    CollapsibleSection *m_stagesSection = nullptr;  // „Етапи и цена“: чиповете и индикаторът за спестяването
    QTreeWidget *m_paragraphTree = nullptr;
    QTreeWidget *m_callsTree = nullptr;
    QPlainTextEdit *m_searchView = nullptr;
    QPlainTextEdit *m_judgeView = nullptr;
    QPlainTextEdit *m_logView = nullptr;
};
