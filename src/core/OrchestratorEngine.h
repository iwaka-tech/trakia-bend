#pragma once

// OrchestratorEngine — Mixture-of-Agents с екстрактивно пренареждане.
//
//   въпрос (+ последните въпроси и отговори от разговора)
//      │
//      ├─► [Маршрут] локални правила (поздрав → разговор; думи за време → търсене), после евтин
//      │             рутер: {"category", "search", "difficulty"} → профил от "categories"
//      ├─► [Търсене] (Авто: по маршрута · Винаги · Никога): един евтин модел търси веднъж в интернет
//      │             и връща кратък списък с факти и източници — него получават worker-ите и Judge
//      ▼
//            ┌─► Worker 1 ─┐   паралелно, QTimer таймаут на заявка; отказалите се пропускат
//            ├─► Worker 2 ─┤   paragraphs: ролите факти/примери/рискове → абзаци [P1..Pn]
//            └─► Worker 3 ─┘   whole: цели отговори [P1..P3] · direct: един модел, без Judge
//                      ▼
//            Judge (силен модел): евтини input токени → {"selected_ids":[...]} (< 50 output токена)
//                      ▼
//            сглобяване по ID-тата + одит на токените и цената спрямо директно генериране
//
// Цялата мрежова работа е асинхронна в нишката на обекта (QNetworkAccessManager).

#include "AppConfig.h"

#include <QDate>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QStringView>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// --------------------------------------------------------------- типове ----

enum class CallStatus { Pending, Ok, Timeout, HttpError, NetworkError, BadResponse, Empty, Skipped };
QString callStatusText(CallStatus status);

struct TokenUsage
{
    qint64 promptTokens = 0;
    qint64 completionTokens = 0;    // включва reasoning токените, ако доставчикът ги отчита
    qint64 reasoningTokens = 0;
    bool reported = false;          // true = от "usage" на API-то, false = евристична оценка
    // Реално таксуваната сума, ако доставчикът я връща: usage.cost (OpenRouter)
    // или cost.total (Concentrate); -1 = няма → токени × цена от конфигурацията.
    double providerCostUsd = -1.0;
};

// Източник от уеб търсенето — цитиран (url_citation) или посетен (web_search_call.action.sources);
// само http(s).
struct WebSource
{
    QString url;
    QString title;
};

// Резултат от парсването на отговор на /chat/completions или /responses.
struct ChatReply
{
    bool ok = false;
    QString error;
    QString content;
    QString finishReason;  // при /responses: "length", ако е спрян от max_output_tokens
    QString servedModel;  // "model" от отговора (при Concentrate: "хост/модел", обслужил заявката)
    QList<WebSource> citations;  // цитираните в текста (url_citation); без повторения
    QList<WebSource> consulted;  // посетените при търсенето (/responses: web_search_call.action)
    // Колко търсения е направил моделът според отговора (/responses: web_search_call + tool_usage);
    // -1 = отговорът не казва (Chat Completions).
    int searchCount = -1;
    TokenUsage usage;
};

// Един предишен въпрос от разговора и сглобеният отговор (без източниците).
struct ConversationTurn
{
    QString question;
    QString answer;  // празен: Judge не е намерил надежден отговор
};

// Стъпката „Търсене“: преди worker-ите един модел търси веднъж в интернет и връща кратък списък с
// факти и източници; него получават и трите worker-а, и Judge.
struct SearchResult
{
    QString model;
    CallStatus status = CallStatus::Skipped;  // Skipped: търсенето не е поискано
    int httpStatus = 0;
    QString error;
    QString content;           // фактите, както ги е върнал моделът (с връзките)
    bool retried = false;      // повторен опит с по-малко параметри след HTTP 400
    int searchCount = -1;      // търсения според доставчика; -1 = не се отчита (Chat Completions)
    // Реално е търсено (и се таксува). Когато доставчикът не отчита броя (-1), се приема, че е търсено:
    // OpenRouter web плъгинът търси при всяка заявка.
    bool searched = false;
    bool used = false;         // фактите са подадени на worker-ите и Judge
    QList<WebSource> sources;    // за показване: цитираните (иначе посетените), изчистени
    QList<WebSource> consulted;  // всички посетени при търсенето — за „Под капака“
    TokenUsage usage;
    qint64 latencyMs = 0;
};

