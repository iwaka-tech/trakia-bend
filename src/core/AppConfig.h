#pragma once

// Конфигурация на приложението (models_config.json): доставчик, модели по роли,
// цени, параметри на оркестрацията и критерии за ModelChecker.

#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QStringView>

// Цени в USD за 1 милион токена.
struct ModelPricing
{
    double inputPerMillion = 0.0;
    double outputPerMillion = 0.0;

    double costUsd(qint64 inputTokens, qint64 outputTokens) const
    {
        return (double(inputTokens) * inputPerMillion + double(outputTokens) * outputPerMillion)
               / 1'000'000.0;
    }
};

struct ModelSpec
{
    QString id;               // идентификатор при доставчика, напр. "google/gemini-2.5-flash-lite"
    ModelPricing pricing;
    QJsonObject extraParams;  // сливат се в тялото на заявката (reasoning, provider, ...)
    int maxTokensOverride = 0;  // > 0 замества общия max_tokens за ролята
    // Нивата на „мислене“ (reasoning effort), които моделът приема — от каталога (ModelChecker) или
    // на ръка. Профилът на категорията иска ниво, а то се свежда до поддържаното (pickEffort).
    QStringList reasoningEfforts;     // "reasoning_efforts"; [] = моделът не „мисли“
    bool reasoningKnown = false;      // във файла има "reasoning_efforts" (иначе нивото се праща както е)
    bool reasoningMandatory = false;  // "reasoning_mandatory": „мисленето“ не може да се изключи
    // "api": "decisions" — моделът не пише текст, а отговаря на въпроси с вероятности през
    // POST {base_url}/decisions (OpenRouter Decisions API, напр. google/gemini-decision-2). Само за
    // Judge: при абзаци пита „да остане ли“ за всеки абзац, при цели отговори — кой е най-добрият.
    QString api;                      // "" = /chat/completions
    double decisionThreshold = 0.5;   // "decision_threshold": абзацът остава при вероятност ≥ прага

    bool isValid() const { return !id.trimmed().isEmpty(); }
    bool isDecisionModel() const { return api == QLatin1String("decisions"); }
};

struct WorkerSlot
{
    QString role;  // facts | examples | risks (виж Prompts::kWorkerRoles)
    ModelSpec model;
};

// Вариант в менюто „Judge“ (judge_options във файла). Моделите със задължително „мислене“
// (reasoning) имат extra_params с най-ниското усилие и max_tokens с място за reasoning токените.
struct JudgeOption
{
    QString title;  // текст в менюто, напр. "GPT-6.2 Sol"
    ModelSpec model;
};

struct ProviderConfig
{
    QString name = QStringLiteral("OpenRouter");
    QString baseUrl = QStringLiteral("https://openrouter.ai/api/v1");  // OpenAI-съвместим корен
    QString apiKeyEnv = QStringLiteral("OPENROUTER_API_KEY");
    // auto (по хоста в base_url) | openrouter | concentrate | generic — особеностите на API-то
    QString kind = QStringLiteral("auto");
    QJsonObject extraHeaders;  // напр. {"X-Title": "..."}
    QJsonObject extraParams;   // сливат се в тялото на всяка заявка (extra_params на модела печелят)
};

struct OrchestrationSettings
{
    int workerTimeoutMs = 10'000;   // QTimer таймаут на всяка worker заявка
    int judgeTimeoutMs = 30'000;
    int workerMaxTokens = 450;
    int judgeMaxTokens = 100;       // JSON с ID-та е < 50 токена; оставяме резерв
    double workerTemperature = 0.4;
    double judgeTemperature = 0.0;
    QString judgeResponseFormat = QStringLiteral("json_object");  // json_object | json_schema | none
    int minParagraphChars = 25;
    int maxParagraphsPerWorker = 4;
    bool dropTruncatedTail = true;  // при finish_reason=length пропускаме недовършения абзац
};

// Уеб търсене (отметката „Уеб търсене“ в UI): преди worker-ите моделът на worker-а searcher търси
// веднъж и извлича кратък списък с факти и източници; него получават и трите worker-а, и Judge.
// params се сливат в тялото на тази заявка. Начинът зависи от доставчика
// (AppConfig::defaultWebSearchApi/Params):
//  OpenRouter  — api "chat_completions": /chat/completions + {"plugins": [{"id": "web", "max_results": 3}]};
//                източниците са message.annotations[].url_citation.
//  Concentrate — api "responses": POST /responses, където търсенето е документирано като инструмент
//                (web_search_options в Chat Completions се приема, но не търси):
//                {"tools": [{"type": "web_search", ...}], "tool_choice": "required", ...};
//                източниците са output_text.annotations[] и web_search_call.action.sources[], а
//                tool_usage показва дали изобщо е търсено.
struct WebSearchSettings
{
    QString searcher = QStringLiteral("facts");  // моделът на кой worker търси: facts | examples | risks
    QString api = QStringLiteral("chat_completions");  // chat_completions | responses
    QJsonObject params;              // празно = доставчикът няма настроено търсене
    int maxTokens = 900;             // за фактите от търсенето (до 8 точки с връзки)
    int timeoutMs = 25'000;          // таймаут на търсенето; worker-ите тръгват след него
    double pricePerRequest = 0.007;  // USD за едно търсене: оценка, ако доставчикът не върне цената,
                                     // и добавка към базовата линия (тя също би търсила)