// „🌐 Търсене“ в UI: Авто — решават правилата и рутерът; Винаги / Никога — ръчно.
enum class SearchMode { Auto, Always, Never };

struct RunOptions
{
    SearchMode search = SearchMode::Auto;
    QString category;  // празно = решава рутерът; иначе ключ от AppConfig::categoryKeys()
    // „🧠 Мислене“: празно = по вида и трудността (профила); иначе ниво от AppConfig::reasoningLevels()
    // за worker-ите (сведено до поддържаното от всеки модел). Judge и рутерът не се променят.
    QString effort;
    // „📏 Отговор: Подробен“: по-голям лимит и таймаут, указание „подробно“; „абзаци“ стават „цели отговори“.
    bool detailed = false;
};

// Кой е избрал категорията: рутерът е изключен (Default), локално правило (поздрав), рутерът,
// потребителят (Manual) или резерва — рутерът не отговори (Fallback).
enum class RouteSource { Default, Rule, Router, Manual, Fallback };
QString routeSourceText(RouteSource source);

// Стъпката „Маршрут“: категория → профил (режим, worker-и, лимити, усилие) и решение за търсенето.
struct RouteDecision
{
    QString category = QStringLiteral("facts");
    QString categoryTitle;
    int difficulty = 2;                           // 1 лесно · 2 средно · 3 трудно
    QString mode = QStringLiteral("paragraphs");  // direct | paragraphs | whole (от профила)
    QString effort;                               // поисканото усилие; "" = по extra_params на модела
    bool effortManual = false;                    // effort е избрано ръчно („🧠 Мислене“), не по профила
    bool detailed = false;                        // „📏 Подробен“: по-дълъг отговор
    bool detailedFromParagraphs = false;          // профилът е „абзаци“, а при „Подробен“ — „цели отговори“
    RouteSource source = RouteSource::Default;
    QString reason;                               // напр. „поздрав“, „рутерът не отговори: таймаут“
    bool timeSensitive = false;                   // думи за време или скорошна година във въпроса
    QString timeMarker;                           // думата или годината, напр. „днес“, „2028“
    bool routerSearch = false;                    // мнението на рутера за търсенето
    bool search = false;                          // окончателно: ще се търси ли
    QString searchReason;                         // защо (за лога и чипа)
    QList<int> workers;                           // индексите на worker-ите, които отговарят
    // Заявката към рутера; status Skipped = не е викан (правило, ръчно, изключен).
    QString model;
    CallStatus status = CallStatus::Skipped;
    int httpStatus = 0;
    QString error;
    QString raw;                                  // суровият отговор на рутера
    bool retried = false;
    TokenUsage usage;
    qint64 latencyMs = 0;
};

struct WorkerResult
{
    int index = -1;
    QString role;       // facts | examples | risks
    QString roleTitle;
    QString model;
    CallStatus status = CallStatus::Pending;
    int httpStatus = 0;
    QString error;
    QString content;
    QString finishReason;
    bool truncated = false;  // finish_reason == "length"
    bool retried = false;    // повторен опит с по-малко параметри след HTTP 400
    bool grounded = false;   // получил е фактите от търсенето
    QString effort;          // нивото на „мислене“ в заявката, на която е отговорил ("" = без такова поле)
    TokenUsage usage;
    qint64 latencyMs = 0;
};

struct Paragraph
{
    QString id;  // "P1", "P2", ...
    int workerIndex = -1;
    QString role;
    QString roleTitle;
    QString model;
    QString text;
    qint64 tokens = 0;            // изходни токени на worker-а, отнесени към абзаца
    bool tokensEstimated = false;
    bool webGrounded = false;     // worker-ът е писал с фактите от търсенето
    bool whole = false;           // цял отговор на worker-а (режими whole и direct), не абзац
    bool truncated = false;       // цял отговор, прекъснат от max_tokens
    bool selected = false;
    int position = -1;            // 0-базирана позиция в крайния отговор
};

// Rejected: Judge е върнал {"selected_ids": []} — нито един абзац не е надежден.
// Decisions: Judge е Decision модел (Decisions API) — изборът е по вероятностите му.
enum class SelectionMethod { None, Json, Regex, Fallback, SingleCandidate, Rejected, Decisions };
QString selectionMethodText(SelectionMethod method);

struct JudgeParseResult
{
    QStringList ids;         // валидни ID-та, без дубликати, в реда на Judge
    QStringList unknownIds;  // върнати от модела, но несъществуващи
    SelectionMethod method = SelectionMethod::None;
};