    bool isAvailable() const { return !params.isEmpty(); }
    bool usesResponsesApi() const { return api == QLatin1StringView("responses"); }
};

// Рутер: преди всичко друго евтин модел определя категорията на въпроса, нуждата от търсене и
// трудността — JSON с изброени стойности ({"category", "search", "difficulty"}). Категорията избира
// профил от "categories". Поздрави и благодарности се разпознават локално, без рутера.
struct RouterSettings
{
    bool enabled = true;
    QString modelRole = QStringLiteral("facts");  // чий модел анализира: facts | examples | risks | judge
    int maxTokens = 150;
    int timeoutMs = 6'000;  // при таймаут или грешка: профилът „facts“ (както без рутер)
    QString responseFormat = QStringLiteral("json_schema");  // json_schema | json_object | none
};

// Профил на категория въпроси — как се отговаря и колко „мислят“ моделите:
//  direct     — един модел отговаря директно, без Judge (разговор)
//  paragraphs — ролите с дословните им промптове → абзаци → Judge избира абзаци (факти)
//  whole      — моделите дават цели отговори без ролевите промптове → Judge избира един
struct CategoryProfile
{
    QString key;                 // chat | facts | code | math | howto | writing
    QString mode;                // direct | paragraphs | whole
    QStringList workers;         // роли (facts | examples | risks); при direct отговаря първата
    int maxTokens = 0;           // 0 = orchestration.worker_max_tokens
    int timeoutMs = 0;           // 0 = orchestration.worker_timeout_ms
    double temperature = -1.0;   // < 0 = orchestration.worker_temperature
    QStringList effort;          // усилие при трудност 1, 2, 3; празно = по extra_params на модела
    QString search = QStringLiteral("auto");  // при „Търсене: Авто“ — auto | always | never

    // Нивото за трудност 1..3 (по-краткият списък важи и за по-високите трудности); "" = без промяна.
    QString effortFor(int difficulty) const
    {
        return effort.isEmpty() ? QString() : effort.value(qBound(0, difficulty - 1, int(effort.size()) - 1));
    }
};

struct CheckerRoleCriteria
{
    int minContext = 32'000;
    double maxOutputPricePerM = 0.0;  // 0 = без лимит
    int minParamsB = 0;               // 0 = без проверка (по име: "-24b-")
    int typicalInputTokens = 250;     // за оценка на цената на типична заявка
    int typicalOutputTokens = 450;
    QStringList allow;  // glob шаблони; при Judge редът е приоритет
    QStringList deny;
};

struct ModelCheckerSettings
{
    QString sourceUrl = QStringLiteral("https://openrouter.ai/api/v1/models");
    bool refreshOnStartup = true;
    bool autoApply = true;
    bool allowFreeModels = false;
    int timeoutMs = 20'000;
    int expiryMarginDays = 30;
    CheckerRoleCriteria worker;
    CheckerRoleCriteria judge;
    QString lastUpdated;
    QString lastSummary;
};

class AppConfig
{
public:
    ProviderConfig provider;
    OrchestrationSettings orchestration;
    QList<WorkerSlot> workers;  // винаги точно 3 (по една за всяка роля)
    ModelSpec judge;
    bool judgePinned = false;        // judge.pinned: избран ръчно → ModelChecker не го сменя
    QList<JudgeOption> judgeOptions; // без "judge_options" във файла — от шаблона на доставчика
    WebSearchSettings webSearch;  // без "web_search.params" във файла — по доставчика
    RouterSettings router;
    QList<CategoryProfile> categories;  // по една за всяка от categoryKeys(); липсващите — вградените
    ModelCheckerSettings checker;
    QJsonObject recommendations;  // последните препоръки на ModelChecker (информативно)

    static AppConfig fromJson(const QJsonObject &root);
    QJsonObject toJson() const;

    static bool loadFile(const QString &path, AppConfig *out, QString *error);
    bool saveFile(const QString &path, QString *error) const;

    // Вградената конфигурация по подразбиране (:/config/models_config.json).
    static QByteArray defaultConfigJson();
    static AppConfig builtInDefaults();