struct JudgeOutcome
{
    QString model;
    CallStatus status = CallStatus::Pending;
    int httpStatus = 0;
    QString error;
    QString rawContent;
    QString requestPreview;  // user съобщението, изпратено към Judge
    JudgeParseResult parse;
    QStringList finalOrder;  // реално използваният ред (след евентуален fallback)
    SelectionMethod method = SelectionMethod::None;
    bool retried = false;
    QString effort;          // нивото на „мислене“ в изпратената заявка ("" = без такова поле)
    TokenUsage usage;
    qint64 latencyMs = 0;
};

struct CostLine
{
    QString label;  // "W1 · Факти и структура", "Judge"
    QString model;
    qint64 inputTokens = 0;
    qint64 outputTokens = 0;
    double costUsd = 0.0;
    bool estimated = false;       // токените са оценка (няма usage)
    bool providerBilled = false;  // цената е отчетена от доставчика (usage.cost / cost.total)
    bool aborted = false;         // прекъсната заявка → цената е неизвестна
};

struct CostReport
{
    QList<CostLine> lines;
    qint64 totalInputTokens = 0;
    qint64 totalOutputTokens = 0;
    double orchestrationUsd = 0.0;

    QString baselineModel;         // силният модел, ако би генерирал същия текст директно
    qint64 baselineInputTokens = 0;
    qint64 baselineOutputTokens = 0;
    double baselineUsd = 0.0;      // включва webSearchUsd
    QString baselineMethod;        // как са получени токените на базовата линия
    double webSearchUsd = 0.0;     // търсенето, добавено към базовата линия (и тя би търсила)

    double savingsUsd = 0.0;
    double savingsPercent = 0.0;
    bool comparable = true;        // false: няма отговор (Judge отхвърли всичко) → няма с какво да се сравни
    bool anyEstimated = false;
    int abortedCalls = 0;
};

struct OrchestrationResult
{
    int runId = 0;
    QString question;
    int historyTurns = 0;          // колко предишни въпроса и отговора са изпратени като контекст
    RouteDecision route;           // категория, режим, трудност, решение за търсенето
    bool webSearch = false;        // решено е да се търси и доставчикът го поддържа
    bool searched = false;         // търсено е и фактите са подадени на worker-ите и Judge
    SearchResult search;
    QList<WorkerResult> workers;
    QList<Paragraph> paragraphs;
    JudgeOutcome judge;
    QString finalAnswer;           // Markdown; празен, ако Judge е отхвърлил всичко
    QList<WebSource> sources;      // източниците на фактите от търсенето (ако има отговор)
    CostReport cost;
    qint64 totalLatencyMs = 0;
};

Q_DECLARE_METATYPE(RouteDecision)
Q_DECLARE_METATYPE(SearchResult)
Q_DECLARE_METATYPE(WorkerResult)
Q_DECLARE_METATYPE(JudgeOutcome)
Q_DECLARE_METATYPE(OrchestrationResult)

// --------------------------------------------------------------- двигател ----

class OrchestratorEngine : public QObject
{
    Q_OBJECT

public:
    explicit OrchestratorEngine(QObject *parent = nullptr);
    ~OrchestratorEngine() override;

    void setConfig(const AppConfig &config);  // важи от следващото start()
    const AppConfig &config() const { return m_config; }
    void setApiKey(const QString &apiKey);
    bool hasApiKey() const { return !m_apiKey.isEmpty(); }
    // „🧑 Профили → Имена…“ — за служебната бележка към worker-ите (buildSystemNote); важи от следващото
    // start(). Празно = не се споменава. userName е празно, освен ако потребителят е разрешил името му да
    // се праща („ИИ да знае и моето име“).
    void setNames(const QString &assistantName, const QString &userName);
    bool isBusy() const { return m_run.stage != Stage::Idle; }

    // ---- Чисти (статични) функции — без мрежа, покрити с тестове ----------

    // Парсва OpenAI-съвместим отговор (вкл. content като масив от части и "error" при HTTP 200).
    static ChatReply parseChatCompletion(const QByteArray &body);
    // Парсва отговор на Responses API (Concentrate /responses): текстът от output[] "message"
    // (при phase — само final_answer), източниците от web_search_call и url_citation, броя търсения
    // от web_search_call и tool_usage / usage.tool_calls, токените и cost.total.
    static ChatReply parseResponses(const QByteArray &body);
    // extra_params са във формата на Chat Completions; за Responses API: reasoning_effort →
    // reasoning.effort, verbosity → text.verbosity, max(_completion)_tokens → max_output_tokens,
    // а полетата само за Chat Completions (web_search_options, response_format, stop, ...) отпадат.
    static QJsonObject toResponsesParams(QJsonObject chatParams);
    // Тяло за /responses: системният промпт дословно в instructions, user съобщението в input,
    // после extra_params (на доставчика, на модела) и параметрите на търсенето.
    static QJsonObject buildResponsesBody(const ModelSpec &model, QStringView systemPrompt,
                                          const QString &userContent, int maxTokens, double temperature,
                                          const QJsonObject &providerExtraParams,
                                          const QJsonObject &searchParams);
    // Извлича човешко съобщение от тяло като {"error":{"message":...}}.
    static QString extractApiError(const QByteArray &body);
    // Нивото на „мислене“ в тялото на заявка: reasoning.effort (OpenRouter, Responses API) или
    // reasoning_effort (Concentrate, OpenAI); {"reasoning": {"enabled": false}} = "none"; "" = няма.
    static QString sentEffort(const QJsonObject &body);
    // От кои worker-и е крайният отговор: индексите на избраните абзаци в реда на отговора, без
    // повторения (един при whole и direct). Празно, ако Judge е отхвърлил всичко.
    static QList<int> answerWorkers(const OrchestrationResult &result);

    // Разделя текста на самостоятелни абзаци: празни редове (резервно — единични),
    // маха номерация/булети в началото, хоризонтални линии, заглавия и „въвеждащи“ редове.
    static QStringList splitIntoParagraphs(const QString &text, int minChars, bool dropIncompleteTail);

    // Устойчиво парсване на отговора на Judge: чист JSON, ```json огради, текст около
    // JSON-а; при неуспех — regex резерва (напр. при отрязан JSON). Валидира ID-тата.
    static JudgeParseResult parseJudgeSelection(const QString &raw, const QStringList &validIds);

    // Judge като Decision модел (POST {base_url}/decisions, напр. google/gemini-decision-2).
    // Моделът не пише текст: получава "state" (датата, разговора, въпроса, фактите и кандидатите) и
    // въпроси, а връща вероятности. При абзаци — по един "noul" въпрос за всеки абзац („да остане
    // ли“), при цели отговори — един "choice" въпрос с ключовете P1…Pn.
    static QString buildDecisionsJudgeState(const QString &question, const QList<Paragraph> &paragraphs,
                                            const QDate &today, const QString &findings, const QString &history,
                                            bool whole);
    static QJsonObject buildDecisionsJudgeQuestions(const QList<Paragraph> &paragraphs, bool whole,
                                                    bool hasFindings, bool detailed);
    // {"model", "state", "questions"} + extra_params на модела.
    static QJsonObject buildDecisionsJudgeBody(const ModelSpec &model, const QString &state,
                                               const QJsonObject &questions);
    // Отговорът на Decisions API → ChatReply: content е компактният JSON на "answers" (за „Под капака“),
    // usage — input_tokens / output_tokens / cost.
    static ChatReply parseDecisions(const QByteArray &body);
    // "answers" → избраните ID-та. Абзаци: всички с вероятност ≥ threshold, в естествения ред
    // (факти → примери → рискове); никой над прага = празен избор (method Decisions → „няма надежден
    // отговор“). Цели отговори: печелившият ключ на "choice". Без нито един използваем отговор
    // (отказ, липсващ ключ, грешен тип) — method None → резервният ред.
    static JudgeParseResult parseDecisionSelection(const QString &answersJson, const QStringList &validIds,
                                                   bool whole, double threshold);

    // „6 декември 2026 г.“
    static QString formatDate(const QDate &date);