    // Готови доставчици за менюто „Доставчик“. Всеки има свой файл в configDirectory(),
    // създаван при първия избор от вградения шаблон. API ключовете не са във файловете.
    struct ProviderPreset
    {
        QString key;               // openrouter | concentrate | google (запомня се в QSettings)
        QString title;             // текст в менюто (= provider.name в шаблона)
        QString fileName;          // файл в configDirectory()
        QString templateResource;  // вграден шаблон (:/config/...)
    };
    static const QList<ProviderPreset> &providerPresets();  // първият е по подразбиране (OpenRouter)
    static const ProviderPreset *findPreset(QStringView key);
    static const ProviderPreset *presetForPath(const QString &configPath);  // nullptr = друг файл
    static QString presetConfigPath(const ProviderPreset &preset);
    static QByteArray presetTemplateJson(const ProviderPreset &preset);
    // До .exe, ако там има models_config.json (портативен режим), иначе AppConfigLocation.
    static QString configDirectory();
    // Последно избраният доставчик (QSettings) — ползва се при старт без --config.
    static QString rememberedPresetKey();
    static void rememberPresetKey(const QString &key);

    // 1) --config <път>  2) файлът на последно избрания доставчик в configDirectory()
    // 3) configDirectory()/models_config.json (OpenRouter)
    static QString resolveConfigPath(const QStringList &arguments);
    // Създава файла, ако липсва — от шаблона със същото име (concentrate.json, google_ai_studio.json),
    // иначе от models_config.json.
    static bool ensureConfigFile(const QString &path, QString *error);

    // Особености на доставчика:
    //  OpenRouter  — usage.include → реалната цена в usage.cost; reasoning: {"effort": ...}
    //  Concentrate — max_completion_tokens; reasoning_effort; реалната цена в cost.total
    //  Generic     — само стандартните полета на OpenAI Chat Completions
    enum class ProviderKind { Generic, OpenRouter, Concentrate };
    ProviderKind providerKind() const;  // provider.kind или — при "auto" — по хоста
    bool isOpenRouter() const { return providerKind() == ProviderKind::OpenRouter; }
    bool isConcentrate() const { return providerKind() == ProviderKind::Concentrate; }
    static QString userAgent();         // честен User-Agent за всички HTTP заявки
    static QJsonObject defaultWebSearchParams(ProviderKind kind);  // {} при Generic
    static QString defaultWebSearchApi(ProviderKind kind);         // "responses" при Concentrate
    // Старият формат за Concentrate ({"web_search_options": {...}} в Chat Completions — приема се,
    // но не търси) → инструментът web_search за /responses със същия размер и местоположение.
    static QJsonObject concentrateSearchFromChatOptions(const QJsonObject &chatParams);
    // judge_options от вградения шаблон на доставчика (OpenRouter, Concentrate); {} при Generic.
    static QList<JudgeOption> defaultJudgeOptions(ProviderKind kind);
    // Вариантът със същия модел като текущия Judge; nullptr = Judge не е от менюто.
    const JudgeOption *currentJudgeOption() const;
    // Менюто „Judge“: вариантът става Judge и се „закача“ (ModelChecker не го сменя).
    bool pinJudge(const QString &modelId);  // false = няма такъв вариант
    // „Авто“: ModelChecker избира отново. Връща true, ако Judge е върнат веднага от последната
    // приложена препоръка ("recommendations"); иначе остава до следващата проверка.
    bool unpinJudge();
    // Моделът, който „Авто“ ползва: текущият Judge или — при закачен — последната приложена препоръка.
    QString autoJudgeId() const;

    QString chatCompletionsUrl() const;
    QString responsesUrl() const;  // {base_url}/responses — търсенето при Concentrate
    QString decisionsUrl() const;  // {base_url}/decisions — Judge с "api": "decisions"
    // С кой модел се сравнява цената („ако X отговори сам“). Обикновено Judge, но Decision модел не
    // може да напише отговор — тогава първият вариант от „Judge“, който пише текст, или последната
    // приложена препоръка на ModelChecker.
    ModelSpec baselineModel() const;
    QString apiKeyFromEnvironment() const;
    QString providerHost() const;
    // Моделът, който търси в интернет: на worker-а web_search.searcher (иначе на първия worker).
    ModelSpec webSearchModel() const;
    // Моделът на рутера: на worker-а router.model_role или Judge ("judge").
    ModelSpec routerModel() const;
    bool validate(QString *error) const;

    // Категориите в реда на менюто: chat, facts, code, math, howto, writing.
    static const QStringList &categoryKeys();
    static QString categoryTitle(const QString &key);  // „Разговор“, „Факти и обяснения“, …
    static QString categoryShortTitle(const QString &key);  // за чиповете: „Факти“, „Стъпки“, …
    static QList<CategoryProfile> defaultCategories();
    const CategoryProfile *category(const QString &key) const;  // nullptr = непозната категория
    // Нивата на „мислене“ от най-ниското: none, minimal, low, medium, high, xhigh, max.
    static const QStringList &reasoningLevels();

    static QString roleTitle(const QString &roleKey);
    static bool isWorkerRole(const QString &roleKey);  // facts | examples | risks

private:
    QJsonObject m_raw;  // оригиналният JSON — непознатите полета се запазват при запис
};

Q_DECLARE_METATYPE(AppConfig)