    // Колко от разговора виждат моделите: последните kHistoryTurns въпроса и отговора, всеки
    // отговор съкратен до kHistoryAnswerChars символа.
    static constexpr int kHistoryTurns = 3;
    static constexpr int kHistoryAnswerChars = 1500;
    static constexpr int kMaxDisplaySources = 8;
    // „Разговорът досега“ за user съобщенията; празен низ без история.
    static QString historyBlock(const QList<ConversationTurn> &history);
    // User съобщението на стъпката „Търсене“ (без системен промпт): датата, разговорът и задачата —
    // само факти с дати и markdown връзки, без отговор на въпроса, без фен уикита, форуми и прогнози.
    static QString buildSearchUserMessage(const QString &question, const QDate &today, const QString &history);
    // „Служебна бележка“: кои модели сглобяват отговора — за въпроси от типа „кой модел си“. С имена
    // (RunOptions) — и как се казва асистентът и, ако е разрешено, потребителят; без тях е както преди.
    static QString buildSystemNote(const QStringList &workerModels, const QString &judgeModel,
                                   const QString &assistantName = {}, const QString &userName = {});
    // User съобщението към worker: датата, служебната бележка, разговорът, фактите от търсенето
    // (ако има) и разрешение за „нямам надеждни данни“ вместо догадки. Системните промптове остават
    // дословни.
    static QString buildWorkerUserMessage(const QString &question, const QDate &today, const QString &findings,
                                          const QString &history, const QString &systemNote);
    // Разговорът, въпросът, фактите от търсенето, абзаците и правила за надеждност: без неверни,
    // противоречиви и непроверими твърдения (и без противоречащи на фактите); празен списък, ако нищо
    // не е надеждно.
    static QString buildJudgeUserMessage(const QString &question, const QList<Paragraph> &paragraphs,
                                         const QDate &today, const QString &findings, const QString &history);
    static QJsonObject buildJudgeResponseFormat(const QString &mode, const QStringList &ids);

    // ---- Маршрут ----
    // Стъпка 0 — локални правила (без заявка): кратък поздрав, благодарност, сбогуване или „как си“ →
    // разговор; думи за време („днес“, „сега“, „в момента“, „последните“, …) или година от миналата
    // нататък (до 5 години напред) → timeSensitive.
    struct LocalRoute
    {
        bool chat = false;
        QString chatReason;      // „поздрав“, „благодарност“, „сбогуване“, „кратък разговор“
        bool timeSensitive = false;
        QString timeMarker;      // намерената дума или година
    };
    static LocalRoute localRoute(const QString &question, const QDate &today);
    // User съобщението към рутера (без системен промпт): категориите, кога е нужно търсене, скалата
    // на трудността, предишният ход (отговорът съкратен до 300 символа) и въпросът.
    static QString buildRouterUserMessage(const QString &question, const QDate &today,
                                          const ConversationTurn &previous = {});
    // json_schema: enum за категорията и трудността; json_object; none → {}.
    static QJsonObject buildRouterResponseFormat(const QString &mode);
    struct ParsedRoute
    {
        bool ok = false;
        QString category;
        bool search = false;
        int difficulty = 2;
        QString error;
    };
    // Отговорът на рутера: чист JSON, ```json огради или текст около JSON-а. Категорията и search са
    // задължителни; липсваща трудност = 2, извън 1..3 се ограничава.
    static ParsedRoute parseRoute(const QString &raw);
    // Поисканото усилие → поддържаното от модела (none < minimal < low < medium < high < xhigh < max).
    // "" = без параметър (остават extra_params на модела). Непознат модел → поисканото; без „мислене“
    // → ""; поддържаното ниво → то; иначе най-високото поддържано под поисканото, а ако няма такова —
    // най-ниското поддържано (само при задължително „мислене“; иначе "").
    static QString pickEffort(const QString &wanted, const QStringList &supported, bool known, bool mandatory);
    // extra_params на модела с новото усилие: OpenRouter — {"reasoning": {"effort": …}} (без
    // enabled/max_tokens), другите — {"reasoning_effort": …}.
    static QJsonObject effortParams(const QJsonObject &modelExtraParams, const QString &effort,
                                    AppConfig::ProviderKind kind);
    // Режим direct (разговор): кратък естествен отговор без ролеви промпт; detailed („📏 Подробен“) —
    // подробен, с обяснение и примери.
    static QString buildChatUserMessage(const QString &question, const QDate &today, const QString &history,
                                        const QString &systemNote, bool detailed = false);
    // Режим whole: пълен самостоятелен отговор без увод; указания според категорията (кодът в един
    // завършен блок, решението стъпка по стъпка, цели стъпки и таблици, само исканият текст) и
    // лимитът на дължина, за да не се прекъсне отговорът. detailed — изчерпателно, с примери, вместо стегнато.
    static QString buildWholeAnswerUserMessage(const QString &question, const QString &category, const QDate &today,
                                               const QString &findings, const QString &history,
                                               const QString &systemNote, int maxTokens, bool detailed = false);
    // Judge в режим whole: кандидатите са цели отговори [P1..Pn]; избира точно един. detailed — при
    // еднаква вярност да предпочете по-изчерпателния.
    static QString buildJudgeWholeUserMessage(const QString &question, const QList<Paragraph> &candidates,
                                              const QDate &today, const QString &findings, const QString &history,
                                              bool detailed = false);
    // Време за „мисленето“ над таймаута на профила, за нивото, изпратено на модела: minimal +3 s, low +10 s,
    // medium +20 s, high +40 s, xhigh/max +80 s; none или "" → 0 (моделът не мисли).
    static int reasoningTimeAllowanceMs(const QString &effort);
    // „📏 Подробен отговор“: лимитът на изхода и таймаутът спрямо обичайните. fromParagraphs — профилът е
    // „абзаци“ и отговорът става „цели отговори“ (поне kDetailedMaxTokens и kDetailedTimeoutMs); direct
    // (разговор) — ×4 токена и ×2 време; иначе (цели отговори) — ×2 и ×2.
    static int detailedMaxTokens(int maxTokens, bool fromParagraphs, bool direct);
    static int detailedTimeoutMs(int timeoutMs, bool fromParagraphs);
    static constexpr int kDetailedMaxTokens = 1500;
    static constexpr int kDetailedTimeoutMs = 25'000;
    static QString assembleAnswer(const QList<Paragraph> &paragraphs, const QStringList &orderedIds);
    // „**Уеб източници:**“ + номериран списък с markdown връзки; празен низ при липса на източници.
    static QString sourcesMarkdown(const QList<WebSource> &sources);
    // Markdown връзките [текст](http…) в текста — страниците, които моделът сам е посочил.
    static QList<WebSource> markdownLinks(const QString &text);
    // [текст](http…) → [текст]: фактите стигат до worker-ите и Judge без адресите (токени; източниците
    // се показват отделно).
    static QString withoutLinkTargets(const QString &text);
    // Източниците за показване: цитираните (само ако няма — посетените) без голи начални страници и
    // без повторения (www., „/“ накрая, #, utm_*); от посетените отпадат и социалните мрежи, форумите
    // и фен уикитата. Най-много max.
    static QList<WebSource> displaySources(const QList<WebSource> &cited, const QList<WebSource> &consulted,
                                           int max = kMaxDisplaySources);

    // Груба оценка (когато API не връща usage): ~4 символа/токен за ASCII, ~2.2 за кирилица.
    static qint64 estimateTokens(QStringView text);

    struct CostCall
    {
        QString label;
        ModelSpec model;
        TokenUsage usage;
        bool aborted = false;
        double extraUsd = 0.0;  // напр. уеб търсене — само ако доставчикът не е отчел цената
    };
    static CostReport computeCost(const QList<CostCall> &calls,
                                  const ModelSpec &baselineModel,
                                  qint64 baselineInputTokens,
                                  qint64 baselineOutputTokens,
                                  double baselineExtraUsd = 0.0);

    // Токени, които силният модел би изразходвал за директно генериране на същия текст.
    // Ако Judge е върнал usage, ползваме неговия реален коефициент токени/символ
    // (той вече е токенизирал същите абзаци като вход).
    struct BaselineTokens
    {
        qint64 input = 0;
        qint64 output = 0;
        QString method;
    };
    static BaselineTokens baselineTokens(const QString &question,
                                         const QString &finalAnswer,
                                         const TokenUsage &judgeUsage,
                                         qint64 judgeInputChars,
                                         qint64 selectedParagraphTokens);

public slots:
    // options: търсенето (Авто / Винаги / Никога) и ръчна категория (празно = решава рутерът).
    // history: предишните въпроси и отговори от разговора (моделите виждат последните kHistoryTurns).
    bool start(const QString &question, const RunOptions &options, const QList<ConversationTurn> &history = {});
    // webSearch true = „Винаги“, false = „Никога“; категорията решава рутерът.
    bool start(const QString &question, bool webSearch = false, const QList<ConversationTurn> &history = {});
    void cancel();

signals:
    void runStarted(int runId, const QString &question);
    void routeStarted(const QString &model);           // рутерът е викан (не и при правило или ръчно)
    void routeFinished(const RouteDecision &route);    // винаги, преди търсенето и worker-ите
    void searchStarted(const QString &model);
    void searchFinished(const SearchResult &result);
    void workerStarted(int index, const QString &model, bool grounded);  // grounded: с фактите от търсенето
    void workerFinished(const WorkerResult &result);
    void judgeStarted(const QString &model, int candidateCount);
    void judgeFinished(const JudgeOutcome &outcome);
    void finished(const OrchestrationResult &result);
    void failed(const QString &message);
    void cancelled();
    void logMessage(const QString &line);

private:
    enum class Stage { Idle, Route, Search, Workers, Judge };
    enum class Api { ChatCompletions, Responses, Decisions };

    // Един вариант на заявката. При HTTP 400 се праща следващият (с по-малко параметри).
    struct RequestAttempt
    {
        Api api = Api::ChatCompletions;
        QJsonObject body;
        bool webSearch = false;  // тялото съдържа уеб търсене
        QString note;            // какво е махнато спрямо предишния вариант (за лога)
    };

    struct ChatCallSpec
    {
        QList<RequestAttempt> attempts;  // първият е пълната заявка; последният — само задължителното
        int timeoutMs = 10'000;          // общ бюджет за всички опити
        QString label;                   // за лога

        void addAttempt(const RequestAttempt &attempt);  // пропуска вариант, еднакъв с предишния
    };

    struct ChatCallResult
    {
        CallStatus status = CallStatus::Pending;
        int httpStatus = 0;
        QString error;
        ChatReply reply;
        qint64 latencyMs = 0;
        bool retried = false;    // отговорил е повторен опит (не първият вариант)
        bool webSearch = false;  // вариантът, който е отговорил, е с уеб търсене
        QString effort;          // нивото на „мислене“ в тялото на варианта, който е отговорил
    };

    using ChatCallback = std::function<void(const ChatCallResult &)>;

    struct RunState
    {
        int id = 0;
        Stage stage = Stage::Idle;
        AppConfig config;  // моментна снимка за текущото изпълнение
        QString apiKey;
        QString question;
        QDate today;
        RunOptions options;
        QString assistantName;     // setNames() към момента на start()
        QString userName;
        RouteDecision route;
        QString routerInput;       // user съобщението към рутера (за оценка на токените)
        bool webSearch = false;
        int historyTurns = 0;
        QString history;           // historyBlock() на разговора — в съобщенията и в базовата линия
        ConversationTurn previous; // последният ход от разговора — за рутера
        SearchResult search;
        QString searchInput;       // user съобщението към търсенето (за оценка на токените)
        QString findings;          // фактите от търсенето без адресите; празно = без търсене
        QStringList workerInputs;  // user съобщенията към worker-ите (за оценка на токените)
        QElapsedTimer clock;
        QList<WorkerResult> workers;
        int pendingWorkers = 0;
        QList<Paragraph> paragraphs;
        JudgeOutcome judge;
        qint64 judgeInputChars = 0;
    };

    void sendChat(const ChatCallSpec &spec, int runId, ChatCallback callback,
                  int attempt = 0, QElapsedTimer clock = QElapsedTimer());
    ChatCallResult interpretReply(QNetworkReply *reply, qint64 elapsedMs, Api api) const;
    // model, messages, лимит на токените, stream — без temperature и extra_params. Празен системен
    // промпт = само user съобщение.
    QJsonObject buildMinimalBody(const ModelSpec &model, QStringView systemPrompt,
                                 const QString &userContent, int maxTokens) const;

    void startRoute();
    void onRouteDone(const ChatCallResult &result);
    void finishRoute(bool routerAnswered);
    void startSearch();
    void onSearchDone(const ChatCallResult &result);
    void startWorkers();
    void onWorkerDone(int index, const ChatCallResult &result);
    void buildParagraphs();
    void startJudge();
    void onJudgeDone(const ChatCallResult &result);
    void finishRun();
    void failRun(const QString &message);

    QNetworkAccessManager *m_nam = nullptr;
    AppConfig m_config;
    QString m_apiKey;
    QString m_assistantName;  // setNames()
    QString m_userName;
    RunState m_run;
    int m_runCounter = 0;
    QList<QNetworkReply *> m_inFlight;
};
