// Тестове: текстова обработка, парсване на Judge, ценови калкулатор, конфигурация,
// ModelChecker (вкл. file:// каталог) и пълния оркестрационен поток срещу локален mock сървър.

#include "AppConfig.h"
#include "MockLlmServer.h"
#include "ModelChecker.h"
#include "OrchestratorEngine.h"
#include "Prompts.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QNetworkProxyFactory>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {

ModelSpec spec(const QString &id, double inputPerM, double outputPerM)
{
    ModelSpec s;
    s.id = id;
    s.pricing = ModelPricing{inputPerM, outputPerM};
    return s;
}

// Синтетичен каталог във формата на OpenRouter /api/v1/models.
QByteArray syntheticCatalog()
{
    return R"({"data": [
      {"id": "cheap/tiny-3b-flash", "pricing": {"prompt": "0.00000001", "completion": "0.00000001"}, "context_length": 131072},
      {"id": "alpha/fast-flash", "pricing": {"prompt": "0.0000001", "completion": "0.0000002"}, "context_length": 128000,
       "architecture": {"input_modalities": ["text"], "output_modalities": ["text"]}, "supported_parameters": ["max_tokens", "temperature"]},
      {"id": "alpha/fast-flash-2", "pricing": {"prompt": "0.00000005", "completion": "0.0000001"}, "context_length": 128000, "created": 2},
      {"id": "beta/quick-flash", "pricing": {"prompt": "0.0000002", "completion": "0.0000004"}, "context_length": 64000,
       "reasoning": {"mandatory": false, "default_enabled": true, "supported_efforts": ["low", "none"]}},
      {"id": "gamma/zip-flash", "pricing": {"prompt": "0.0000001", "completion": "0.0000005"}, "context_length": 64000, "expiration_date": "2020-01-01"},
      {"id": "gamma/zap-flash", "pricing": {"prompt": "0.0000003", "completion": "0.0000006"}, "context_length": 64000},
      {"id": "delta/think-flash", "pricing": {"prompt": "0.00000001", "completion": "0.00000002"}, "context_length": 64000, "reasoning": {"mandatory": true}},
      {"id": "epsilon/free-flash:free", "pricing": {"prompt": "0", "completion": "0"}, "context_length": 64000},
      {"id": "~alpha/latest-flash", "pricing": {"prompt": "0.00000001", "completion": "0.00000001"}, "context_length": 64000, "alias_target": {"slug": "alpha/fast-flash"}},
      {"id": "zeta/img-flash", "pricing": {"prompt": "0.00000001", "completion": "0.00000001"}, "context_length": 64000,
       "architecture": {"input_modalities": ["text"], "output_modalities": ["image"]}},
      {"id": "eta/bulk-flash:batch", "pricing": {"prompt": "0.00000001", "completion": "0.00000001"}, "context_length": 64000},
      {"id": "theta/var-flash", "pricing": {"prompt": "-1", "completion": "-1"}, "context_length": 64000},
      {"id": "big/strong-pro", "pricing": {"prompt": "0.000003", "completion": "0.000015"}, "context_length": 200000},
      {"id": "big/strong-pro-2", "pricing": {"prompt": "0.000002", "completion": "0.00001"}, "context_length": 200000,
       "reasoning": {"mandatory": false, "default_enabled": true, "supported_efforts": ["none", "high"]}},
      {"id": "big/strong-mini", "pricing": {"prompt": "0.0000001", "completion": "0.0000004"}, "context_length": 200000},
      {"id": "other/strong-max", "pricing": {"prompt": "0.000001", "completion": "0.000002"}, "context_length": 200000}
    ], "links": {"next": null}})";
}

// Синтетичен каталог във формата на Concentrate /v1/models: цени и възможности по хост.
QByteArray syntheticConcentrateCatalog()
{
    return R"({"object": "list", "has_more": false, "data": [
      {"slug": "fast-flash", "id": "fast-flash", "author": {"slug": "alpha"}, "created": 1700000000,
       "capabilities": {"thinking": {"supported": true}},
       "providers": {
         "h1": {"provider_slug": "h1", "context_window": 128000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.1}, "units": 1000000}, "output": {"price": {"USD": 0.2}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}, "temperature": true,
                             "reasoning": {"effort": {"none": true, "low": true}}}},
         "h2": {"provider_slug": "h2", "context_window": 128000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.05}, "units": 1000000}, "output": {"price": {"USD": 0.1}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}, "temperature": true,
                             "reasoning": {"effort": {"none": false, "low": true}}}}}},
      {"slug": "quick-flash", "author": {"slug": "beta"},
       "capabilities": {"thinking": {"supported": false}},
       "providers": {
         "h1": {"context_window": 64000,
                "pricing": [{"condition": {"region": "us"}, "tokens": {"input": {"price": {"USD": 0.5}, "units": 1000000}, "output": {"price": {"USD": 0.5}, "units": 1000000}}},
                            {"tokens": {"input": {"price": {"USD": 0.2}, "units": 1000000}, "output": {"price": {"USD": 0.4}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}}},
         "h3": {"context_window": 64000, "deprecated_at": 1735689600000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.01}, "units": 1000000}, "output": {"price": {"USD": 0.01}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}}}}},
      {"slug": "zap-flash", "author": {"slug": "gamma"},
       "providers": {
         "h4": {"context_window": 64000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.0003}, "units": 1000}, "output": {"price": {"USD": 0.0006}, "units": 1000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}}}}},
      {"slug": "think-flash", "author": {"slug": "delta"},
       "capabilities": {"thinking": {"supported": true}},
       "providers": {
         "h1": {"context_window": 64000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.01}, "units": 1000000}, "output": {"price": {"USD": 0.02}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}, "reasoning": {"effort": {"low": true}}}}}},
      {"slug": "embed-only", "author": {"slug": "eps"},
       "providers": {
         "h1": {"context_window": 8000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.01}, "units": 1000000}, "output": {"price": {"USD": 0}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": false, "embeddings": true}, "input": {"text": true}}}}},
      {"slug": "old-flash", "author": {"slug": "zeta"},
       "providers": {
         "h1": {"context_window": 64000, "deprecated_at": 1577836800000,
                "pricing": [{"tokens": {"input": {"price": {"USD": 0.01}, "units": 1000000}, "output": {"price": {"USD": 0.01}, "units": 1000000}}}],
                "supports": {"endpoint": {"chat": true}, "input": {"text": true}}}}},
      {"slug": "strong-pro", "author": {"slug": "big"}, "capabilities": {"thinking": {"supported": true}},
       "providers": {
         "a": {"context_window": 200000,
               "pricing": [{"tokens": {"input": {"price": {"USD": 2}, "units": 1000000}, "output": {"price": {"USD": 10}, "units": 1000000}}}],
               "supports": {"endpoint": {"chat": true}, "input": {"text": true}, "temperature": false,
                            "reasoning": {"effort": {"none": true, "high": true}}}}}},
      {"slug": "strong-pro-2", "author": {"slug": "big"}, "capabilities": {"thinking": {"supported": true}},
       "providers": {
         "a": {"context_window": 200000,
               "pricing": [{"tokens": {"input": {"price": {"USD": 3}, "units": 1000000}, "output": {"price": {"USD": 15}, "units": 1000000}}}],
               "supports": {"endpoint": {"chat": true}, "input": {"text": true}, "reasoning": {"effort": {"none": true}}}}}}
    ], "first_id": "fast-flash", "last_id": "strong-pro-2"})";
}

// Отговор с полетата, които добавя Concentrate: цената в USD и хоста, обслужил заявката.
QByteArray concentrateCompletion(const QString &content, int promptTokens, int completionTokens,
                                 double costUsd, bool byok, const QString &servedModel)
{
    QJsonObject root = QJsonDocument::fromJson(MockLlmServer::chatCompletion(content, promptTokens, completionTokens)).object();
    root.insert(u"model"_s, servedModel);
    root.insert(u"cost"_s, QJsonObject{{u"total"_s, costUsd}, {u"byok"_s, byok}});
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

// Съдържанието на (последното) user съобщение в заявка към /chat/completions — и без системен промпт
// (заявката за търсене е само с user съобщение).
QString userMessage(const QJsonObject &request)
{
    const QJsonArray messages = request.value("messages"_L1).toArray();
    for (qsizetype i = messages.size() - 1; i >= 0; --i) {
        if (messages.at(i)["role"_L1].toString() == "user"_L1)
            return messages.at(i)["content"_L1].toString();
    }
    return {};
}

// Заявката към рутера (по задачата в user съобщението — и при повторен опит без response_format).
bool isRouterRequest(const QJsonObject &request)
{
    return userMessage(request).contains(u"Задача: определи вида на въпроса"_s);
}

QString systemMessage(const QJsonObject &request)
{
    const QJsonArray messages = request.value("messages"_L1).toArray();
    return !messages.isEmpty() && messages.first()["role"_L1].toString() == "system"_L1
               ? messages.first()["content"_L1].toString()
               : QString();
}

// Една заявка през двигателя: резултатът (или грешката) и маршрутът от routeFinished.
struct EngineRun
{
    bool done = false;
    QString failure;
    OrchestrationResult result;
    QList<RouteDecision> routes;
};

EngineRun runEngine(OrchestratorEngine &engine, const QString &question, const RunOptions &options,
                    const QList<ConversationTurn> &history = {})
{
    EngineRun run;
    QObject scope;  // връзките са само за тази заявка
    QObject::connect(&engine, &OrchestratorEngine::finished, &scope, [&run](const OrchestrationResult &r) {
        run.result = r;
        run.done = true;
    });
    QObject::connect(&engine, &OrchestratorEngine::failed, &scope, [&run](const QString &message) {
        run.failure = message;
        run.done = true;
    });
    QObject::connect(&engine, &OrchestratorEngine::routeFinished, &scope,
                     [&run](const RouteDecision &route) { run.routes << route; });
    engine.start(question, options, history);
    if (!QTest::qWaitFor([&run] { return run.done; }, 15'000))
        run.failure = u"двигателят не приключи за 15 s"_s;  // run.done остава false
    return run;
}

ModelCheckerSettings syntheticCheckerSettings()
{
    ModelCheckerSettings s;
    s.allowFreeModels = false;
    s.expiryMarginDays = 30;
    s.worker.minContext = 32'000;
    s.worker.maxOutputPricePerM = 1.0;
    s.worker.minParamsB = 20;
    s.worker.typicalInputTokens = 250;
    s.worker.typicalOutputTokens = 450;
    s.worker.allow = {u"*-flash*"_s};
    s.worker.deny = {u"*img*"_s};
    s.judge.minContext = 64'000;
    s.judge.typicalInputTokens = 1'500;
    s.judge.typicalOutputTokens = 60;
    s.judge.allow = {u"big/strong-*"_s, u"other/*"_s};
    s.judge.deny = {u"*mini*"_s};
    return s;
}

} // namespace

class TestMoa : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void splitParagraphs_blankLines();
    void splitParagraphs_singleNewlineFallback();
    void splitParagraphs_filtersNoise();
    void splitParagraphs_dropsIncompleteTail();
    void splitParagraphs_keepsCodeBlocks();

    void route_localRules();
    void route_routerMessageAndParse();
    void route_pickEffortAndParams();
    void route_wholeAndChatMessages();

    void judgeParse_data();
    void judgeParse();
    void judgeResponseFormat();
    void judgeUserMessage_containsIdsAndTags();
    void workerUserMessage_dateAndHonesty();
    void searchUserMessage_andHistory();
    void sources_linksAndDisplayFilter();

    void parseChatCompletion_variants();
    void parseChatCompletion_citations();
    void parseResponses_textSourcesAndSearches();
    void parseResponses_edgeCases();
    void responsesBody_translatesChatParams();
    void sourcesMarkdown_escapesAndNumbers();

    void cost_savingsAndBilledCost();
    void cost_webSearchExtras();
    void baseline_usesJudgeTokenRatio();
    void estimateTokens_reasonable();

    void config_defaultResourceIsValid();
    void config_roundTripKeepsUnknownFields();
    void config_googleExampleIsValid();
    void config_concentrateExampleIsValid();
    void config_providerPresets();
    void config_webSearchSettings();
    void config_concentrateSearchMigration();
    void config_judgeOptions();
    void config_routerAndCategories();

    void checker_globAndParams();
    void checker_recommendFromCatalog();
    void checker_priceRefreshForOtherProvider();
    void checker_endToEndFromFile();
    void checker_pinnedJudgeKeepsChoice();
    void checker_parsesConcentrateCatalog();
    void checker_concentrateDatedPrices();
    void checker_concentrateEndToEnd();
    void checker_liveCatalog_data();
    void checker_liveCatalog();  // само при MOA_LIVE_CHECK=1 (мрежа)

    void engine_happyPathWithFailures();
    void engine_judgeFailureFallsBack();
    void engine_retryWithoutOptionalParamsOn400();
    void engine_concentrateRequestShape();
    void engine_webSearchOpenRouter();
    void engine_webSearchConcentrateResponses();
    void engine_webSearchConcentrateNotPerformed();
    void engine_webSearchConcentrateFallbacks();
    void engine_conversationHistory();
    void engine_judgeRejectsAll();
    void engine_reasoningJudgeOption();
    void decisionSelection();
    void config_decisionJudgeMigration();
    void engine_decisionJudgeParagraphs();
    void engine_decisionJudgeWhole();
    void engine_allWorkersFail();
    void engine_cancel();

    void engine_greetingIsDirect();
    void engine_routerPicksWholeCode();
    void engine_routerSearchDecision();
    void engine_routerFailureFallsBack();
    void engine_routerJudgeRoleAndManualCategory();
    void engine_effortFallbackAndWholeJudgeFallback();
    void engine_manualEffort();
    void engine_thinkingTimeAllowance();
    void engine_detailedAnswers();
    void engine_namesInSystemNote();

private:
    static AppConfig mockConfig(const QString &baseUrl);
};

void TestMoa::initTestCase()
{
    QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);  // localhost без proxy
}

// ------------------------------------------------------------ текст ----

void TestMoa::splitParagraphs_blankLines()
{
    const QString text = u"Първи абзац с достатъчно дълъг текст за теста.\r\n\r\n"
                         u"Втори абзац, също достатъчно дълъг.\n \n\n"
                         u"  Трети абзац с още малко текст тук.  "_s;
    const QStringList parts = OrchestratorEngine::splitIntoParagraphs(text, 20, false);
    QCOMPARE(parts.size(), 3);
    QCOMPARE(parts.at(0), u"Първи абзац с достатъчно дълъг текст за теста."_s);
    QCOMPARE(parts.at(2), u"Трети абзац с още малко текст тук."_s);
}

void TestMoa::splitParagraphs_singleNewlineFallback()
{
    const QString text = u"Рискове:\n- Първият риск е изтичане на памет при дълги сесии.\n"
                         u"- Вторият риск е гонка между нишките при запис."_s;
    const QStringList parts = OrchestratorEngine::splitIntoParagraphs(text, 20, false);
    QCOMPARE(parts, QStringList({u"Първият риск е изтичане на памет при дълги сесии."_s,
                                 u"Вторият риск е гонка между нишките при запис."_s}));
}

void TestMoa::splitParagraphs_filtersNoise()
{
    const QString text = u"## Заглавие на секцията\n\n"
                         u"1. Номериран абзац с достатъчно дълъг текст.\n\n"
                         u"---\n\n"
                         u"Кратко.\n\n"
                         u"Ето някои примери:\n\n"
                         u"2) Втори номериран абзац с достатъчно текст."_s;
    const QStringList parts = OrchestratorEngine::splitIntoParagraphs(text, 20, false);
    QCOMPARE(parts, QStringList({u"Номериран абзац с достатъчно дълъг текст."_s,
                                 u"Втори номериран абзац с достатъчно текст."_s}));
}

void TestMoa::splitParagraphs_dropsIncompleteTail()
{
    const QString text = u"Пълен абзац, който завършва с точка.\n\nНедовършен абзац, който е отрязан по сред"_s;
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(text, 20, true).size(), 1);
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(text, 20, false).size(), 2);
    // Завършен последен абзац (и с markdown удебеляване) не се изрязва.
    const QString complete = u"Пълен абзац, който завършва с точка.\n\n**Втори пълен абзац с удебеляване.**"_s;
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(complete, 20, true).size(), 2);
}

// ------------------------------------------------------------ Judge ----

void TestMoa::judgeParse_data()
{
    QTest::addColumn<QString>("raw");
    QTest::addColumn<QStringList>("expected");
    QTest::addColumn<int>("method");
    QTest::addColumn<QStringList>("unknown");

    const int json = int(SelectionMethod::Json);
    QTest::newRow("clean") << u"{\"selected_ids\": [\"P3\", \"P1\"]}"_s
                           << QStringList{u"P3"_s, u"P1"_s} << json << QStringList{};
    QTest::newRow("fenced") << u"```json\n{\"selected_ids\": [\"P2\"]}\n```"_s
                            << QStringList{u"P2"_s} << json << QStringList{};
    QTest::newRow("text-around") << u"Ето избора: {\"selected_ids\": [\"P1\",\"P4\"]} Надявам се да помогне."_s
                                 << QStringList{u"P1"_s, u"P4"_s} << json << QStringList{};
    QTest::newRow("normalize") << u"{\"selected_ids\": [\"p2\", \"[P3]\", 1, \"P02\"]}"_s
                               << QStringList{u"P2"_s, u"P3"_s, u"P1"_s} << json << QStringList{};
    QTest::newRow("dupes-unknown") << u"{\"selected_ids\": [\"P1\", \"P1\", \"P9\"]}"_s
                                   << QStringList{u"P1"_s} << json << QStringList{u"P9"_s};
    QTest::newRow("array-only") << u"[\"P2\", \"P1\"]"_s
                                << QStringList{u"P2"_s, u"P1"_s} << json << QStringList{};
    QTest::newRow("other-key") << u"{\"ids\": [\"P4\"]}"_s
                               << QStringList{u"P4"_s} << json << QStringList{};
    QTest::newRow("empty-list") << u"{\"selected_ids\": []}"_s
                                << QStringList{} << json << QStringList{};
    QTest::newRow("truncated→regex") << u"{\"selected_ids\": [\"P3\", \"P1\", \"P"_s
                                     << QStringList{u"P3"_s, u"P1"_s} << int(SelectionMethod::Regex) << QStringList{};
    QTest::newRow("garbage") << u"Не мога да реша."_s
                             << QStringList{} << int(SelectionMethod::None) << QStringList{};
}

void TestMoa::judgeParse()
{
    QFETCH(QString, raw);
    QFETCH(QStringList, expected);
    QFETCH(int, method);
    QFETCH(QStringList, unknown);

    const QStringList valid{u"P1"_s, u"P2"_s, u"P3"_s, u"P4"_s};
    const JudgeParseResult r = OrchestratorEngine::parseJudgeSelection(raw, valid);
    QCOMPARE(r.ids, expected);
    QCOMPARE(int(r.method), method);
    QCOMPARE(r.unknownIds, unknown);
}

void TestMoa::judgeResponseFormat()
{
    const QJsonObject schema = OrchestratorEngine::buildJudgeResponseFormat(u"json_schema"_s, {u"P1"_s, u"P2"_s});
    QCOMPARE(schema.value("type"_L1).toString(), u"json_schema"_s);
    const QJsonArray idEnum = schema["json_schema"_L1]["schema"_L1]["properties"_L1]["selected_ids"_L1]["items"_L1]["enum"_L1].toArray();
    QCOMPARE(idEnum.size(), 2);
    QCOMPARE(OrchestratorEngine::buildJudgeResponseFormat(u"json_object"_s, {}).value("type"_L1).toString(), u"json_object"_s);
    QVERIFY(OrchestratorEngine::buildJudgeResponseFormat(u"none"_s, {}).isEmpty());
}

void TestMoa::judgeUserMessage_containsIdsAndTags()
{
    Paragraph a;
    a.id = u"P1"_s;
    a.role = u"facts"_s;
    a.text = u"Факт със 100% сигурност и %1 символ."_s;  // % в текста не бива да чупи arg()
    Paragraph b;
    b.id = u"P2"_s;
    b.role = u"risks"_s;
    b.text = u"Риск при натоварване."_s;
    const QDate today(2026, 12, 6);
    const QString msg = OrchestratorEngine::buildJudgeUserMessage(u"Въпрос?"_s, {a, b}, today, {}, {});
    QVERIFY(msg.contains(u"[P1] (факти) Факт със 100% сигурност и %1 символ."_s));
    QVERIFY(msg.contains(u"[P2] (рискове) Риск при натоварване."_s));
    QVERIFY2(msg.startsWith(u"Днешна дата: 6 декември 2026 г.\n\nВъпрос на потребителя:\nВъпрос?"_s), qPrintable(msg));
    // Правила за надеждност: неверното, противоречивото и непроверимото отпада, а може да отпадне и всичко.
    QVERIFY(msg.contains(u"Правила за надеждност"_s));
    QVERIFY(msg.contains(u"Не избирай абзаци, които си противоречат"_s));
    QVERIFY(msg.contains(u"само от една роля"_s));  // „кой модел си“ → един отговор, не три
    QVERIFY(msg.contains(u"{\"selected_ids\": []}"_s));
    QVERIFY(msg.endsWith(u"Върни само JSON обекта {\"selected_ids\": [...]}."_s));
    // Без търсене честното „няма данни“ е за предпочитане пред догадка.
    QVERIFY(msg.contains(u"честно казва, че няма надеждни данни"_s));
    QVERIFY(!msg.contains(u"Факти от търсене"_s));

    // С фактите от търсенето: Judge ги вижда и изхвърля противоречащите им абзаци и „няма данни“.
    const QString findings = u"- Жребият беше на 6 декември 2026 г. [UEFA]"_s;
    const QString history = OrchestratorEngine::historyBlock({{u"Кога е жребият?"_s, u"На 6 декември."_s}});
    const QString grounded = OrchestratorEngine::buildJudgeUserMessage(u"А групата?"_s, {a, b}, today, findings, history);
    QVERIFY(grounded.contains(u"[P1] (факти) Факт със 100% сигурност и %1 символ."_s));  // без етикет „уеб“
    QVERIFY(grounded.contains(u"Факти от търсене в интернет, направено днес за този въпрос:\n"_s + findings));
    QVERIFY(grounded.contains(u"изключи абзаците, които им противоречат"_s));
    QVERIFY(grounded.contains(u"изключи абзаците, според които няма данни"_s));
    QVERIFY(!grounded.contains(u"честно казва, че няма надеждни данни"_s));
    QVERIFY(grounded.contains(u"Потребител: Кога е жребият?\nАсистент: На 6 декември."_s));
    QVERIFY(grounded.contains(u"Нов въпрос на потребителя (продължение на разговора):\nА групата?"_s));
    QVERIFY(grounded.indexOf(u"Разговорът досега"_s) < grounded.indexOf(u"А групата?"_s));
}

void TestMoa::workerUserMessage_dateAndHonesty()
{
    const QDate today(2026, 12, 6);
    QCOMPARE(OrchestratorEngine::formatDate(today), u"6 декември 2026 г."_s);

    const QString note = OrchestratorEngine::buildSystemNote({u"a/w1"_s, u"b/w2"_s, u"c/w3"_s}, u"d/judge"_s);
    QVERIFY2(note.contains(u"a/w1, b/w2, c/w3"_s) && note.contains(u"d/judge"_s), qPrintable(note));
    QVERIFY(note.contains(u"кой модел е"_s));

    const QString plain = OrchestratorEngine::buildWorkerUserMessage(u"  Кой спечели жребия?  "_s, today, {}, {}, note);
    QVERIFY2(plain.startsWith(u"Днешна дата: 6 декември 2026 г.\nСлужебна бележка:"_s), qPrintable(plain));
    QVERIFY(plain.contains(u"нямаш надеждни данни"_s));
    QVERIFY(!plain.contains(u"търсене в интернет"_s));
    QVERIFY(!plain.contains(u"Разговорът досега"_s));
    QVERIFY(plain.endsWith(u"\n\nВъпрос:\nКой спечели жребия?"_s));

    // С фактите от търсенето и разговора: фактите имат предимство, „нямаш данни“ — само за липсващото.
    const QString findings = u"- Жребият беше на 6 декември 2026 г. [UEFA]"_s;
    const QString history = OrchestratorEngine::historyBlock({{u"Кога е жребият?"_s, u"На 6 декември."_s}});
    const QString grounded = OrchestratorEngine::buildWorkerUserMessage(u"Коя е групата?"_s, today, findings, history, note);
    QVERIFY(grounded.contains(u"Факти от търсене в интернет, направено днес за този въпрос:\n"_s + findings));
    QVERIFY(grounded.contains(u"при противоречие са верни те"_s));
    QVERIFY(grounded.contains(u"нямаш надеждни"_s));
    QVERIFY(grounded.contains(u"Потребител: Кога е жребият?"_s));
    QVERIFY(grounded.endsWith(u"\n\nНов въпрос (продължение на разговора):\nКоя е групата?"_s));
    // Редът: дата и бележка → разговор → факти → въпрос.
    QVERIFY(grounded.indexOf(u"Служебна бележка"_s) < grounded.indexOf(u"Разговорът досега"_s));
    QVERIFY(grounded.indexOf(u"Разговорът досега"_s) < grounded.indexOf(u"Факти от търсене"_s));
}

void TestMoa::searchUserMessage_andHistory()
{
    const QDate today(2026, 12, 7);
    const QString search = OrchestratorEngine::buildSearchUserMessage(u" Коя е групата на България? "_s, today, {});
    QVERIFY2(search.startsWith(u"Днешна дата: 7 декември 2026 г.\n\nЗадача: потърси в интернет"_s), qPrintable(search));
    QVERIFY(search.contains(u"Не отговаряй на въпроса"_s));
    QVERIFY(search.contains(u"markdown връзка"_s));
    QVERIFY(search.contains(u"фен уикита"_s));
    QVERIFY(search.contains(u"Не е потвърдено"_s));
    QVERIFY(search.endsWith(u"\n\nВъпрос:\nКоя е групата на България?"_s));

    // Разговорът: последните kHistoryTurns хода, дългите отговори — съкратени; празен отговор = „няма“.
    QList<ConversationTurn> turns;
    for (int i = 1; i <= OrchestratorEngine::kHistoryTurns + 2; ++i)
        turns << ConversationTurn{u"Въпрос %1"_s.arg(i), u"Отговор %1"_s.arg(i)};
    turns.last().answer = QString(OrchestratorEngine::kHistoryAnswerChars + 500, u'я');
    turns[turns.size() - 2].answer.clear();
    const QString history = OrchestratorEngine::historyBlock(turns);
    QVERIFY(history.startsWith(u"Разговорът досега (най-старото първо):"_s));
    QVERIFY(!history.contains(u"Въпрос 2\n"_s));  // по-старите не се пращат
    QVERIFY(history.contains(u"Потребител: Въпрос 3\nАсистент: Отговор 3"_s));
    QVERIFY(history.contains(u"Потребител: Въпрос 4\nАсистент: (няма надежден отговор)"_s));
    QVERIFY(history.contains(QString(OrchestratorEngine::kHistoryAnswerChars, u'я') + u" …"_s));
    QVERIFY(!history.contains(QString(OrchestratorEngine::kHistoryAnswerChars + 1, u'я')));
    QVERIFY(OrchestratorEngine::historyBlock({}).isEmpty());

    const QString followUp = OrchestratorEngine::buildSearchUserMessage(u"Напротив, вече играе."_s, today, history);
    QVERIFY(followUp.contains(u"продължение на разговора"_s));
    QVERIFY(followUp.indexOf(u"Разговорът досега"_s) < followUp.indexOf(u"Задача:"_s));
}

void TestMoa::sources_linksAndDisplayFilter()
{
    // Връзките в текста на търсенето (и адрес със скоби като в Wikipedia).
    const QString text = u"- Жребият беше на 6.12.2026 [UEFA — жребий](https://www.uefa.com/euro2028/draw/).\n"
                         u"- Групата е C [Wiki](https://en.wikipedia.org/wiki/Euro_2028_(qualifying)).\n"
                         u"- Без връзка [само текст] и [локален](file:///C:/x)."_s;
    const QList<WebSource> links = OrchestratorEngine::markdownLinks(text);
    QCOMPARE(links.size(), 2);
    QCOMPARE(links.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(links.at(0).title, u"UEFA — жребий"_s);
    QCOMPARE(links.at(1).url, u"https://en.wikipedia.org/wiki/Euro_2028_(qualifying)"_s);

    // Към worker-ите и Judge фактите стигат без адресите.
    const QString bare = OrchestratorEngine::withoutLinkTargets(
        text + u"\n- [https://bnr.bg/sport/x](https://bnr.bg/sport/x)"_s);
    QVERIFY2(bare.contains(u"6.12.2026 [UEFA — жребий]."_s), qPrintable(bare));
    QVERIFY(bare.contains(u"Групата е C [Wiki]."_s));
    QVERIFY(bare.contains(u"- [bnr.bg]"_s));
    QVERIFY(!bare.contains(u"https://"_s));
    QVERIFY(bare.contains(u"[локален](file:///C:/x)"_s));  // не е http(s) → не е връзка към източник

    // За показване: голите начални страници и повторенията (www., „/“, #, utm_*) отпадат.
    const QList<WebSource> cited{
        {u"https://www.uefa.com"_s, {}},
        {u"https://www.uefa.com/euro2028/draw/?utm_source=openai"_s, u"UEFA"_s},
        {u"https://uefa.com/euro2028/draw#groups"_s, {}},
        {u"https://future.fandom.com/wiki/Euro_2028"_s, {}},  // цитиран от модела → показва се
    };
    const QList<WebSource> consulted{{u"https://www.facebook.com/uefa/posts/1"_s, {}}, {u"https://bnr.bg/sport/1"_s, {}}};
    const QList<WebSource> shown = OrchestratorEngine::displaySources(cited, consulted);
    QCOMPARE(shown.size(), 2);
    QCOMPARE(shown.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(shown.at(0).title, u"UEFA"_s);
    QCOMPARE(shown.at(1).url, u"https://future.fandom.com/wiki/Euro_2028"_s);

    // Без цитирани: посетените, но без социални мрежи, фен уикита и начални страници; най-много max.
    QList<WebSource> many{{u"https://www.reddit.com/r/soccer/1"_s, {}},
                          {u"https://euro.fandom.com/wiki/X"_s, {}},
                          {u"https://www.espn.com"_s, {}}};
    for (int i = 0; i < 12; ++i)
        many << WebSource{u"https://example.org/news/%1"_s.arg(i), {}};
    const QList<WebSource> fallback = OrchestratorEngine::displaySources({}, many);
    QCOMPARE(fallback.size(), OrchestratorEngine::kMaxDisplaySources);
    QCOMPARE(fallback.first().url, u"https://example.org/news/0"_s);
    QVERIFY(OrchestratorEngine::displaySources({}, {}).isEmpty());
}

// ----------------------------------------------------- API отговори ----

void TestMoa::parseChatCompletion_variants()
{
    // стандартен отговор + usage.cost + reasoning токени
    ChatReply r = OrchestratorEngine::parseChatCompletion(
        R"({"choices":[{"message":{"content":"  Здравей  "},"finish_reason":"stop"}],
            "usage":{"prompt_tokens":12,"completion_tokens":34,"completion_tokens_details":{"reasoning_tokens":4},"cost":0.00042}})");
    QVERIFY(r.ok);
    QCOMPARE(r.content, u"Здравей"_s);
    QCOMPARE(r.finishReason, u"stop"_s);
    QVERIFY(r.usage.reported);
    QCOMPARE(r.usage.promptTokens, 12);
    QCOMPARE(r.usage.completionTokens, 34);
    QCOMPARE(r.usage.reasoningTokens, 4);
    QVERIFY(qFuzzyCompare(r.usage.providerCostUsd, 0.00042));

    // content като масив от части, без usage
    r = OrchestratorEngine::parseChatCompletion(
        R"({"choices":[{"message":{"content":[{"type":"text","text":"А"},{"type":"text","text":"Б"}]},"finish_reason":"length"}]})");
    QVERIFY(r.ok);
    QCOMPARE(r.content, u"АБ"_s);
    QCOMPARE(r.finishReason, u"length"_s);
    QVERIFY(!r.usage.reported);

    // грешка с HTTP 200 (OpenRouter)
    r = OrchestratorEngine::parseChatCompletion(R"({"error":{"message":"Provider returned error","metadata":{"raw":"rate limited"}}})");
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(u"rate limited"_s));

    QVERIFY(!OrchestratorEngine::parseChatCompletion(R"({"choices":[]})").ok);
    QVERIFY(!OrchestratorEngine::parseChatCompletion("not json").ok);

    r = OrchestratorEngine::parseChatCompletion(R"({"choices":[{"message":{"content":null,"refusal":"Не мога."}}]})");
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(u"Не мога."_s));

    QCOMPARE(OrchestratorEngine::extractApiError(R"([{"error":{"message":"API key not valid"}}])"),
             u"API key not valid"_s);

    // Concentrate: цената е в cost.total (USD), а "model" казва кой хост е отговорил
    r = OrchestratorEngine::parseChatCompletion(
        R"({"model":"deepinfra/qwen3.7-flash","choices":[{"message":{"content":"Да"},"finish_reason":"stop"}],
            "usage":{"prompt_tokens":5,"completion_tokens":1},"cost":{"total":0.000123,"byok":false}})");
    QVERIFY(r.ok);
    QCOMPARE(r.servedModel, u"deepinfra/qwen3.7-flash"_s);
    QVERIFY(qFuzzyCompare(r.usage.providerCostUsd, 0.000123));
    // BYOK: таксува се по ключа на потребителя при доставчика → остава оценката по цените
    r = OrchestratorEngine::parseChatCompletion(R"({"choices":[{"message":{"content":"Да"}}],"cost":{"total":0.5,"byok":true}})");
    QVERIFY(r.ok);
    QCOMPARE(r.usage.providerCostUsd, -1.0);

    // HTML вместо JSON (напр. блокиране от Cloudflare): само заглавието, без маркировката
    const QString html = OrchestratorEngine::extractApiError(
        "<!DOCTYPE html>\n<html><head><title>Attention Required! | Cloudflare</title></head>"
        "<body><h1>Sorry, you have been blocked</h1><span>Cloudflare Ray ID</span></body></html>");
    QVERIFY2(html.contains(u"„Attention Required! | Cloudflare“"_s), qPrintable(html));
    QVERIFY(html.contains(u"Cloudflare пред API-то"_s));
    QVERIFY(!html.contains(u'<'));
}

void TestMoa::parseChatCompletion_citations()
{
    // Уеб търсене: само http(s) връзки с хост, без повторения; заглавието — на един ред.
    const ChatReply r = OrchestratorEngine::parseChatCompletion(R"JSON({"choices":[{"message":{
        "content":"Жребият беше на 6 декември [uefa.com](https://www.uefa.com/euro2028/).",
        "annotations":[
          {"type":"url_citation","url_citation":{"url":"https://www.uefa.com/euro2028/","title":"  UEFA\nEURO 2028 ","start_index":27,"end_index":70}},
          {"type":"url_citation","url_citation":{"url":"https://www.uefa.com/euro2028/","title":"дубликат"}},
          {"type":"url_citation","url_citation":{"url":"http://example.org/a b","title":""}},
          {"type":"url_citation","url_citation":{"url":"javascript:alert(1)","title":"js"}},
          {"type":"url_citation","url_citation":{"url":"file:///C:/secret.txt","title":"file"}},
          {"type":"url_citation","url_citation":{"url":"/relative/path","title":"relative"}},
          {"type":"url_citation","url_citation":{"url":"https://","title":"no host"}},
          {"type":"file_citation","file_citation":{"file_id":"f1"}}
        ]},"finish_reason":"stop"}]})JSON");
    QVERIFY(r.ok);
    QCOMPARE(r.citations.size(), 2);
    QCOMPARE(r.citations.at(0).url, u"https://www.uefa.com/euro2028/"_s);
    QCOMPARE(r.citations.at(0).title, u"UEFA EURO 2028"_s);
    QCOMPARE(r.citations.at(1).url, u"http://example.org/a%20b"_s);
    QVERIFY(r.citations.at(1).title.isEmpty());
    QVERIFY(r.consulted.isEmpty());  // Chat Completions не казва кои страници е видял моделът

    // Модел без търсене: няма annotations → няма източници
    QVERIFY(OrchestratorEngine::parseChatCompletion(R"({"choices":[{"message":{"content":"Да"}}]})").citations.isEmpty());
    // Chat Completions не казва колко пъти е търсено.
    QCOMPARE(r.searchCount, -1);
}

void TestMoa::parseResponses_textSourcesAndSearches()
{
    // Форматът от документацията на Concentrate (Responses API): web_search_call с посетените страници,
    // после message с output_text и url_citation; tool_usage — колко търсения е таксувал доставчикът.
    const ChatReply r = OrchestratorEngine::parseResponses(R"JSON({
        "id":"resp_1","object":"response","model":"alibaba/qwen3.7-flash","status":"completed",
        "output":[
          {"type":"web_search_call","id":"ws_1","status":"completed",
           "action":{"type":"search","query":"Евро 2028 жребий","sources":[
             {"type":"url","url":"https://www.uefa.com/euro2028/draw/"},
             {"type":"url","url":"https://bnr.bg/sport/euro2028"},
             {"type":"api","name":"oai-sports"},
             {"type":"url","url":"javascript:alert(1)"}]}},
          {"type":"web_search_call","id":"ws_2","status":"completed",
           "action":{"type":"open_page","url":"https://bg.wikipedia.org/wiki/Евро_2028"}},
          {"type":"message","id":"msg_1","role":"assistant","status":"completed","content":[
            {"type":"output_text","text":"Жребият беше на 6 декември 2026 г. ","annotations":[
              {"type":"url_citation","start_index":0,"end_index":10,"title":" UEFA —\nжребий ","url":"https://www.uefa.com/euro2028/draw/"}]},
            {"type":"output_text","text":"България е в група C.","annotations":[]}]}],
        "usage":{"input_tokens":1800,"input_tokens_details":{"cached_tokens":0},"output_tokens":90,
                 "output_tokens_details":{"reasoning_tokens":0},"total_tokens":1890},
        "tool_usage":{"web_search":{"num_requests":2}},
        "cost":{"total":0.0012,"byok":false,"breakdown":{},"tool_breakdown":{}}})JSON");
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.content, u"Жребият беше на 6 декември 2026 г. България е в група C."_s);
    QCOMPARE(r.finishReason, u"stop"_s);
    QCOMPARE(r.servedModel, u"alibaba/qwen3.7-flash"_s);
    QCOMPARE(r.searchCount, 2);
    // Цитираните в текста (със заглавия) и посетените при търсенето са отделно: показват се първите,
    // а посетените — само ако няма цитирани. Само http(s), без повторения.
    QCOMPARE(r.citations.size(), 1);
    QCOMPARE(r.citations.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(r.citations.at(0).title, u"UEFA — жребий"_s);
    QCOMPARE(r.consulted.size(), 3);
    QCOMPARE(r.consulted.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(r.consulted.at(1).url, u"https://bnr.bg/sport/euro2028"_s);
    QVERIFY(r.consulted.at(1).title.isEmpty());
    QVERIFY2(r.consulted.at(2).url.startsWith(u"https://bg.wikipedia.org/wiki/"_s), qPrintable(r.consulted.at(2).url));
    QVERIFY(r.usage.reported);
    QCOMPARE(r.usage.promptTokens, 1800);
    QCOMPARE(r.usage.completionTokens, 90);
    QVERIFY(qFuzzyCompare(r.usage.providerCostUsd, 0.0012));

    // Exa (за модели без свое търсене): броят е в остарялото usage.tool_calls.exa_web_search.
    const ChatReply exa = OrchestratorEngine::parseResponses(R"({"status":"completed","output":[
        {"type":"message","role":"assistant","content":[{"type":"output_text","text":"Отговор."}]}],
        "usage":{"input_tokens":900,"output_tokens":40,"tool_calls":{"exa_web_search":3}},
        "tool_usage":{"web_search":{"num_requests":0}}})");
    QVERIFY(exa.ok);
    QCOMPARE(exa.searchCount, 3);

    // Моделът не е търсил: tool_usage казва 0 → честно 0 и без източници.
    const ChatReply none = OrchestratorEngine::parseResponses(R"({"status":"completed","output":[
        {"type":"message","role":"assistant","content":[{"type":"output_text","text":"Нямам надеждни данни след началото на 2025 г."}]}],
        "usage":{"input_tokens":300,"output_tokens":20},"tool_usage":{"web_search":{"num_requests":0}}})");
    QVERIFY(none.ok);
    QCOMPARE(none.searchCount, 0);
    QVERIFY(none.citations.isEmpty());
    QVERIFY(none.consulted.isEmpty());

    // Без tool_usage и без web_search_call отговорът не казва нищо за търсенето.
    QCOMPARE(OrchestratorEngine::parseResponses(R"({"output":[{"type":"message","role":"assistant",
        "content":[{"type":"output_text","text":"Да"}]}]})").searchCount, -1);
}

void TestMoa::parseResponses_edgeCases()
{
    // phase: само финалният отговор — без междинния коментар преди търсенето.
    ChatReply r = OrchestratorEngine::parseResponses(R"({"status":"completed","output":[
        {"type":"message","role":"assistant","phase":"commentary","content":[{"type":"output_text","text":"Ще потърся."}]},
        {"type":"web_search_call","id":"ws_1","status":"completed","action":{"type":"search","query":"q"}},
        {"type":"message","role":"assistant","phase":"final_answer","content":[{"type":"output_text","text":"Готово."}]}]})");
    QVERIFY(r.ok);
    QCOMPARE(r.content, u"Готово."_s);
    QCOMPARE(r.searchCount, 1);  // без tool_usage — по видимите web_search_call

    // Спрян от max_output_tokens → като finish_reason=length (отрязаният край отпада).
    r = OrchestratorEngine::parseResponses(R"({"status":"incomplete","incomplete_details":{"reason":"max_output_tokens"},
        "output":[{"type":"message","role":"assistant","content":[{"type":"output_text","text":"Първо изречение. Второ"}]}],
        "usage":{"input_tokens":10,"output_tokens":450,"output_tokens_details":{"reasoning_tokens":30}}})");
    QVERIFY(r.ok);
    QCOMPARE(r.finishReason, u"length"_s);
    QCOMPARE(r.usage.reasoningTokens, 30);

    // Отказ, грешка с HTTP 200, неуспешен статус, без output, невалиден JSON.
    r = OrchestratorEngine::parseResponses(R"({"status":"completed","output":[{"type":"message","role":"assistant",
        "content":[{"type":"refusal","refusal":"Не мога."}]}]})");
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(u"Не мога."_s));
    r = OrchestratorEngine::parseResponses(R"({"error":{"message":"web search is not supported for this model"}})");
    QVERIFY(!r.ok);
    QVERIFY(r.error.contains(u"not supported"_s));
    r = OrchestratorEngine::parseResponses(R"({"status":"failed","output":[],"error":null})");
    QVERIFY(!r.ok);
    QVERIFY2(r.error.contains(u"failed"_s), qPrintable(r.error));
    QVERIFY(!OrchestratorEngine::parseResponses(R"({"status":"completed"})").ok);
    QVERIFY(!OrchestratorEngine::parseResponses("not json").ok);

    // BYOK: таксува доставчикът по ключа на потребителя → остава оценката по цените.
    r = OrchestratorEngine::parseResponses(R"({"output":[{"type":"message","role":"assistant",
        "content":[{"type":"output_text","text":"Да"}]}],"cost":{"total":0.5,"byok":true}})");
    QVERIFY(r.ok);
    QCOMPARE(r.usage.providerCostUsd, -1.0);
}

void TestMoa::responsesBody_translatesChatParams()
{
    // extra_params са във формата на Chat Completions → имената в Responses API; полетата само за
    // Chat Completions отпадат.
    const QJsonObject chat{
        {u"reasoning_effort"_s, u"none"_s},
        {u"verbosity"_s, u"low"_s},
        {u"max_completion_tokens"_s, 300},
        {u"web_search_options"_s, QJsonObject{{u"search_context_size"_s, u"low"_s}}},
        {u"response_format"_s, QJsonObject{{u"type"_s, u"json_object"_s}}},
        {u"stop"_s, QJsonArray{u"\n\n"_s}},
        {u"routing"_s, QJsonObject{{u"provider"_s, QJsonObject{{u"sort"_s, u"cost"_s}}}}},
    };
    const QJsonObject p = OrchestratorEngine::toResponsesParams(chat);
    QCOMPARE(p["reasoning"_L1]["effort"_L1].toString(), u"none"_s);
    QCOMPARE(p["text"_L1]["verbosity"_L1].toString(), u"low"_s);
    QCOMPARE(p.value("max_output_tokens"_L1).toInt(), 300);
    QCOMPARE(p["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
    for (const char *gone : {"reasoning_effort", "verbosity", "max_completion_tokens", "web_search_options",
                             "response_format", "stop"})
        QVERIFY2(!p.contains(QLatin1StringView(gone)), gone);

    ModelSpec model = spec(u"qwen3.7-flash"_s, 0.028, 0.11);
    model.extraParams = QJsonObject{{u"reasoning_effort"_s, u"none"_s},
                                    {u"routing"_s, QJsonObject{{u"model"_s, QJsonObject{{u"fallbacks"_s, QJsonArray{u"x"_s}}}}}}};
    const QJsonObject body = OrchestratorEngine::buildResponsesBody(
        model, Prompts::kWorkerFacts, u"Въпрос"_s, 450, 0.4,
        QJsonObject{{u"routing"_s, QJsonObject{{u"provider"_s, QJsonObject{{u"sort"_s, u"cost"_s}}}}}},
        AppConfig::defaultWebSearchParams(AppConfig::ProviderKind::Concentrate));
    QCOMPARE(body.value("model"_L1).toString(), u"qwen3.7-flash"_s);
    QCOMPARE(body.value("instructions"_L1).toString(), Prompts::kWorkerFacts.toString());  // дословно
    QCOMPARE(body.value("input"_L1).toString(), u"Въпрос"_s);
    QCOMPARE(body.value("max_output_tokens"_L1).toInt(), 450);
    QCOMPARE(body.value("stream"_L1).toBool(true), false);
    QCOMPARE(body.value("temperature"_L1).toDouble(), 0.4);
    QCOMPARE(body["reasoning"_L1]["effort"_L1].toString(), u"none"_s);
    QCOMPARE(body["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);  // слети, не заменени
    QCOMPARE(body["routing"_L1]["model"_L1]["fallbacks"_L1][0].toString(), u"x"_s);
    QCOMPARE(body["tools"_L1][0]["type"_L1].toString(), u"web_search"_s);
    QCOMPARE(body["tools"_L1][0]["search_context_size"_L1].toString(), u"medium"_s);
    QCOMPARE(body.value("tool_choice"_L1).toString(), u"required"_s);
    QCOMPARE(body.value("max_tool_calls"_L1).toInt(), 2);
    QCOMPARE(body["include"_L1][0].toString(), u"web_search_call.action.sources"_s);
    for (const char *chatOnly : {"messages", "max_tokens", "max_completion_tokens", "reasoning_effort",
                                 "web_search_options"})
        QVERIFY2(!body.contains(QLatin1StringView(chatOnly)), chatOnly);

    // Стъпката „Търсене“ е без системен промпт → без "instructions" (дословните промптове са за worker-ите).
    const QJsonObject searchBody = OrchestratorEngine::buildResponsesBody(model, {}, u"Въпрос"_s, 900, 0.2, {}, {});
    QVERIFY(!searchBody.contains("instructions"_L1));
    QCOMPARE(searchBody.value("input"_L1).toString(), u"Въпрос"_s);
}

void TestMoa::sourcesMarkdown_escapesAndNumbers()
{
    QVERIFY(OrchestratorEngine::sourcesMarkdown({}).isEmpty());
    // Скоби и „\“ в заглавието не бива да чупят връзката; без заглавие — хостът.
    const QString md = OrchestratorEngine::sourcesMarkdown({
        WebSource{u"https://www.uefa.com/euro2028/"_s, u"UEFA [EURO] 2028 \\"_s},
        WebSource{u"https://bg.wikipedia.org/wiki/Евро_(2028)"_s, QString()},
    });
    QCOMPARE(md, u"**Уеб източници:**\n\n"
                 u"1. [UEFA (EURO) 2028 \\\\](https://www.uefa.com/euro2028/)\n"
                 u"2. [bg.wikipedia.org](https://bg.wikipedia.org/wiki/%D0%95%D0%B2%D1%80%D0%BE_%282028%29)"_s);
}

// ------------------------------------------------------------- цена ----

void TestMoa::cost_savingsAndBilledCost()
{
    const ModelSpec worker = spec(u"w"_s, 0.1, 0.4);
    const ModelSpec judge = spec(u"j"_s, 2.0, 10.0);

    OrchestratorEngine::CostCall w1{u"W1"_s, worker, TokenUsage{100, 400, 0, true, -1.0}};
    OrchestratorEngine::CostCall w2{u"W2"_s, worker, TokenUsage{100, 400, 0, true, 0.0005}};  // таксувано от доставчика
    OrchestratorEngine::CostCall w3{u"W3"_s, worker, TokenUsage{}, true};                       // таймаут
    OrchestratorEngine::CostCall j{u"Judge"_s, judge, TokenUsage{1500, 30, 0, true, -1.0}};

    const CostReport r = OrchestratorEngine::computeCost({w1, w2, w3, j}, judge, 50, 800);
    // W1: (100*0.1 + 400*0.4)/1e6 = 0.00017; W2: 0.0005; W3: 0; Judge: (1500*2 + 30*10)/1e6 = 0.0033
    QVERIFY(qFuzzyCompare(r.orchestrationUsd, 0.00397));
    QVERIFY(qFuzzyCompare(r.baselineUsd, 0.0081));  // (50*2 + 800*10)/1e6
    QVERIFY(qFuzzyCompare(r.savingsUsd, 0.0081 - 0.00397));
    QVERIFY(qAbs(r.savingsPercent - 50.987654) < 0.001);
    QCOMPARE(r.abortedCalls, 1);
    QVERIFY(r.lines.at(1).providerBilled);
    QVERIFY(r.lines.at(2).aborted);
    QCOMPARE(r.totalInputTokens, 1700);
    QCOMPARE(r.totalOutputTokens, 830);
    QVERIFY(!r.anyEstimated);

    // По-скъп сценарий: отрицателно „спестяване“ се отчита честно.
    const CostReport worse = OrchestratorEngine::computeCost({j}, judge, 10, 10);
    QVERIFY(worse.savingsUsd < 0.0);
    QVERIFY(worse.savingsPercent < 0.0);
}

void TestMoa::cost_webSearchExtras()
{
    const ModelSpec worker = spec(u"w"_s, 0.1, 0.4);
    const ModelSpec judge = spec(u"j"_s, 2.0, 10.0);
    // W1 търси, доставчикът не е отчел цена → токени + търсенето по цена от конфигурацията;
    // W2 търси, доставчикът е отчел цена → тя вече включва търсенето.
    const OrchestratorEngine::CostCall w1{u"W1"_s, worker, TokenUsage{100, 400, 0, true, -1.0}, false, 0.007};
    const OrchestratorEngine::CostCall w2{u"W2"_s, worker, TokenUsage{100, 400, 0, true, 0.0075}, false, 0.007};
    const CostReport r = OrchestratorEngine::computeCost({w1, w2}, judge, 50, 800, 0.007);
    QVERIFY(qFuzzyCompare(r.lines.at(0).costUsd, 0.00017 + 0.007));
    QVERIFY(qFuzzyCompare(r.lines.at(1).costUsd, 0.0075));
    QVERIFY(qFuzzyCompare(r.orchestrationUsd, 0.00017 + 0.007 + 0.0075));
    QVERIFY(qFuzzyCompare(r.webSearchUsd, 0.007));
    QVERIFY(qFuzzyCompare(r.baselineUsd, 0.0081 + 0.007));  // и директният отговор би търсил
    QVERIFY(r.comparable);
}

void TestMoa::baseline_usesJudgeTokenRatio()
{
    TokenUsage judgeUsage;
    judgeUsage.reported = true;
    judgeUsage.promptTokens = 500;  // 500 токена / 1000 символа = 0.5 токена/символ
    const QString question(40, u'в');
    const QString answer(600, u'о');

    auto b = OrchestratorEngine::baselineTokens(question, answer, judgeUsage, 1000, 999);
    QCOMPARE(b.input, 30);   // ceil(40 * 0.5) + 10 служебни
    QCOMPARE(b.output, 300);
    QVERIFY(b.method.contains(u"Judge"_s));

    b = OrchestratorEngine::baselineTokens(question, answer, TokenUsage{}, 0, 123);
    QCOMPARE(b.output, 123);  // резерва: токените на worker-ите за избраните абзаци

    // Judge с „мислене“: същият модел би мислил и при директен отговор.
    judgeUsage.reasoningTokens = 250;
    b = OrchestratorEngine::baselineTokens(question, answer, judgeUsage, 1000, 999);
    QCOMPARE(b.input, 30);
    QCOMPARE(b.output, 550);
    QVERIFY2(b.method.contains(u"250 reasoning"_s), qPrintable(b.method));
}

void TestMoa::estimateTokens_reasonable()
{
    const qint64 en = OrchestratorEngine::estimateTokens(QString(400, u'a'));
    const qint64 bg = OrchestratorEngine::estimateTokens(QString(400, u'б'));
    QVERIFY(en >= 80 && en <= 120);
    QVERIFY(bg > en);
    QCOMPARE(OrchestratorEngine::estimateTokens(QString()), 0);
}

// ------------------------------------------------------ конфигурация ----

void TestMoa::config_defaultResourceIsValid()
{
    const AppConfig cfg = AppConfig::builtInDefaults();
    QString error;
    QVERIFY2(cfg.validate(&error), qPrintable(error));
    QCOMPARE(cfg.workers.size(), 3);
    for (int i = 0; i < 3; ++i)
        QCOMPARE(cfg.workers.at(i).role, Prompts::kWorkerRoles[i].key.toString());
    QVERIFY(cfg.isOpenRouter());
    QCOMPARE(cfg.chatCompletionsUrl(), u"https://openrouter.ai/api/v1/chat/completions"_s);
    QCOMPARE(cfg.orchestration.workerTimeoutMs, 10'000);
    QVERIFY(cfg.judge.pricing.outputPerMillion > cfg.judge.pricing.inputPerMillion);
    QVERIFY(!cfg.checker.worker.allow.isEmpty());
    QVERIFY(!cfg.checker.judge.allow.isEmpty());
}

void TestMoa::config_googleExampleIsValid()
{
    const QString path = QFINDTESTDATA("../config/examples/google_ai_studio.json");
    QVERIFY2(!path.isEmpty(), "config/examples/google_ai_studio.json не е намерен");
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(path, &cfg, &error), qPrintable(error));
    QVERIFY2(cfg.validate(&error), qPrintable(error));
    QVERIFY(!cfg.isOpenRouter());  // → ModelChecker само опреснява цените
    QCOMPARE(cfg.chatCompletionsUrl(),
             u"https://generativelanguage.googleapis.com/v1beta/openai/chat/completions"_s);
    QCOMPARE(cfg.provider.apiKeyEnv, u"GEMINI_API_KEY"_s);
    QCOMPARE(cfg.workers.at(1).model.extraParams["reasoning_effort"_L1].toString(), u"minimal"_s);
}

void TestMoa::config_concentrateExampleIsValid()
{
    const QString path = QFINDTESTDATA("../config/examples/concentrate.json");
    QVERIFY2(!path.isEmpty(), "config/examples/concentrate.json не е намерен");
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(path, &cfg, &error), qPrintable(error));
    QVERIFY2(cfg.validate(&error), qPrintable(error));
    QCOMPARE(cfg.providerKind(), AppConfig::ProviderKind::Concentrate);
    QVERIFY(cfg.isConcentrate());
    QVERIFY(!cfg.isOpenRouter());
    QCOMPARE(cfg.chatCompletionsUrl(), u"https://api.concentrate.ai/v1/chat/completions"_s);
    QCOMPARE(cfg.provider.apiKeyEnv, u"CONCENTRATE_API_KEY"_s);
    QCOMPARE(cfg.checker.sourceUrl, u"https://api.concentrate.ai/v1/models"_s);
    QCOMPARE(cfg.provider.extraParams["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
    QCOMPARE(cfg.judge.extraParams["reasoning_effort"_L1].toString(), u"none"_s);
    for (const WorkerSlot &slot : std::as_const(cfg.workers))
        QVERIFY2(!slot.model.id.contains(u'/'), qPrintable(slot.model.id));  // slug-ове, не "vendor/model"

    // "auto" разпознава хоста; изричният kind има предимство (напр. локален proxy пред Concentrate).
    AppConfig detected = AppConfig::builtInDefaults();
    detected.provider.baseUrl = u"https://api.concentrate.ai/v1"_s;
    QVERIFY(detected.isConcentrate());
    detected.provider.baseUrl = u"https://notconcentrate.ai/v1"_s;
    QCOMPARE(detected.providerKind(), AppConfig::ProviderKind::Generic);
    detected.provider.baseUrl = u"http://127.0.0.1:4000/v1"_s;
    detected.provider.kind = u"concentrate"_s;
    QVERIFY(detected.isConcentrate());
    QCOMPARE(detected.toJson()["provider"_L1]["kind"_L1].toString(), u"concentrate"_s);
    detected.provider.kind = u"auto"_s;
    QVERIFY(!detected.toJson()["provider"_L1].toObject().contains("kind"_L1));
    detected.provider.kind = u"bogus"_s;
    QVERIFY(!detected.validate(&error));
    QVERIFY2(error.contains(u"provider.kind"_s), qPrintable(error));
}

void TestMoa::config_providerPresets()
{
    const QList<AppConfig::ProviderPreset> &presets = AppConfig::providerPresets();
    QCOMPARE(presets.size(), 3);
    // Първият е досегашният файл по подразбиране — съществуващите инсталации не се променят.
    QCOMPARE(presets.constFirst().key, u"openrouter"_s);
    QCOMPARE(presets.constFirst().fileName, u"models_config.json"_s);

    const QHash<QString, AppConfig::ProviderKind> expectedKind{
        {u"openrouter"_s, AppConfig::ProviderKind::OpenRouter},
        {u"concentrate"_s, AppConfig::ProviderKind::Concentrate},
        {u"google"_s, AppConfig::ProviderKind::Generic},
    };
    for (const AppConfig::ProviderPreset &preset : presets) {
        // Вграденият шаблон е байт по байт файлът от config/ (CMake го е вградил в ресурсите).
        const QString source = QFINDTESTDATA(u"../config/"_s + preset.templateResource.mid(9));  // без ":/config/"
        QFile file(source);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(preset.templateResource));
        const QByteArray templateJson = AppConfig::presetTemplateJson(preset);
        QCOMPARE(templateJson, file.readAll());

        const QJsonDocument doc = QJsonDocument::fromJson(templateJson);
        QVERIFY2(doc.isObject(), qPrintable(preset.key));
        const AppConfig cfg = AppConfig::fromJson(doc.object());
        QString error;
        QVERIFY2(cfg.validate(&error), qPrintable(preset.key + u": "_s + error));
        QCOMPARE(cfg.provider.name, preset.title);
        QCOMPARE(cfg.providerKind(), expectedKind.value(preset.key));
        QVERIFY(!cfg.provider.apiKeyEnv.isEmpty());
        QVERIFY(AppConfig::findPreset(preset.key.toUpper()) == &preset);

        // Пътят се разпознава и записан с „\“ (на Windows — и с друг регистър); друга папка — не.
        const QString path = AppConfig::presetConfigPath(preset);
        QVERIFY2(path.startsWith(AppConfig::configDirectory()), qPrintable(path));
        QCOMPARE(QFileInfo(path).fileName(), preset.fileName);
        QVERIFY(AppConfig::presetForPath(path) == &preset);
        QVERIFY(AppConfig::presetForPath(QDir::toNativeSeparators(path)) == &preset);
#ifdef Q_OS_WIN
        QVERIFY(AppConfig::presetForPath(path.toUpper()) == &preset);
#endif
        QVERIFY(!AppConfig::presetForPath(QDir(QDir::tempPath()).filePath(u"elsewhere/"_s + preset.fileName)));
    }
    QVERIFY(!AppConfig::findPreset(u"nope"_s));
    QVERIFY(!AppConfig::presetForPath(QString()));

    // Липсващ файл (напр. от --config) се създава от шаблона със същото име, иначе — по подразбиране.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto createdFrom = [&dir](const QString &fileName) {
        const QString path = dir.filePath(fileName);
        QString error;
        if (!AppConfig::ensureConfigFile(path, &error))
            return error.toUtf8();
        QFile created(path);
        return created.open(QIODevice::ReadOnly) ? created.readAll() : QByteArray();
    };
    QCOMPARE(createdFrom(u"Concentrate.json"_s), AppConfig::presetTemplateJson(presets.at(1)));
    QCOMPARE(createdFrom(u"google_ai_studio.json"_s), AppConfig::presetTemplateJson(presets.at(2)));
    QCOMPARE(createdFrom(u"my_setup.json"_s), AppConfig::defaultConfigJson());
}

void TestMoa::config_webSearchSettings()
{
    // OpenRouter (по подразбиране): web плъгинът; търси моделът на worker-а за факти — веднъж за всички.
    const AppConfig defaults = AppConfig::builtInDefaults();
    QCOMPARE(defaults.webSearch.searcher, u"facts"_s);
    QCOMPARE(defaults.webSearch.api, u"chat_completions"_s);
    QVERIFY(!defaults.webSearch.usesResponsesApi());
    QCOMPARE(defaults.webSearch.params["plugins"_L1][0]["id"_L1].toString(), u"web"_s);
    QVERIFY(defaults.webSearch.isAvailable());
    QVERIFY(defaults.webSearch.timeoutMs > defaults.orchestration.workerTimeoutMs);
    QVERIFY(defaults.webSearch.maxTokens > 0);
    QVERIFY(defaults.webSearch.pricePerRequest > 0.0);
    for (const WorkerSlot &slot : defaults.workers) {
        if (slot.role == defaults.webSearch.searcher)
            QCOMPARE(defaults.webSearchModel().id, slot.model.id);
    }
    AppConfig otherSearcher = defaults;
    otherSearcher.webSearch.searcher = u"risks"_s;
    QCOMPARE(otherSearcher.webSearchModel().id, otherSearcher.workers.at(2).model.id);
    QVERIFY(AppConfig::isWorkerRole(u"examples"_s));
    QVERIFY(!AppConfig::isWorkerRole(u"judge"_s));

    // Concentrate: инструментът web_search през Responses API — там търсенето е документирано.
    AppConfig cfg;
    QString error;
    QVERIFY2(AppConfig::loadFile(QFINDTESTDATA("../config/examples/concentrate.json"), &cfg, &error), qPrintable(error));
    QCOMPARE(cfg.webSearch.api, u"responses"_s);
    QVERIFY(cfg.webSearch.usesResponsesApi());
    QCOMPARE(cfg.webSearch.params, AppConfig::defaultWebSearchParams(AppConfig::ProviderKind::Concentrate));
    QCOMPARE(cfg.webSearch.params["tools"_L1][0]["type"_L1].toString(), u"web_search"_s);
    QCOMPARE(cfg.webSearch.params["tools"_L1][0]["search_context_size"_L1].toString(), u"medium"_s);
    QCOMPARE(cfg.webSearch.searcher, u"facts"_s);
    QCOMPARE(cfg.webSearch.params.value("tool_choice"_L1).toString(), u"required"_s);
    QVERIFY(!cfg.webSearch.params.contains("web_search_options"_L1));
    QCOMPARE(cfg.responsesUrl(), u"https://api.concentrate.ai/v1/responses"_s);
    QVERIFY(cfg.webSearch.isAvailable());
    // Google (OpenAI-съвместимият endpoint) няма настроено търсене.
    QVERIFY2(AppConfig::loadFile(QFINDTESTDATA("../config/examples/google_ai_studio.json"), &cfg, &error), qPrintable(error));
    QVERIFY(!cfg.webSearch.isAvailable());

    // Файл отпреди търсенето (без web_search) получава параметрите на своя доставчик.
    const AppConfig::ProviderPreset *concentrate = AppConfig::findPreset(u"concentrate"_s);
    QVERIFY(concentrate);
    QJsonObject root = QJsonDocument::fromJson(AppConfig::presetTemplateJson(*concentrate)).object();
    root.remove(u"web_search"_s);
    QCOMPARE(AppConfig::fromJson(root).webSearch.params,
             AppConfig::defaultWebSearchParams(AppConfig::ProviderKind::Concentrate));
    QCOMPARE(AppConfig::fromJson(root).webSearch.api, u"responses"_s);
    QVERIFY(AppConfig::defaultWebSearchParams(AppConfig::ProviderKind::Generic).isEmpty());
    QCOMPARE(AppConfig::defaultWebSearchApi(AppConfig::ProviderKind::Generic), u"chat_completions"_s);

    // Изрично {} изключва търсенето; отрицателна цена → 0; старото "roles" → първата роля търси за всички;
    // записът и прочитането пазят всичко (вече със "searcher" вместо "roles").
    root.insert(u"web_search"_s, QJsonObject{{u"roles"_s, QJsonArray{u"Risks"_s, u"facts"_s}},
                                             {u"params"_s, QJsonObject{}},
                                             {u"timeout_ms"_s, 30'000},
                                             {u"price_per_request"_s, -1}});
    AppConfig off = AppConfig::fromJson(root);
    QVERIFY(!off.webSearch.isAvailable());
    QCOMPARE(off.webSearch.pricePerRequest, 0.0);
    QCOMPARE(off.webSearch.searcher, u"risks"_s);
    off.webSearch.params = QJsonObject{
        {u"tools"_s, QJsonArray{QJsonObject{{u"type"_s, u"web_search"_s}, {u"search_context_size"_s, u"medium"_s}}}}};
    off.webSearch.maxTokens = 1'200;
    const QJsonObject savedSearch = off.toJson().value("web_search"_L1).toObject();
    QVERIFY(!savedSearch.contains("roles"_L1));
    QCOMPARE(savedSearch.value("searcher"_L1).toString(), u"risks"_s);
    const AppConfig back = AppConfig::fromJson(off.toJson());
    QCOMPARE(back.webSearch.searcher, u"risks"_s);
    QCOMPARE(back.webSearch.api, u"responses"_s);
    QCOMPARE(back.webSearch.params, off.webSearch.params);
    QCOMPARE(back.webSearch.maxTokens, 1'200);
    QCOMPARE(back.webSearch.timeoutMs, 30'000);
    QVERIFY(back.webSearch.isAvailable());
    QVERIFY2(back.validate(&error), qPrintable(error));

    // Непознат api или роля, неположителни max_tokens → грешка при валидиране, а не тиха грешна заявка.
    AppConfig bogus = back;
    bogus.webSearch.api = u"websocket"_s;
    QVERIFY(!bogus.validate(&error));
    QVERIFY2(error.contains(u"web_search.api"_s), qPrintable(error));
    bogus = back;
    bogus.webSearch.searcher = u"judge"_s;
    QVERIFY(!bogus.validate(&error));
    QVERIFY2(error.contains(u"web_search.searcher"_s), qPrintable(error));
    bogus = back;
    bogus.webSearch.maxTokens = 0;
    QVERIFY(!bogus.validate(&error));
    QVERIFY2(error.contains(u"web_search.max_tokens"_s), qPrintable(error));
}

void TestMoa::config_concentrateSearchMigration()
{
    // Файл на Concentrate отпреди поправката: web_search_options за Chat Completions (Concentrate приема
    // полето, но не търси) → инструментът web_search през Responses API със същите размер и място.
    const AppConfig::ProviderPreset *preset = AppConfig::findPreset(u"concentrate"_s);
    QVERIFY(preset);
    QJsonObject root = QJsonDocument::fromJson(AppConfig::presetTemplateJson(*preset)).object();
    const QJsonObject location{{u"type"_s, u"approximate"_s},
                               {u"approximate"_s, QJsonObject{{u"country"_s, u"BG"_s}, {u"city"_s, u"София"_s}}}};
    root.insert(u"web_search"_s,
                QJsonObject{{u"roles"_s, QJsonArray{u"facts"_s}},
                            {u"params"_s, QJsonObject{{u"web_search_options"_s,
                                                       QJsonObject{{u"search_context_size"_s, u"medium"_s},
                                                                   {u"user_location"_s, location}}}}},
                            {u"timeout_ms"_s, 25'000},
                            {u"price_per_request"_s, 0.007}});
    const AppConfig migrated = AppConfig::fromJson(root);
    QCOMPARE(migrated.webSearch.api, u"responses"_s);
    const QJsonObject tool = migrated.webSearch.params["tools"_L1][0].toObject();
    QCOMPARE(tool.value("type"_L1).toString(), u"web_search"_s);
    QCOMPARE(tool.value("search_context_size"_L1).toString(), u"medium"_s);
    QCOMPARE(tool["user_location"_L1]["type"_L1].toString(), u"approximate"_s);
    QCOMPARE(tool["user_location"_L1]["country"_L1].toString(), u"BG"_s);
    QCOMPARE(tool["user_location"_L1]["city"_L1].toString(), u"София"_s);
    QCOMPARE(migrated.webSearch.params.value("tool_choice"_L1).toString(), u"required"_s);
    QVERIFY(!migrated.webSearch.params.contains("web_search_options"_L1));
    QString error;
    QVERIFY2(migrated.validate(&error), qPrintable(error));
    // Записът пази новия формат — следващото зареждане не мигрира отново.
    QCOMPARE(migrated.toJson()["web_search"_L1]["api"_L1].toString(), u"responses"_s);
    QCOMPARE(AppConfig::fromJson(migrated.toJson()).webSearch.params, migrated.webSearch.params);

    // Изричен "api" се уважава (без миграция).
    QJsonObject explicitChat = root;
    QJsonObject search = explicitChat.value("web_search"_L1).toObject();
    search.insert(u"api"_s, u"chat_completions"_s);
    explicitChat.insert(u"web_search"_s, search);
    const AppConfig kept = AppConfig::fromJson(explicitChat);
    QCOMPARE(kept.webSearch.api, u"chat_completions"_s);
    QVERIFY(kept.webSearch.params.contains("web_search_options"_L1));

    // При OpenRouter web_search_options е валидно поле на Chat Completions — не се пипа.
    QJsonObject openRouter = QJsonDocument::fromJson(AppConfig::defaultConfigJson()).object();
    QJsonObject orSearch = openRouter.value("web_search"_L1).toObject();
    orSearch.remove(u"api"_s);
    orSearch.insert(u"params"_s, QJsonObject{{u"web_search_options"_s, QJsonObject{{u"search_context_size"_s, u"low"_s}}}});
    openRouter.insert(u"web_search"_s, orSearch);
    const AppConfig orCfg = AppConfig::fromJson(openRouter);
    QCOMPARE(orCfg.webSearch.api, u"chat_completions"_s);
    QVERIFY(orCfg.webSearch.params.contains("web_search_options"_L1));

    // Файл на Concentrate от времето, когато worker-ът търсеше сам (без "searcher", search_context_size
    // "low") → medium: сега едно търсене дава фактите на всички. Останалото в инструмента се пази.
    QJsonObject perWorker = root;
    perWorker.insert(u"web_search"_s,
                     QJsonObject{{u"roles"_s, QJsonArray{u"facts"_s}},
                                 {u"api"_s, u"responses"_s},
                                 {u"params"_s, QJsonObject{{u"tools"_s, QJsonArray{QJsonObject{
                                                                {u"type"_s, u"web_search"_s},
                                                                {u"search_context_size"_s, u"low"_s},
                                                                {u"user_location"_s, location}}}},
                                                           {u"tool_choice"_s, u"required"_s}}}});
    const AppConfig shared = AppConfig::fromJson(perWorker);
    QCOMPARE(shared.webSearch.searcher, u"facts"_s);
    QCOMPARE(shared.webSearch.params["tools"_L1][0]["search_context_size"_L1].toString(), u"medium"_s);
    QCOMPARE(shared.webSearch.params["tools"_L1][0]["user_location"_L1].toObject(), location);
    QCOMPARE(shared.webSearch.params.value("tool_choice"_L1).toString(), u"required"_s);
    QVERIFY2(shared.validate(&error), qPrintable(error));

    // След записа "searcher" вече е във файла: изричното "low" на потребителя остава.
    AppConfig chosenLow = shared;
    QJsonArray tools = chosenLow.webSearch.params.value("tools"_L1).toArray();
    QJsonObject lowTool = tools.at(0).toObject();
    lowTool.insert(u"search_context_size"_s, u"low"_s);
    tools.replace(0, lowTool);
    chosenLow.webSearch.params.insert(u"tools"_s, tools);
    const AppConfig reloaded = AppConfig::fromJson(chosenLow.toJson());
    QCOMPARE(reloaded.webSearch.params["tools"_L1][0]["search_context_size"_L1].toString(), u"low"_s);
}

void TestMoa::config_judgeOptions()
{
    // OpenRouter (вграденият шаблон): поисканите съдии — с най-ниското усилие за „мислене“
    // (то не се изключва) и max_tokens с място за reasoning; текущият Judge е първият вариант.
    const AppConfig defaults = AppConfig::builtInDefaults();
    QStringList ids;
    for (const JudgeOption &option : defaults.judgeOptions)
        ids << option.model.id;
    QCOMPARE(ids, (QStringList{u"anthropic/claude-sonnet-5"_s, u"openai/gpt-6.2-sol"_s, u"google/gemini-4-neon"_s,
                               u"google/gemini-4-carbon"_s, u"google/gemini-decision-2"_s}));
    // Gemini Decision 2 — Decisions API: без „мислене“, изходът е безплатен, прагът е 0.5.
    const ModelSpec &decision = defaults.judgeOptions.at(4).model;
    QCOMPARE(defaults.judgeOptions.at(4).title, u"Gemini Decision 2"_s);
    QVERIFY(decision.isDecisionModel());
    QCOMPARE(decision.pricing.inputPerMillion, 0.1);
    QCOMPARE(decision.pricing.outputPerMillion, 0.0);
    QVERIFY(decision.reasoningKnown && decision.reasoningEfforts.isEmpty());
    QCOMPARE(decision.decisionThreshold, 0.5);
    QCOMPARE(defaults.judgeOptions.at(1).title, u"GPT-6.2 Sol"_s);
    QCOMPARE(defaults.judgeOptions.at(2).title, u"Gemini 4 Neon"_s);
    QCOMPARE(defaults.judgeOptions.at(3).title, u"Gemini 4 Carbon"_s);
    for (qsizetype i = 1; i < defaults.judgeOptions.size(); ++i) {
        const ModelSpec &m = defaults.judgeOptions.at(i).model;
        if (m.isDecisionModel())
            continue;
        QCOMPARE(m.extraParams["reasoning"_L1]["effort"_L1].toString(), u"low"_s);
        QVERIFY2(m.maxTokensOverride >= 1000, qPrintable(m.id));
        QVERIFY(m.pricing.outputPerMillion > m.pricing.inputPerMillion);
    }
    QVERIFY(!defaults.judgePinned);
    QVERIFY(defaults.currentJudgeOption());
    QCOMPARE(defaults.currentJudgeOption()->title, u"Claude Sonnet 5"_s);
    QCOMPARE(defaults.currentJudgeOption()->model.extraParams, defaults.judge.extraParams);

    // Concentrate: slug-ове и reasoning_effort; Google AI Studio: без варианти.
    AppConfig concentrate;
    QString error;
    QVERIFY2(AppConfig::loadFile(QFINDTESTDATA("../config/examples/concentrate.json"), &concentrate, &error),
             qPrintable(error));
    QCOMPARE(concentrate.judgeOptions.size(), 4);
    for (const JudgeOption &option : std::as_const(concentrate.judgeOptions)) {
        QVERIFY2(!option.model.id.contains(u'/'), qPrintable(option.model.id));
        QVERIFY(option.model.extraParams.contains("reasoning_effort"_L1));
    }
    QCOMPARE(concentrate.judgeOptions.at(1).model.id, u"gpt-6.2-sol"_s);
    QCOMPARE(concentrate.judgeOptions.at(1).model.extraParams["reasoning_effort"_L1].toString(), u"low"_s);
    QCOMPARE(concentrate.judgeOptions.at(1).model.maxTokensOverride, 2000);
    QCOMPARE(concentrate.judgeOptions.at(3).model.pricing.outputPerMillion, 20.0);  // цената след промоцията
    AppConfig google;
    QVERIFY2(AppConfig::loadFile(QFINDTESTDATA("../config/examples/google_ai_studio.json"), &google, &error),
             qPrintable(error));
    QVERIFY(google.judgeOptions.isEmpty());

    // Файл отпреди менюто (без judge_options) получава вариантите на своя доставчик.
    const AppConfig::ProviderPreset *preset = AppConfig::findPreset(u"concentrate"_s);
    QVERIFY(preset);
    QJsonObject root = QJsonDocument::fromJson(AppConfig::presetTemplateJson(*preset)).object();
    root.remove(u"judge_options"_s);
    const AppConfig old = AppConfig::fromJson(root);
    QCOMPARE(old.judgeOptions.size(), 4);
    QCOMPARE(old.judgeOptions.at(2).model.id, u"gemini-4-neon"_s);
    QVERIFY(AppConfig::defaultJudgeOptions(AppConfig::ProviderKind::Generic).isEmpty());
    root.insert(u"judge_options"_s, QJsonArray{});  // изрично [] — без варианти
    QVERIFY(AppConfig::fromJson(root).judgeOptions.isEmpty());

    // Без модел → пропуснат; повторен модел → пропуснат; без заглавие → ID-то.
    root.insert(u"judge_options"_s,
                QJsonArray{QJsonObject{{u"title"_s, u"Празен"_s}},
                           QJsonObject{{u"model"_s, u"x/think"_s},
                                       {u"max_tokens"_s, 1500},
                                       {u"_note"_s, u"keep"_s},
                                       {u"extra_params"_s, QJsonObject{{u"reasoning_effort"_s, u"low"_s}}}},
                           QJsonObject{{u"title"_s, u"Дубликат"_s}, {u"model"_s, u"x/think"_s}}});
    AppConfig cfg = AppConfig::fromJson(root);
    QCOMPARE(cfg.judgeOptions.size(), 1);
    QCOMPARE(cfg.judgeOptions.at(0).title, u"x/think"_s);
    QVERIFY(!cfg.currentJudgeOption());

    // Избор от менюто: Judge = вариантът (с max_tokens и extra_params) и е „закачен“.
    QVERIFY(!cfg.pinJudge(u"nope/none"_s));
    QVERIFY(!cfg.judgePinned);
    QVERIFY(cfg.pinJudge(u"x/think"_s));
    QVERIFY(cfg.judgePinned);
    QCOMPARE(cfg.judge.maxTokensOverride, 1500);
    QCOMPARE(cfg.judge.extraParams["reasoning_effort"_L1].toString(), u"low"_s);
    QVERIFY(cfg.currentJudgeOption());
    const QJsonObject saved = cfg.toJson();
    QVERIFY(saved["judge"_L1]["pinned"_L1].toBool());
    QCOMPARE(saved["judge"_L1]["max_tokens"_L1].toInt(), 1500);
    QCOMPARE(saved["judge_options"_L1][0]["_note"_L1].toString(), u"keep"_s);  // непознатите полета остават
    AppConfig back = AppConfig::fromJson(saved);
    QVERIFY(back.judgePinned);
    QCOMPARE(back.judge.id, u"x/think"_s);
    QCOMPARE(back.judgeOptions.size(), 1);
    QCOMPARE(back.autoJudgeId(), QString());  // няма приложена препоръка на ModelChecker

    // „Авто“ без приложена препоръка: Judge остава до следващата проверка, но вече не е закачен.
    QVERIFY(!back.unpinJudge());
    QVERIFY(!back.judgePinned);
    QCOMPARE(back.judge.id, u"x/think"_s);
    QVERIFY(!back.toJson()["judge"_L1].toObject().contains("pinned"_L1));
    QCOMPARE(back.autoJudgeId(), u"x/think"_s);

    // „Авто“ с приложена препоръка: Judge се връща веднага към нея.
    QVERIFY(back.pinJudge(u"x/think"_s));
    back.recommendations = QJsonObject{
        {u"applied"_s, true},
        {u"judge"_s, QJsonObject{{u"model"_s, u"x/fast"_s},
                                 {u"input_price_per_m"_s, 1.0},
                                 {u"output_price_per_m"_s, 5.0},
                                 {u"extra_params"_s, QJsonObject{{u"reasoning_effort"_s, u"none"_s}}}}}};
    QCOMPARE(back.autoJudgeId(), u"x/fast"_s);
    QVERIFY(back.unpinJudge());
    QVERIFY(!back.judgePinned);
    QCOMPARE(back.judge.id, u"x/fast"_s);
    QCOMPARE(back.judge.pricing.outputPerMillion, 5.0);
    QCOMPARE(back.judge.maxTokensOverride, 0);
    QCOMPARE(back.judge.extraParams["reasoning_effort"_L1].toString(), u"none"_s);
    back.recommendations.insert(u"applied"_s, false);  // каталог на друг доставчик → само информация
    QVERIFY(back.pinJudge(u"x/think"_s));
    QVERIFY(!back.unpinJudge());
    QCOMPARE(back.judge.id, u"x/think"_s);
}

void TestMoa::config_roundTripKeepsUnknownFields()
{
    QJsonObject root = QJsonDocument::fromJson(AppConfig::defaultConfigJson()).object();
    root.insert(u"_note"_s, u"keep me"_s);
    QJsonObject provider = root.value("provider"_L1).toObject();
    provider.insert(u"_custom"_s, 42);
    root.insert(u"provider"_s, provider);

    AppConfig cfg = AppConfig::fromJson(root);
    cfg.judge.id = u"x/y"_s;
    const QJsonObject out = cfg.toJson();
    QCOMPARE(out.value("_note"_L1).toString(), u"keep me"_s);
    QCOMPARE(out["provider"_L1]["_custom"_L1].toInt(), 42);
    QCOMPARE(out["judge"_L1]["model"_L1].toString(), u"x/y"_s);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(u"models_config.json"_s);
    QString error;
    QVERIFY2(cfg.saveFile(path, &error), qPrintable(error));
    AppConfig loaded;
    QVERIFY2(AppConfig::loadFile(path, &loaded, &error), qPrintable(error));
    QCOMPARE(loaded.judge.id, u"x/y"_s);
    QCOMPARE(loaded.workers.at(1).model.extraParams, cfg.workers.at(1).model.extraParams);

    // ensureConfigFile създава записваем файл от вградения шаблон
    const QString fresh = dir.filePath(u"sub/models_config.json"_s);
    QVERIFY2(AppConfig::ensureConfigFile(fresh, &error), qPrintable(error));
    QVERIFY(QFileInfo(fresh).isWritable());
}

// ------------------------------------------------------ ModelChecker ----

void TestMoa::checker_globAndParams()
{
    QVERIFY(ModelChecker::globMatch(u"google/gemini-*-flash-lite*", u"google/gemini-2.5-flash-lite"));
    QVERIFY(ModelChecker::globMatch(u"*image*", u"google/gemini-3.1-flash-image"));
    QVERIFY(!ModelChecker::globMatch(u"openai/gpt-*-luna", u"openai/gpt-6-luna-pro"));
    QVERIFY(ModelChecker::globMatch(u"ANTHROPIC/claude-*", u"anthropic/claude-sonnet-5"));
    QVERIFY(ModelChecker::globMatch(u"a?c", u"abc"));
    QVERIFY(!ModelChecker::globMatch(u"a?c", u"ac"));

    QCOMPARE(ModelChecker::parameterCountB(u"mistralai/mistral-small-24b-instruct-2501"_s), 24);
    QCOMPARE(ModelChecker::parameterCountB(u"qwen/qwen3.5-9b"_s), 9);
    QCOMPARE(ModelChecker::parameterCountB(u"google/gemma-4-26b-a4b-it"_s), 26);
    QCOMPARE(ModelChecker::parameterCountB(u"meta-llama/llama-3.1-8b-instruct"_s), 8);
    QCOMPARE(ModelChecker::parameterCountB(u"qwen/qwen3-235b-a22b-2507"_s), 235);
    QCOMPARE(ModelChecker::parameterCountB(u"openai/gpt-4.1-nano"_s), 0);
}

void TestMoa::checker_recommendFromCatalog()
{
    const QList<ModelEntry> catalog = ModelChecker::parseCatalog(QJsonDocument::fromJson(syntheticCatalog()).object());
    QCOMPARE(catalog.size(), 16);

    const ModelCheckReport r = ModelChecker::recommend(catalog, syntheticCheckerSettings(), QDate(2026, 12, 3));
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.workers.size(), 3);
    // най-евтините, по един на доставчик: alpha (по-евтиният от двата), beta, gamma (без изтеклия)
    QCOMPARE(r.workers.at(0).model.id, u"alpha/fast-flash-2"_s);
    QCOMPARE(r.workers.at(1).model.id, u"beta/quick-flash"_s);
    QCOMPARE(r.workers.at(2).model.id, u"gamma/zap-flash"_s);
    QCOMPARE(r.workers.at(0).role, u"facts"_s);
    QCOMPARE(r.workers.at(2).role, u"risks"_s);
    // beta има reasoning по подразбиране, което може да се изключи → effort "none"
    QCOMPARE(r.workers.at(1).extraParams["reasoning"_L1]["effort"_L1].toString(), u"none"_s);
    QVERIFY(r.workers.at(0).extraParams.isEmpty());

    QVERIFY(r.hasJudge);
    QCOMPARE(r.judgeTier, u"big/strong-*"_s);
    QCOMPARE(r.judge.model.id, u"big/strong-pro-2"_s);  // по-евтин вход от big/strong-pro; mini е изключен
    QCOMPARE(r.judgeCandidates, 2);
    QCOMPARE(r.judge.extraParams["reasoning"_L1]["effort"_L1].toString(), u"none"_s);

    // Цените се четат като USD/1M без шум от плаваща запетая.
    QCOMPARE(r.workers.at(0).model.inputPerMillion, 0.05);

    // Какво „мислене“ приема моделът според каталога (→ "reasoning_efforts" в конфигурацията).
    const auto entry = [&catalog](const QString &id) {
        return *std::find_if(catalog.cbegin(), catalog.cend(), [&id](const ModelEntry &m) { return m.id == id; });
    };
    QVERIFY(entry(u"alpha/fast-flash"_s).reasoningKnown);  // параметри без "reasoning" → не мисли
    QVERIFY(entry(u"alpha/fast-flash"_s).reasoningEfforts.isEmpty());
    QVERIFY(!entry(u"alpha/fast-flash-2"_s).reasoningKnown);  // каталогът не казва нищо
    QVERIFY(entry(u"beta/quick-flash"_s).reasoningKnown);
    QCOMPARE(entry(u"beta/quick-flash"_s).reasoningEfforts, (QStringList{u"low"_s, u"none"_s}));
    QVERIFY(entry(u"delta/think-flash"_s).reasoningKnown);  // задължително „мислене“, без изброени нива
    QVERIFY(entry(u"delta/think-flash"_s).reasoningMandatory);
    QVERIFY(!entry(u"big/strong-pro"_s).reasoningKnown);
}

void TestMoa::checker_priceRefreshForOtherProvider()
{
    const QList<ModelEntry> catalog = ModelChecker::parseCatalog(QJsonDocument::fromJson(syntheticCatalog()).object());
    const ModelCheckReport report = ModelChecker::recommend(catalog, syntheticCheckerSettings(), QDate(2026, 12, 3));
    QVERIFY(report.ok);

    AppConfig cfg = AppConfig::builtInDefaults();
    cfg.provider.baseUrl = u"https://generativelanguage.googleapis.com/v1beta/openai"_s;
    QVERIFY(!cfg.isOpenRouter());
    cfg.workers[0].model.id = u"fast-flash"_s;  // без "vendor/" — както при Google AI Studio
    cfg.workers[0].model.pricing = ModelPricing{9.0, 9.0};
    cfg.workers[0].model.reasoningEfforts = {u"low"_s};  // ръчно вписано — каталогът казва друго
    cfg.workers[1].model.id = u"fast-flash-2"_s;          // в каталога без данни за „мислене“
    const QStringList handWritten = cfg.workers[1].model.reasoningEfforts;  // нивата на DeepSeek от шаблона
    QVERIFY(!handWritten.isEmpty());
    cfg.workers[2].model.id = u"quick-flash"_s;  // в шаблона (Qwen) нивата не са известни

    QStringList warnings;
    const QStringList changes = ModelChecker::applyReport(report, catalog, &cfg, /*applyModels=*/false, &warnings);
    QCOMPARE(cfg.workers[0].model.id, u"fast-flash"_s);  // моделът не е сменен
    QCOMPARE(cfg.workers[0].model.pricing.inputPerMillion, 0.1);
    QCOMPARE(cfg.workers[0].model.pricing.outputPerMillion, 0.2);
    QVERIFY(!changes.isEmpty());
    QVERIFY(!warnings.isEmpty());  // останалите модели ги няма в синтетичния каталог

    // Нивата на „мислене“ се обновяват тихо (без ред в промените): известните от каталога заместват
    // ръчните, а каталог без данни не ги трие.
    QVERIFY(cfg.workers[0].model.reasoningKnown);
    QVERIFY(cfg.workers[0].model.reasoningEfforts.isEmpty());
    QCOMPARE(cfg.workers[1].model.reasoningEfforts, handWritten);
    QVERIFY(cfg.workers[2].model.reasoningKnown);
    QCOMPARE(cfg.workers[2].model.reasoningEfforts, (QStringList{u"low"_s, u"none"_s}));
    for (const QString &change : changes)
        QVERIFY2(!change.contains(u"reasoning"_s) && !change.contains(u"мислене"_s), qPrintable(change));
}

void TestMoa::checker_liveCatalog_data()
{
    QTest::addColumn<QString>("exampleConfig");  // празно = вградената конфигурация (OpenRouter)
    QTest::newRow("openrouter") << QString();
    QTest::newRow("concentrate") << u"concentrate.json"_s;
}

// Истинските каталози на OpenRouter и Concentrate (GET без ключ). Не се пуска по
// подразбиране — резултатът зависи от мрежата и от текущите цени.
void TestMoa::checker_liveCatalog()
{
    QFETCH(QString, exampleConfig);
    if (qEnvironmentVariableIsEmpty("MOA_LIVE_CHECK"))
        QSKIP("Задай MOA_LIVE_CHECK=1 за проверка срещу реалния каталог (изисква мрежа).");

    QNetworkProxy::setApplicationProxy(QNetworkProxy::DefaultProxy);  // тук — системните настройки
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    const auto restoreProxy = qScopeGuard([] {
        QNetworkProxyFactory::setUseSystemConfiguration(false);
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
    });

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(u"models_config.json"_s);
    QString error;
    if (exampleConfig.isEmpty()) {
        QVERIFY2(AppConfig::ensureConfigFile(configPath, &error), qPrintable(error));
    } else {
        const QString source = QFINDTESTDATA(u"../config/examples/"_s + exampleConfig);
        QVERIFY2(!source.isEmpty(), qPrintable(exampleConfig));
        QVERIFY(QFile::copy(source, configPath));
    }

    ModelChecker checker;
    bool done = false;
    ModelCheckReport report;
    connect(&checker, &ModelChecker::logMessage, this, [](const QString &line) { qInfo().noquote() << line; });
    connect(&checker, &ModelChecker::finished, this, [&](const ModelCheckReport &r) {
        report = r;
        done = true;
    });
    checker.refresh(configPath);
    QTRY_VERIFY_WITH_TIMEOUT(done, 60'000);
    QVERIFY2(report.ok, qPrintable(report.error));
    qInfo().noquote() << report.summary();
    for (const QString &line : std::as_const(report.changes))
        qInfo().noquote() << u"  промяна:"_s << line;
    for (const QString &line : std::as_const(report.warnings))
        qInfo().noquote() << u"  внимание:"_s << line;

    qInfo().noquote() << QJsonDocument(report.toJson()).toJson(QJsonDocument::Indented);

    QVERIFY(report.totalModels > 50);
    QVERIFY(report.applied);  // каталогът е на самия доставчик → моделите се избират от него
    QCOMPARE(report.workers.size(), 3);
    QVERIFY(report.hasJudge);
    QSet<QString> vendors;
    for (const RoleRecommendation &w : std::as_const(report.workers))
        vendors.insert(w.model.vendor());
    QCOMPARE(vendors.size(), 3);  // различни доставчици за разнообразие на мненията
}

void TestMoa::checker_endToEndFromFile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString catalogPath = dir.filePath(u"catalog.json"_s);
    {
        QFile f(catalogPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(syntheticCatalog());
    }
    AppConfig cfg = AppConfig::builtInDefaults();
    const ModelCheckerSettings synthetic = syntheticCheckerSettings();
    cfg.checker.sourceUrl = QUrl::fromLocalFile(catalogPath).toString();
    cfg.checker.worker = synthetic.worker;
    cfg.checker.judge = synthetic.judge;
    const QString configPath = dir.filePath(u"models_config.json"_s);
    QString error;
    QVERIFY2(cfg.saveFile(configPath, &error), qPrintable(error));

    ModelChecker checker;
    bool done = false;
    bool updated = false;
    ModelCheckReport report;
    connect(&checker, &ModelChecker::finished, this, [&](const ModelCheckReport &r) {
        report = r;
        done = true;
    });
    connect(&checker, &ModelChecker::configUpdated, this, [&](const AppConfig &) { updated = true; });
    checker.refresh(configPath);
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(report.ok, qPrintable(report.error));
    QVERIFY(report.applied);
    QVERIFY(updated);
    QVERIFY(!report.changes.isEmpty());

    AppConfig reloaded;
    QVERIFY2(AppConfig::loadFile(configPath, &reloaded, &error), qPrintable(error));
    QCOMPARE(reloaded.workers.at(0).model.id, u"alpha/fast-flash-2"_s);
    QCOMPARE(reloaded.workers.at(1).model.extraParams["reasoning"_L1]["effort"_L1].toString(), u"none"_s);
    QCOMPARE(reloaded.judge.id, u"big/strong-pro-2"_s);
    QCOMPARE(reloaded.judge.pricing.outputPerMillion, 10.0);
    // Нивата на „мислене“ идват с модела: за alpha/fast-flash-2 каталогът не казва нищо, затова
    // "reasoning_efforts": [] на Mistral от шаблона отпада; beta/quick-flash и Judge — изброените.
    QVERIFY(!reloaded.workers.at(0).model.reasoningKnown);
    QVERIFY(reloaded.workers.at(1).model.reasoningKnown);
    QCOMPARE(reloaded.workers.at(1).model.reasoningEfforts, (QStringList{u"low"_s, u"none"_s}));
    QCOMPARE(reloaded.judge.reasoningEfforts, (QStringList{u"none"_s, u"high"_s}));
    QVERIFY(!reloaded.checker.lastUpdated.isEmpty());
    QCOMPARE(reloaded.recommendations.value("total_models"_L1).toInt(), 16);
}

void TestMoa::checker_pinnedJudgeKeepsChoice()
{
    const QList<ModelEntry> catalog = ModelChecker::parseCatalog(QJsonDocument::fromJson(syntheticCatalog()).object());
    const ModelCheckReport report = ModelChecker::recommend(catalog, syntheticCheckerSettings(), QDate(2026, 12, 3));
    QVERIFY2(report.ok, qPrintable(report.error));
    QCOMPARE(report.judge.model.id, u"big/strong-pro-2"_s);

    const QList<JudgeOption> options{JudgeOption{u"Strong Pro"_s, spec(u"big/strong-pro"_s, 9.0, 9.0)},
                                     JudgeOption{u"Other Max"_s, spec(u"other/strong-max"_s, 9.0, 9.0)},
                                     JudgeOption{u"Gone"_s, spec(u"gone/old-pro"_s, 1.0, 1.0)}};
    AppConfig cfg = AppConfig::builtInDefaults();
    cfg.judgeOptions = options;
    QVERIFY(cfg.pinJudge(u"big/strong-pro"_s));

    QStringList warnings;
    const QStringList changes = ModelChecker::applyReport(report, catalog, &cfg, /*applyModels=*/true, &warnings);
    QCOMPARE(cfg.workers.at(0).model.id, u"alpha/fast-flash-2"_s);  // worker-ите се сменят както досега
    QCOMPARE(cfg.judge.id, u"big/strong-pro"_s);                     // закаченият Judge остава…
    QVERIFY(cfg.judgePinned);
    QCOMPARE(cfg.judge.pricing.inputPerMillion, 3.0);  // …с актуалната цена
    QCOMPARE(cfg.judge.pricing.outputPerMillion, 15.0);
    QCOMPARE(cfg.judgeOptions.at(0).model.pricing.outputPerMillion, 15.0);  // и цените в менюто
    QCOMPARE(cfg.judgeOptions.at(1).model.pricing.inputPerMillion, 1.0);
    QCOMPARE(cfg.judgeOptions.at(1).model.pricing.outputPerMillion, 2.0);
    const QString notes = warnings.join(u'\n');
    QVERIFY2(notes.contains(u"избран ръчно (big/strong-pro)"_s) && notes.contains(u"big/strong-pro-2"_s), qPrintable(notes));
    QVERIFY2(notes.contains(u"Judge вариант „Gone“"_s), qPrintable(notes));  // липсва в каталога
    QVERIFY2(changes.join(u'\n').contains(u"Judge вариант „Other Max“: цена"_s), qPrintable(changes.join(u'\n')));

    // Освободен („Авто“) → препоръката се прилага.
    cfg.judgePinned = false;
    ModelChecker::applyReport(report, catalog, &cfg, /*applyModels=*/true, nullptr);
    QCOMPARE(cfg.judge.id, u"big/strong-pro-2"_s);

    // През файла, както при стартиране: закаченият Judge оцелява, препоръката остава за „Авто“.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString catalogPath = dir.filePath(u"catalog.json"_s);
    {
        QFile f(catalogPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(syntheticCatalog());
    }
    AppConfig pinned = AppConfig::builtInDefaults();
    const ModelCheckerSettings synthetic = syntheticCheckerSettings();
    pinned.checker.sourceUrl = QUrl::fromLocalFile(catalogPath).toString();
    pinned.checker.worker = synthetic.worker;
    pinned.checker.judge = synthetic.judge;
    pinned.judgeOptions = options;
    QVERIFY(pinned.pinJudge(u"other/strong-max"_s));
    const QString configPath = dir.filePath(u"models_config.json"_s);
    QString error;
    QVERIFY2(pinned.saveFile(configPath, &error), qPrintable(error));

    ModelChecker checker;
    bool done = false;
    ModelCheckReport fileReport;
    connect(&checker, &ModelChecker::finished, this, [&](const ModelCheckReport &r) {
        fileReport = r;
        done = true;
    });
    checker.refresh(configPath);
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(fileReport.ok, qPrintable(fileReport.error));
    QCOMPARE(fileReport.pinnedJudge, u"other/strong-max"_s);
    QVERIFY2(fileReport.summary().contains(u"judge: strong-max (избран ръчно)"_s), qPrintable(fileReport.summary()));

    AppConfig reloaded;
    QVERIFY2(AppConfig::loadFile(configPath, &reloaded, &error), qPrintable(error));
    QCOMPARE(reloaded.judge.id, u"other/strong-max"_s);
    QVERIFY(reloaded.judgePinned);
    QCOMPARE(reloaded.judge.pricing.outputPerMillion, 2.0);
    QCOMPARE(reloaded.workers.at(0).model.id, u"alpha/fast-flash-2"_s);
    QCOMPARE(reloaded.judgeOptions.size(), 3);
    QCOMPARE(reloaded.autoJudgeId(), u"big/strong-pro-2"_s);  // какво ще върне „Авто“
}

void TestMoa::checker_parsesConcentrateCatalog()
{
    const QList<ModelEntry> catalog =
        ModelChecker::parseCatalog(QJsonDocument::fromJson(syntheticConcentrateCatalog()).object());
    QCOMPARE(catalog.size(), 7);  // embed-only няма хост за /chat/completions
    const auto byId = [&catalog](const QString &id) {
        const auto it = std::find_if(catalog.cbegin(), catalog.cend(), [&id](const ModelEntry &m) { return m.id == id; });
        return it == catalog.cend() ? ModelEntry{} : *it;
    };

    const ModelEntry fast = byId(u"fast-flash"_s);
    QCOMPARE(fast.format, CatalogFormat::Concentrate);
    QCOMPARE(fast.vendor(), u"alpha"_s);
    QCOMPARE(fast.matchKey(), u"alpha/fast-flash"_s);
    QCOMPARE(fast.host, u"h1"_s);  // h2 е по-евтин, но не поддържа reasoning_effort "none"
    QCOMPARE(fast.inputPerMillion, 0.1);
    QCOMPARE(fast.outputPerMillion, 0.2);
    QCOMPARE(fast.contextLength, 128000);
    QVERIFY(fast.reasoningCanBeOff());
    QCOMPARE(fast.reasoningOffParams(), QJsonObject({{u"reasoning_effort"_s, u"none"_s}}));
    // Нивата от всички хостове (Concentrate насочва заявката към хост, който приема нивото).
    QVERIFY(fast.reasoningKnown);
    QVERIFY(fast.reasoningEfforts.contains(u"low"_s));
    QVERIFY(fast.reasoningEfforts.contains(u"none"_s));

    const ModelEntry quick = byId(u"quick-flash"_s);
    QCOMPARE(quick.inputPerMillion, 0.2);  // записът без "condition"; по-евтиният хост е оттеглен
    QCOMPARE(quick.outputPerMillion, 0.4);
    QVERIFY(!quick.expirationDate.isValid());
    QVERIFY(quick.reasoningOffParams().isEmpty());  // няма reasoning → нищо не се праща
    QVERIFY(quick.reasoningKnown);                  // "thinking": {"supported": false} → не мисли
    QVERIFY(quick.reasoningEfforts.isEmpty());
    QCOMPARE(byId(u"think-flash"_s).reasoningEfforts, QStringList{u"low"_s});

    const ModelEntry zap = byId(u"zap-flash"_s);
    QCOMPARE(zap.inputPerMillion, 0.3);  // цена за "units": 1000 токена → за 1M
    QCOMPARE(zap.outputPerMillion, 0.6);

    QVERIFY(!byId(u"think-flash"_s).reasoningCanBeOff());  // reasoning без "none" → скрити токени
    QCOMPARE(byId(u"old-flash"_s).expirationDate, QDate(2020, 1, 1));  // всички хостове са оттеглени

    const ModelCheckReport r = ModelChecker::recommend(catalog, syntheticCheckerSettings(), QDate(2026, 12, 3));
    QVERIFY2(r.ok, qPrintable(r.error));
    QCOMPARE(r.workers.at(0).model.id, u"fast-flash"_s);
    QCOMPARE(r.workers.at(1).model.id, u"quick-flash"_s);
    QCOMPARE(r.workers.at(2).model.id, u"zap-flash"_s);
    QCOMPARE(r.workers.at(0).extraParams["reasoning_effort"_L1].toString(), u"none"_s);
    QVERIFY(r.workers.at(1).extraParams.isEmpty());
    QVERIFY2(r.workers.at(0).reason.contains(u"хост: h1"_s), qPrintable(r.workers.at(0).reason));
    QVERIFY(r.hasJudge);
    QCOMPARE(r.judgeTier, u"big/strong-*"_s);  // шаблоните се сравняват с "автор/slug"
    QCOMPARE(r.judge.model.id, u"strong-pro"_s);
    QCOMPARE(r.judgeCandidates, 2);
    QCOMPARE(r.judge.extraParams["reasoning_effort"_L1].toString(), u"none"_s);
    QCOMPARE(r.toJson()["workers"_L1][0]["host"_L1].toString(), u"h1"_s);
}

// След края на промоция каталогът пази стария запис без условия, а новата цена е с "date_gte"
// (така е при gemini-4-carbon от 2026-12-01). Други условия (flex, priority, час от деня) не са базови.
void TestMoa::checker_concentrateDatedPrices()
{
    const QByteArray json = R"({"data": [
      {"slug": "carbon-pro", "author": {"slug": "big"},
       "providers": {"a": {"context_window": 200000, "supports": {"endpoint": {"chat": true}, "input": {"text": true}},
         "pricing": [
           {"condition": {"description": "Post-promotional list rate", "date_gte": 1796083200000, "service_tier": "flex"},
            "tokens": {"input": {"price": {"USD": 2}, "units": 1000000}, "output": {"price": {"USD": 10}, "units": 1000000}}},
           {"condition": {"description": "Post-promotional list rate", "date_gte": 1796083200000},
            "tokens": {"input": {"price": {"USD": 4}, "units": 1000000}, "output": {"price": {"USD": 20}, "units": 1000000}}},
           {"condition": {"service_tier": "flex"},
            "tokens": {"input": {"price": {"USD": 1}, "units": 1000000}, "output": {"price": {"USD": 5}, "units": 1000000}}},
           {"condition": {"schedule": {"start": "00:00", "end": "06:00"}},
            "tokens": {"input": {"price": {"USD": 0.5}, "units": 1000000}, "output": {"price": {"USD": 0.5}, "units": 1000000}}},
           {"tokens": {"input": {"price": {"USD": 2}, "units": 1000000}, "output": {"price": {"USD": 10}, "units": 1000000}}}]}}},
      {"slug": "later-flash", "author": {"slug": "alpha"},
       "providers": {"a": {"context_window": 128000, "supports": {"endpoint": {"chat": true}, "input": {"text": true}},
         "pricing": [
           {"condition": {"date_gte": 1798761600},
            "tokens": {"input": {"price": {"USD": 0.3}, "units": 1000000}, "output": {"price": {"USD": 2.5}, "units": 1000000}}},
           {"tokens": {"input": {"price": {"USD": 0.1}, "units": 1000000}, "output": {"price": {"USD": 0.4}, "units": 1000000}}}]}}}
    ]})";
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    QVERIFY(!root.isEmpty());
    const auto entry = [&root](const QString &id, const QDateTime &now) {
        const QList<ModelEntry> catalog = ModelChecker::parseCatalog(root, nullptr, now);
        const auto it = std::find_if(catalog.cbegin(), catalog.cend(), [&id](const ModelEntry &m) { return m.id == id; });
        return it == catalog.cend() ? ModelEntry{} : *it;
    };
    const QDateTime promo(QDate(2026, 11, 30), QTime(12, 0), QTimeZone::UTC);
    const QDateTime today(QDate(2026, 12, 6), QTime(12, 0), QTimeZone::UTC);
    const QDateTime nextYear(QDate(2027, 1, 2), QTime(0, 0), QTimeZone::UTC);

    QCOMPARE(entry(u"carbon-pro"_s, promo).inputPerMillion, 2.0);  // промоцията още тече
    QCOMPARE(entry(u"carbon-pro"_s, promo).outputPerMillion, 10.0);
    QCOMPARE(entry(u"carbon-pro"_s, today).inputPerMillion, 4.0);  // от 2026-12-01 (без flex/нощна цена)
    QCOMPARE(entry(u"carbon-pro"_s, today).outputPerMillion, 20.0);
    QCOMPARE(entry(u"later-flash"_s, today).outputPerMillion, 0.4);  // новата цена е от 2027-01-01
    QCOMPARE(entry(u"later-flash"_s, nextYear).inputPerMillion, 0.3);  // "date_gte" в секунди
    QCOMPARE(entry(u"later-flash"_s, nextYear).outputPerMillion, 2.5);
}

void TestMoa::checker_concentrateEndToEnd()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString catalogPath = dir.filePath(u"concentrate_models.json"_s);
    {
        QFile f(catalogPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(syntheticConcentrateCatalog());
    }
    // Записва конфигурацията с file:// каталога и синтетичните критерии и пуска проверката.
    const auto runChecker = [&](AppConfig cfg, const QString &fileName, ModelCheckReport *report) {
        const ModelCheckerSettings synthetic = syntheticCheckerSettings();
        cfg.checker.sourceUrl = QUrl::fromLocalFile(catalogPath).toString();
        cfg.checker.worker = synthetic.worker;
        cfg.checker.judge = synthetic.judge;
        QString error;
        if (!cfg.saveFile(dir.filePath(fileName), &error))
            return false;
        ModelChecker checker;
        bool done = false;
        connect(&checker, &ModelChecker::finished, this, [&](const ModelCheckReport &r) {
            *report = r;
            done = true;
        });
        checker.refresh(dir.filePath(fileName));
        return QTest::qWaitFor([&done] { return done; }, 10'000);
    };

    // Concentrate + неговият каталог → моделите се сменят
    AppConfig concentrate;
    QString error;
    QVERIFY2(AppConfig::loadFile(QFINDTESTDATA("../config/examples/concentrate.json"), &concentrate, &error),
             qPrintable(error));
    ModelCheckReport report;
    QVERIFY(runChecker(concentrate, u"concentrate.json"_s, &report));
    QVERIFY2(report.ok, qPrintable(report.error));
    QVERIFY(report.applied);
    AppConfig reloaded;
    QVERIFY2(AppConfig::loadFile(dir.filePath(u"concentrate.json"_s), &reloaded, &error), qPrintable(error));
    QCOMPARE(reloaded.workers.at(0).model.id, u"fast-flash"_s);
    QCOMPARE(reloaded.workers.at(0).model.extraParams["reasoning_effort"_L1].toString(), u"none"_s);
    QCOMPARE(reloaded.workers.at(2).model.pricing.outputPerMillion, 0.6);
    QCOMPARE(reloaded.judge.id, u"strong-pro"_s);
    QCOMPARE(reloaded.provider.kind, u"concentrate"_s);  // настройките на доставчика се запазват
    QCOMPARE(reloaded.provider.extraParams["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);

    // OpenRouter + каталогът на Concentrate → ID-тата не са на доставчика: само цени
    ModelCheckReport mismatch;
    QVERIFY(runChecker(AppConfig::builtInDefaults(), u"openrouter.json"_s, &mismatch));
    QVERIFY2(mismatch.ok, qPrintable(mismatch.error));
    QVERIFY(!mismatch.applied);
    QVERIFY2(mismatch.warnings.join(u'\n').contains(u"Каталогът (Concentrate)"_s),
             qPrintable(mismatch.warnings.join(u'\n')));
}

// --------------------------------------------- двигател + mock сървър ----

AppConfig TestMoa::mockConfig(const QString &baseUrl)
{
    AppConfig cfg = AppConfig::builtInDefaults();
    cfg.provider.baseUrl = baseUrl;
    cfg.provider.extraHeaders = QJsonObject{{u"X-Title"_s, u"MoA tests"_s}};
    cfg.workers[0].model = spec(u"mock/ok"_s, 0.1, 0.4);
    cfg.workers[1].model = spec(u"mock/fail"_s, 0.1, 0.4);
    cfg.workers[2].model = spec(u"mock/slow"_s, 0.1, 0.4);
    cfg.judge = spec(u"mock/judge"_s, 2.0, 10.0);
    cfg.orchestration.workerTimeoutMs = 700;
    cfg.orchestration.judgeTimeoutMs = 5'000;
    cfg.orchestration.judgeResponseFormat = u"json_object"_s;
    // Старите тестове са за потока без рутер (профилът „facts“); рутерът има свои тестове.
    cfg.router.enabled = false;
    return cfg;
}

void TestMoa::engine_happyPathWithFailures()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/ok"_L1)
            return {200, MockLlmServer::chatCompletion(u"Първият факт е описан подробно тук.\n\n"
                                                       u"Вторият факт допълва първия с детайли."_s,
                                                       120, 40)};
        if (model == "mock/fail"_L1)
            return {500, R"({"error":{"message":"upstream exploded"}})"};
        if (model == "mock/slow"_L1)
            return {200, MockLlmServer::chatCompletion(u"Твърде късно, за да бъде използвано."_s, 10, 5), 3'000};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"```json\n{\"selected_ids\": [\"P2\", \"P1\"]}\n```"_s, 300, 12)};
        return {404, "{}"};
    });
    QVERIFY(server.start());

    OrchestratorEngine engine;
    engine.setConfig(mockConfig(server.baseUrl()));
    engine.setApiKey(u"test-key"_s);

    bool done = false;
    QString failure;
    OrchestrationResult result;
    QList<int> finishedWorkers;
    connect(&engine, &OrchestratorEngine::workerFinished, this, [&](const WorkerResult &w) { finishedWorkers << w.index; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });

    QVERIFY(engine.start(u"Какво е Mixture-of-Agents?"_s));
    QVERIFY(engine.isBusy());
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QVERIFY(!engine.isBusy());

    QCOMPARE(finishedWorkers.size(), 3);
    QCOMPARE(result.workers.at(0).status, CallStatus::Ok);
    QCOMPARE(result.workers.at(1).status, CallStatus::HttpError);
    QCOMPARE(result.workers.at(1).httpStatus, 500);
    QVERIFY(result.workers.at(1).error.contains(u"upstream exploded"_s));
    QCOMPARE(result.workers.at(2).status, CallStatus::Timeout);
    QVERIFY(result.workers.at(2).latencyMs < 2'500);  // QTimer прекъсва, не чакаме 3 s

    QCOMPARE(result.paragraphs.size(), 2);
    QCOMPARE(result.paragraphs.at(0).model, u"mock/ok"_s);
    // 40-те изходни токена на W1 се разпределят пропорционално (разделителите не се броят)
    const qint64 allocated = result.paragraphs.at(0).tokens + result.paragraphs.at(1).tokens;
    QVERIFY2(allocated >= 38 && allocated <= 40, qPrintable(QString::number(allocated)));
    QVERIFY(!result.paragraphs.at(0).tokensEstimated);
    QCOMPARE(result.judge.method, SelectionMethod::Json);
    QCOMPARE(result.judge.finalOrder, QStringList({u"P2"_s, u"P1"_s}));
    QCOMPARE(result.finalAnswer, u"Вторият факт допълва първия с детайли.\n\nПървият факт е описан подробно тук."_s);
    QVERIFY(result.paragraphs.at(1).selected);
    QCOMPARE(result.paragraphs.at(1).position, 0);

    // Цена: W1 (120 in / 40 out) + Judge (300 / 12); прекъснатият W3 е отбелязан
    QCOMPARE(result.cost.abortedCalls, 1);
    QCOMPARE(result.cost.totalInputTokens, 420);
    QCOMPARE(result.cost.totalOutputTokens, 52);
    QVERIFY(qFuzzyCompare(result.cost.orchestrationUsd, (120 * 0.1 + 40 * 0.4 + 300 * 2.0 + 12 * 10.0) / 1e6));
    QVERIFY(result.cost.baselineOutputTokens > 0);
    QVERIFY(result.cost.baselineMethod.contains(u"Judge"_s));

    // Какво е получил сървърът: Judge с response_format и номерирани абзаци; Authorization хедър
    QJsonObject found;
    for (const QJsonObject &req : server.requests()) {
        if (req.value("model"_L1).toString() == "mock/judge"_L1)
            found = req;
    }
    const QJsonObject judgeRequest = found;
    QCOMPARE(judgeRequest["response_format"_L1]["type"_L1].toString(), u"json_object"_s);
    const QJsonArray messages = judgeRequest.value("messages"_L1).toArray();
    QCOMPARE(messages.at(0)["content"_L1].toString(), Prompts::kJudge.toString());
    QVERIFY(messages.at(1)["content"_L1].toString().contains(u"[P2] (факти) Вторият факт"_s));
    QCOMPARE(judgeRequest.value("max_tokens"_L1).toInt(), 100);
    QVERIFY(!judgeRequest.contains("usage"_L1));  // usage.include се праща само към OpenRouter
    bool sawAuth = false;
    // Имената на хедърите не зависят от регистъра (RFC 9110); Qt ≥ 6.7 ги праща с малки букви.
    for (const QByteArray &h : server.requestHeaders()) {
        const QByteArray lower = h.toLower();
        sawAuth = sawAuth || (lower.contains("authorization: bearer test-key") && lower.contains("x-title: moa tests"));
    }
    QVERIFY(sawAuth);
}

void TestMoa::engine_judgeFailureFallsBack()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/ok"_L1)
            return {200, MockLlmServer::chatCompletion(u"Факт едно с достатъчно дълъг текст.\n\nФакт две с достатъчно дълъг текст."_s, 50, 20)};
        if (model == "mock/fail"_L1)
            return {200, MockLlmServer::chatCompletion(u"Пример с достатъчно дълъг текст за абзац."_s, 50, 10)};
        if (model == "mock/slow"_L1)
            return {401, R"({"error":{"message":"bad key"}})"};
        return {500, R"({"error":{"message":"judge down"}})"};
    });
    QVERIFY(server.start());

    OrchestratorEngine engine;
    engine.setConfig(mockConfig(server.baseUrl()));
    engine.setApiKey(u"k"_s);
    bool done = false;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);

    QCOMPARE(result.judge.status, CallStatus::HttpError);
    QCOMPARE(result.judge.method, SelectionMethod::Fallback);
    QCOMPARE(result.judge.finalOrder, QStringList({u"P1"_s, u"P2"_s, u"P3"_s}));  // естествен ред
    QCOMPARE(result.paragraphs.at(2).role, u"examples"_s);
    QVERIFY(result.finalAnswer.startsWith(u"Факт едно"_s));
    QCOMPARE(result.workers.at(2).status, CallStatus::HttpError);
}

void TestMoa::engine_retryWithoutOptionalParamsOn400()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains("reasoning"_L1) || body.contains("response_format"_L1))
            return {400, R"({"error":{"message":"unsupported parameter"}})"};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 80, 8)};
        return {200, MockLlmServer::chatCompletion(u"Абзац от модел %1 с достатъчно текст."_s.arg(model), 20, 10)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.workers[0].model.extraParams = QJsonObject{{u"reasoning"_s, QJsonObject{{u"effort"_s, u"none"_s}}}};
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    bool done = false;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);

    QCOMPARE(result.workers.at(0).status, CallStatus::Ok);
    QVERIFY(result.workers.at(0).retried);
    QVERIFY(!result.workers.at(1).retried);
    QCOMPARE(result.judge.status, CallStatus::Ok);
    QVERIFY(result.judge.retried);
    QCOMPARE(result.judge.finalOrder, QStringList({u"P1"_s}));
    QList<QJsonObject> judgeRequests;
    for (const QJsonObject &req : server.requests()) {
        if (req.value("model"_L1).toString() == "mock/judge"_L1)
            judgeRequests << req;
    }
    QCOMPARE(judgeRequests.size(), 2);
    QVERIFY(judgeRequests.at(0).contains("temperature"_L1));
    // Повторният опит носи само задължителните полета — без temperature (някои модели я отхвърлят).
    QVERIFY(!judgeRequests.at(1).contains("temperature"_L1));
    QVERIFY(!judgeRequests.at(1).contains("response_format"_L1));
    QCOMPARE(judgeRequests.at(1).value("max_tokens"_L1).toInt(), 100);
}

void TestMoa::engine_concentrateRequestShape()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge"_L1)
            return {200, concentrateCompletion(u"{\"selected_ids\": [\"P2\", \"P1\"]}"_s, 300, 12, 0.0031, false, u"a/mock-judge"_s)};
        if (model == "mock/ok"_L1)
            return {200, concentrateCompletion(u"Първият факт е описан подробно тук.\n\n"
                                               u"Вторият факт допълва първия с детайли."_s,
                                               120, 40, 0.00002, false, u"h1/mock-ok"_s)};
        if (model == "mock/fail"_L1)  // BYOK → цената се оценява по конфигурацията
            return {200, concentrateCompletion(u"Пример с достатъчно дълъг текст за абзац."_s, 100, 20, 0.0, true, u"h2/mock-fail"_s)};
        return {500, R"({"error":{"message":"down"}})"};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.provider.kind = u"concentrate"_s;  // mock сървърът е на 127.0.0.1 → kind е изричен
    cfg.provider.extraParams = QJsonObject{{u"routing"_s, QJsonObject{{u"provider"_s, QJsonObject{{u"sort"_s, u"cost"_s}}}}}};
    cfg.workers[0].model.extraParams = QJsonObject{
        {u"reasoning_effort"_s, u"none"_s},
        {u"routing"_s, QJsonObject{{u"model"_s, QJsonObject{{u"fallbacks"_s, QJsonArray{u"mock/fail"_s}}}}}}};
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"conc-key"_s);
    bool done = false;
    QString failure;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QCOMPARE(result.judge.finalOrder, QStringList({u"P2"_s, u"P1"_s}));

    // Всяка заявка: max_completion_tokens вместо остарелия max_tokens, routing от доставчика,
    // без usage.include (той е само за OpenRouter — Concentrate връща цената винаги).
    QCOMPARE(server.requests().size(), 4);  // 3 workers (W3 → HTTP 500, без повторение) + Judge
    for (const QJsonObject &req : server.requests()) {
        QVERIFY(req.contains("max_completion_tokens"_L1));
        QVERIFY(!req.contains("max_tokens"_L1));
        QVERIFY(!req.contains("usage"_L1));
        QCOMPARE(req["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
    }
    const auto requestFor = [&server](const QString &model) {
        for (const QJsonObject &req : server.requests()) {
            if (req.value("model"_L1).toString() == model)
                return req;
        }
        return QJsonObject();
    };
    const QJsonObject w1 = requestFor(u"mock/ok"_s);
    QCOMPARE(w1.value("reasoning_effort"_L1).toString(), u"none"_s);
    QCOMPARE(w1["routing"_L1]["model"_L1]["fallbacks"_L1][0].toString(), u"mock/fail"_s);  // слети, не заменени
    QCOMPARE(w1["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
    QCOMPARE(w1.value("temperature"_L1).toDouble(), 0.4);
    const QJsonObject judge = requestFor(u"mock/judge"_s);
    QCOMPARE(judge.value("max_completion_tokens"_L1).toInt(), 100);
    QCOMPARE(judge["response_format"_L1]["type"_L1].toString(), u"json_object"_s);

    // Цена: от cost.total, ако е отчетена; при BYOK — токени × цена от конфигурацията
    const CostReport &cost = result.cost;
    QCOMPARE(cost.lines.size(), 4);
    QVERIFY(cost.lines.at(0).providerBilled);
    QCOMPARE(cost.lines.at(0).costUsd, 0.00002);
    QVERIFY(!cost.lines.at(1).providerBilled);
    QCOMPARE(cost.lines.at(1).costUsd, (100 * 0.1 + 20 * 0.4) / 1e6);
    QCOMPARE(cost.lines.at(3).label, u"Judge"_s);
    QVERIFY(cost.lines.at(3).providerBilled);
    QCOMPARE(cost.lines.at(3).costUsd, 0.0031);

    bool sawHeaders = false;
    for (const QByteArray &h : server.requestHeaders()) {
        const QByteArray lower = h.toLower();  // виж engine_happyPathWithFailures
        sawHeaders = sawHeaders || (lower.contains("authorization: bearer conc-key") && lower.contains("moaorchestrator/"));
    }
    QVERIFY(sawHeaders);
}

void TestMoa::engine_webSearchOpenRouter()
{
    // Едно търсене (OpenRouter: web плъгинът в Chat Completions, моделът на W1 · факти) → фактите, без
    // адресите, отиват при трите worker-а и Judge; източниците са тези на търсенето.
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains("plugins"_L1)) {  // стъпката „Търсене“
            const QByteArray reply = MockLlmServer::chatCompletion(
                u"- Жребият за Евро 2028 беше на 6 декември 2026 г. [UEFA — жребий](https://www.uefa.com/euro2028/draw/).\n"
                u"- България е в група C със Словения и Исландия [БНР](https://bnr.bg/sport/euro2028)."_s,
                700, 90);
            return {200, MockLlmServer::withCitations(reply, {{u"https://www.uefa.com/euro2028/draw/"_s, u"UEFA — жребий"_s},
                                                                {u"https://www.uefa.com"_s, u"UEFA"_s},
                                                                {u"https://bnr.bg/sport/euro2028"_s, u"БНР"_s}})};
        }
        if (model == "mock/ok"_L1)
            return {200, MockLlmServer::chatCompletion(u"Жребият за Евро 2028 беше на 6 декември 2026 г.\n\n"
                                                       u"България е в група C със Словения и Исландия."_s,
                                                       900, 60)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\", \"P3\"]}"_s, 400, 12)};
        return {200, MockLlmServer::chatCompletion(u"Пример от модел %1 с достатъчно дълъг текст."_s.arg(model), 60, 20)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());  // web_search от вградената конфигурация (OpenRouter)
    cfg.orchestration.workerTimeoutMs = 3'000;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    QString searchModel;
    QList<bool> grounded(3, false);
    QStringList log;
    bool done = false;
    QString failure;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::searchStarted, this, [&searchModel](const QString &m) { searchModel = m; });
    connect(&engine, &OrchestratorEngine::workerStarted, this,
            [&grounded](int index, const QString &, bool withFacts) { grounded[index] = withFacts; });
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });

    QVERIFY(engine.start(u"Кога е жребият за Евро 2028?"_s, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));

    // Ред: първо търсенето (единствената заявка с plugins), после 3 worker-а, накрая Judge.
    QCOMPARE(server.requests().size(), 5);
    for (const QByteArray &path : server.requestPaths())  // OpenRouter: всичко през Chat Completions
        QCOMPARE(path, QByteArray("/v1/chat/completions"));
    const QJsonObject searchRequest = server.requests().at(0);
    QCOMPARE(searchModel, u"mock/ok"_s);
    QCOMPARE(searchRequest.value("model"_L1).toString(), u"mock/ok"_s);
    QCOMPARE(searchRequest["plugins"_L1][0]["id"_L1].toString(), u"web"_s);
    QCOMPARE(searchRequest["plugins"_L1][0]["max_results"_L1].toInt(), 3);
    QCOMPARE(searchRequest.value("max_tokens"_L1).toInt(), cfg.webSearch.maxTokens);
    QVERIFY(qFuzzyCompare(searchRequest.value("temperature"_L1).toDouble(), 0.2));
    const QJsonArray searchMessages = searchRequest.value("messages"_L1).toArray();
    QCOMPARE(searchMessages.size(), 1);  // без системен промпт: дословните промптове са за worker-ите
    QVERIFY(userMessage(searchRequest).contains(u"Задача: потърси в интернет"_s));
    QVERIFY(userMessage(searchRequest).endsWith(u"Въпрос:\nКога е жребият за Евро 2028?"_s));
    for (qsizetype i = 1; i < server.requests().size(); ++i)
        QVERIFY(!server.requests().at(i).contains("plugins"_L1));

    // Worker-ите: всеки със своя дословен промпт и едно и също съобщение с фактите (без адресите).
    const QHash<QString, QString> promptFor{{u"mock/ok"_s, Prompts::kWorkerFacts.toString()},
                                            {u"mock/fail"_s, Prompts::kWorkerExamples.toString()},
                                            {u"mock/slow"_s, Prompts::kWorkerRisks.toString()}};
    QString workerInput;
    for (qsizetype i = 1; i <= 3; ++i) {
        const QJsonObject &req = server.requests().at(i);
        QCOMPARE(req["messages"_L1][0]["content"_L1].toString(), promptFor.value(req.value("model"_L1).toString()));
        const QString user = userMessage(req);
        QVERIFY2(user.contains(u"Факти от търсене в интернет, направено днес за този въпрос:\n"
                               u"- Жребият за Евро 2028 беше на 6 декември 2026 г. [UEFA — жребий]."_s),
                 qPrintable(user));
        QVERIFY(!user.contains(u"https://"_s));
        QVERIFY(user.contains(u"Служебна бележка"_s) && user.contains(u"mock/judge"_s));
        QVERIFY(user.endsWith(u"\n\nВъпрос:\nКога е жребият за Евро 2028?"_s));
        QVERIFY(req.contains("temperature"_L1));  // останалите параметри се запазват
        if (workerInput.isEmpty())
            workerInput = user;
        QCOMPARE(user, workerInput);
    }
    QVERIFY(grounded.at(0) && grounded.at(1) && grounded.at(2));

    // Judge вижда фактите и правилото да изхвърли противоречащите им абзаци.
    const QJsonObject judgeRequest = server.requests().at(4);
    QCOMPARE(judgeRequest.value("model"_L1).toString(), u"mock/judge"_s);
    const QString judgeUser = userMessage(judgeRequest);
    QVERIFY2(judgeUser.contains(u"Факти от търсене в интернет, направено днес"_s), qPrintable(judgeUser));
    QVERIFY(judgeUser.contains(u"изключи абзаците, които им противоречат"_s));
    QVERIFY(judgeUser.contains(u"[P2] (факти) България"_s));
    QVERIFY(judgeUser.contains(u"[P3] (примери) Пример"_s));

    QVERIFY(result.webSearch);
    QVERIFY(result.searched);
    QCOMPARE(result.search.status, CallStatus::Ok);
    QVERIFY(result.search.searched && result.search.used);
    QCOMPARE(result.search.searchCount, -1);  // Chat Completions не отчита броя
    for (const WorkerResult &w : std::as_const(result.workers))
        QVERIFY(w.grounded);
    for (const Paragraph &p : std::as_const(result.paragraphs))
        QVERIFY(p.webGrounded);
    // Източниците: цитираните от търсенето, без голата начална страница и без повторения.
    QCOMPARE(result.sources.size(), 2);
    QCOMPARE(result.sources.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(result.sources.at(0).title, u"UEFA — жребий"_s);
    QCOMPARE(result.sources.at(1).title, u"БНР"_s);

    // Цена: отделен ред „Търсене“ (токени + $0.007, доставчикът не е отчел сума); worker-ите не търсят.
    QCOMPARE(result.cost.lines.size(), 5);
    QCOMPARE(result.cost.lines.at(0).label, u"Търсене"_s);
    QCOMPARE(result.cost.lines.at(0).model, u"mock/ok"_s);
    QVERIFY(qFuzzyCompare(result.cost.lines.at(0).costUsd, (700 * 0.1 + 90 * 0.4) / 1e6 + 0.007));
    QVERIFY(result.cost.lines.at(1).label.startsWith(u"W1"_s));
    QVERIFY(qFuzzyCompare(result.cost.lines.at(1).costUsd, (900 * 0.1 + 60 * 0.4) / 1e6));
    QCOMPARE(result.cost.lines.at(4).label, u"Judge"_s);
    QVERIFY(qFuzzyCompare(result.cost.webSearchUsd, 0.007));  // и директният отговор би търсил веднъж
    QVERIFY(result.cost.comparable);
    const QString joined = log.join(u'\n');
    QVERIFY2(joined.contains(u"▶ Търсене в интернет: mock/ok (Chat Completions"_s), qPrintable(joined));
    QVERIFY(joined.contains(u"2 източника → фактите отиват при worker-ите и Judge"_s));
    QVERIFY(joined.contains(u"· с фактите от търсенето"_s));

    // Без търсене: 4 заявки, нито plugins, нито факти, нито източници, нито ред „Търсене“.
    const qsizetype before = server.requests().size();
    done = false;
    QVERIFY(engine.start(u"Кога е жребият за Евро 2028?"_s, false));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QCOMPARE(server.requests().size(), before + 4);
    for (qsizetype i = before; i < server.requests().size(); ++i) {
        QVERIFY(!server.requests().at(i).contains("plugins"_L1));
        QVERIFY(!userMessage(server.requests().at(i)).contains(u"търсене в интернет"_s));
    }
    QVERIFY(!result.webSearch);
    QVERIFY(!result.searched);
    QCOMPARE(result.search.status, CallStatus::Skipped);
    QVERIFY(result.sources.isEmpty());
    QCOMPARE(result.cost.lines.size(), 4);
    QCOMPARE(result.cost.webSearchUsd, 0.0);
    QVERIFY(qFuzzyCompare(result.cost.lines.at(0).costUsd, (900 * 0.1 + 60 * 0.4) / 1e6));
}

// Concentrate с търсене — както в шаблона (Responses API, reasoning_effort, routing).
static AppConfig concentrateSearchConfig(const AppConfig &base)
{
    AppConfig cfg = base;
    cfg.provider.kind = u"concentrate"_s;  // mock сървърът е на 127.0.0.1 → kind е изричен
    cfg.provider.extraParams = QJsonObject{{u"routing"_s, QJsonObject{{u"provider"_s, QJsonObject{{u"sort"_s, u"cost"_s}}}}}};
    cfg.workers[0].model.extraParams = QJsonObject{{u"reasoning_effort"_s, u"none"_s}};
    cfg.webSearch.api = AppConfig::defaultWebSearchApi(AppConfig::ProviderKind::Concentrate);
    cfg.webSearch.params = AppConfig::defaultWebSearchParams(AppConfig::ProviderKind::Concentrate);
    cfg.orchestration.workerTimeoutMs = 3'000;
    return cfg;
}

void TestMoa::engine_webSearchConcentrateResponses()
{
    // Concentrate: търсенето е POST /v1/responses с инструмента web_search; worker-ите и Judge — Chat
    // Completions без инструменти, но с фактите.
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains("input"_L1)) {  // стъпката „Търсене“: посетените страници са в web_search_call
            return {200, MockLlmServer::responsesReply(
                             u"- Жребият за Евро 2028 беше на 6 декември 2026 г.\n"
                             u"- България е в група C със Словения и Исландия."_s,
                             1800, 70, 1,
                             {u"https://www.uefa.com/euro2028/draw/"_s, u"https://www.uefa.com/"_s,
                              u"https://www.facebook.com/uefa/posts/1"_s, u"https://bnr.bg/sport/euro2028"_s},
                             0.0011, u"alibaba/"_s + model)};
        }
        if (model == "mock/judge"_L1)
            return {200, concentrateCompletion(u"{\"selected_ids\": [\"P2\", \"P3\"]}"_s, 500, 12, 0.0031, false, u"a/judge"_s)};
        if (model == "mock/ok"_L1)
            return {200, concentrateCompletion(u"Жребият за Евро 2028 беше на 6 декември 2026 г.\n\n"
                                               u"България е в група C със Словения и Исландия."_s,
                                               900, 60, 0.00002, false, u"h/mock-ok"_s)};
        return {200, concentrateCompletion(u"Пример от модел %1 с достатъчно дълъг текст."_s.arg(model), 60, 20, 0.00001,
                                           false, u"h/"_s + model)};
    });
    QVERIFY(server.start());

    const AppConfig cfg = concentrateSearchConfig(mockConfig(server.baseUrl()));
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    QStringList log;
    bool done = false;
    QString failure;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });
    QVERIFY(engine.start(u"Кога е жребият за Евро 2028?"_s, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));

    QCOMPARE(server.requests().size(), 5);
    QCOMPARE(server.requestPaths().at(0), QByteArray("/v1/responses"));
    const QJsonObject search = server.requests().at(0);
    QCOMPARE(search.value("model"_L1).toString(), u"mock/ok"_s);  // моделът на W1 · факти
    QVERIFY(!search.contains("instructions"_L1));                  // дословните промптове са само за worker-ите
    QVERIFY(!search.contains("messages"_L1));
    const QString input = search.value("input"_L1).toString();
    QVERIFY2(input.startsWith(u"Днешна дата: "_s) && input.contains(u"Не отговаряй на въпроса"_s), qPrintable(input));
    QVERIFY(input.endsWith(u"Въпрос:\nКога е жребият за Евро 2028?"_s));
    QCOMPARE(search["tools"_L1][0]["type"_L1].toString(), u"web_search"_s);
    QCOMPARE(search["tools"_L1][0]["search_context_size"_L1].toString(), u"medium"_s);
    QCOMPARE(search.value("tool_choice"_L1).toString(), u"required"_s);
    QCOMPARE(search.value("max_output_tokens"_L1).toInt(), cfg.webSearch.maxTokens);
    QVERIFY(qFuzzyCompare(search.value("temperature"_L1).toDouble(), 0.2));
    QCOMPARE(search["reasoning"_L1]["effort"_L1].toString(), u"none"_s);
    QCOMPARE(search["routing"_L1]["provider"_L1]["sort"_L1].toString(), u"cost"_s);
    QVERIFY(!search.contains("max_completion_tokens"_L1));
    QVERIFY(!search.contains("reasoning_effort"_L1));
    for (qsizetype i = 1; i < server.requests().size(); ++i) {
        const QJsonObject &req = server.requests().at(i);
        QCOMPARE(server.requestPaths().at(i), QByteArray("/v1/chat/completions"));
        QVERIFY(!req.contains("tools"_L1) && !req.contains("web_search_options"_L1));
        QVERIFY(req.contains("max_completion_tokens"_L1));
        QVERIFY2(userMessage(req).contains(u"Факти от търсене в интернет"_s), qPrintable(userMessage(req)));
        if (req.value("model"_L1).toString() == "mock/ok"_L1)  // W1 пише със своя промпт, не с този на търсенето
            QCOMPARE(req["messages"_L1][0]["content"_L1].toString(), Prompts::kWorkerFacts.toString());
    }

    const SearchResult &s = result.search;
    QCOMPARE(s.status, CallStatus::Ok);
    QVERIFY(s.searched && s.used && !s.retried);
    QCOMPARE(s.searchCount, 1);
    QCOMPARE(s.consulted.size(), 4);
    // Без цитати в текста: посетените, но без голата начална страница и без социалните мрежи.
    QCOMPARE(s.sources.size(), 2);
    QCOMPARE(s.sources.at(0).url, u"https://www.uefa.com/euro2028/draw/"_s);
    QCOMPARE(s.sources.at(1).url, u"https://bnr.bg/sport/euro2028"_s);
    QVERIFY(result.searched);
    QCOMPARE(result.sources.size(), 2);
    for (const WorkerResult &w : std::as_const(result.workers))
        QVERIFY(w.grounded);

    // Цена: cost.total на търсенето вече включва търсенето; базовата линия също търси веднъж.
    QCOMPARE(result.cost.lines.size(), 5);
    QCOMPARE(result.cost.lines.at(0).label, u"Търсене"_s);
    QVERIFY(result.cost.lines.at(0).providerBilled);
    QCOMPARE(result.cost.lines.at(0).costUsd, 0.0011);
    QCOMPARE(result.cost.lines.at(0).inputTokens, 1800);
    QCOMPARE(result.cost.lines.at(1).costUsd, 0.00002);
    QVERIFY(qFuzzyCompare(result.cost.webSearchUsd, 0.007));
    const QString joined = log.join(u'\n');
    QVERIFY2(joined.contains(u"▶ Търсене в интернет: mock/ok (Responses API"_s), qPrintable(joined));
    QVERIFY2(joined.contains(u" · 1 търсене · 2 източника"_s), qPrintable(joined));
}

void TestMoa::engine_webSearchConcentrateNotPerformed()
{
    // Моделът не е потърсил (tool_usage.web_search.num_requests = 0): текстът му е по памет → не стига до
    // worker-ите и Judge; без източници, без цена за търсене и без търсене в базовата линия.
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains("input"_L1))  // без "cost" → цената се оценява по конфигурацията
            return {200, MockLlmServer::responsesReply(
                             u"- Жребият за Евро 2028 е на 2 декември 2025 г. [UEFA](https://www.uefa.com/euro2028/)"_s,
                             300, 25, 0)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\"]}"_s, 400, 10)};
        return {200, MockLlmServer::chatCompletion(u"Пример от модел %1 с достатъчно дълъг текст."_s.arg(model), 60, 20)};
    });
    QVERIFY(server.start());

    OrchestratorEngine engine;
    engine.setConfig(concentrateSearchConfig(mockConfig(server.baseUrl())));
    engine.setApiKey(u"k"_s);
    QStringList log;
    bool done = false;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    QVERIFY(engine.start(u"Кога е жребият за Евро 2028?"_s, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);

    QCOMPARE(server.requests().size(), 5);
    const SearchResult &s = result.search;
    QCOMPARE(s.status, CallStatus::Ok);
    QCOMPARE(s.searchCount, 0);
    QVERIFY(!s.searched && !s.used);
    QVERIFY(s.sources.isEmpty());
    QVERIFY(result.webSearch);  // поискано и изпратено...
    QVERIFY(!result.searched);  // ...но не направено
    for (qsizetype i = 1; i < server.requests().size(); ++i) {
        const QString user = userMessage(server.requests().at(i));
        QVERIFY2(!user.contains(u"Факти от търсене"_s), qPrintable(user));
        QVERIFY(!user.contains(u"2 декември 2025"_s));
    }
    for (const WorkerResult &w : std::as_const(result.workers))
        QVERIFY(!w.grounded);
    QVERIFY(!result.paragraphs.at(0).webGrounded);
    QVERIFY(result.sources.isEmpty());
    // Редът „Търсене“ остава (токените са платени), но без $0.007.
    QCOMPARE(result.cost.lines.size(), 5);
    QCOMPARE(result.cost.lines.at(0).label, u"Търсене"_s);
    QVERIFY(!result.cost.lines.at(0).providerBilled);
    QVERIFY(qFuzzyCompare(result.cost.lines.at(0).costUsd, (300 * 0.1 + 25 * 0.4) / 1e6));
    QCOMPARE(result.cost.webSearchUsd, 0.0);
    QVERIFY2(log.join(u'\n').contains(u"моделът не потърси в интернет"_s), qPrintable(log.join(u'\n')));
}

void TestMoa::engine_webSearchConcentrateFallbacks()
{
    QString rejectKey = u"tool_choice"_s;  // поле, заради което mock сървърът връща HTTP 400
    MockLlmServer server([&rejectKey](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains(rejectKey))
            return {400, R"({"error":{"message":"unsupported parameter"}})"};
        if (body.contains("input"_L1))
            return {200, MockLlmServer::responsesReply(u"- Факт от търсенето [Пример](https://example.org/fact)."_s, 900, 30, 1,
                                                       {u"https://example.org/fact"_s}, 0.0009)};
        if (model == "mock/judge"_L1)
            return {200, concentrateCompletion(u"{\"selected_ids\": [\"P1\", \"P2\"]}"_s, 300, 10, 0.003, false, u"a/judge"_s)};
        return {200, concentrateCompletion(u"Отговор от %1 с достатъчно дълъг текст."_s.arg(model), 80, 20, 0.00001,
                                           false, u"h/"_s + model)};
    });
    QVERIFY(server.start());

    OrchestratorEngine engine;
    engine.setConfig(concentrateSearchConfig(mockConfig(server.baseUrl())));
    engine.setApiKey(u"k"_s);
    bool done = false;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    const auto searchRequests = [&server](qsizetype from) {
        QList<qsizetype> indexes;
        for (qsizetype i = from; i < server.requests().size(); ++i) {
            if (server.requestPaths().at(i) == QByteArray("/v1/responses"))
                indexes << i;
        }
        return indexes;
    };

    // 1) HTTP 400 заради принудителното търсене → вторият вариант: пак /responses и пак с търсене.
    QVERIFY(engine.start(u"Въпрос"_s, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QCOMPARE(server.requests().size(), 6);  // 2 × търсене + 3 worker-а + Judge
    QCOMPARE(searchRequests(0), (QList<qsizetype>{0, 1}));  // търсенето е преди worker-ите
    const QJsonObject lighter = server.requests().at(1);
    QCOMPARE(lighter["tools"_L1][0]["type"_L1].toString(), u"web_search"_s);
    for (const char *dropped : {"tool_choice", "temperature", "max_tool_calls", "include"})
        QVERIFY2(!lighter.contains(QLatin1StringView(dropped)), dropped);
    QCOMPARE(lighter["reasoning"_L1]["effort"_L1].toString(), u"none"_s);  // останалото се запазва
    QVERIFY(lighter.value("input"_L1).toString().contains(u"Задача: потърси в интернет"_s));
    QVERIFY(result.search.retried);
    QVERIFY(result.search.used);
    QCOMPARE(result.sources.size(), 1);  // връзката от текста на търсенето
    QCOMPARE(result.sources.at(0).title, u"Пример"_s);
    for (qsizetype i = 2; i < server.requests().size(); ++i)
        QVERIFY(userMessage(server.requests().at(i)).contains(u"- Факт от търсенето [Пример]."_s));
    QVERIFY(qFuzzyCompare(result.cost.webSearchUsd, 0.007));

    // 2) Моделът изобщо не приема търсене (HTTP 400 при "tools") → няма вариант без търсене (фактите „по
    //    памет“ биха изглеждали като намерени): worker-ите отговарят без факти, цената е без търсене.
    rejectKey = u"tools"_s;
    const qsizetype before = server.requests().size();
    done = false;
    QVERIFY(engine.start(u"Въпрос"_s, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QCOMPARE(searchRequests(before).size(), 2);
    QCOMPARE(server.requests().size(), before + 2 + 4);
    for (qsizetype i = before + 2; i < server.requests().size(); ++i) {
        QCOMPARE(server.requestPaths().at(i), QByteArray("/v1/chat/completions"));
        const QString user = userMessage(server.requests().at(i));
        QVERIFY(!user.contains(u"Факти от търсене"_s));
        QVERIFY(user.startsWith(u"Днешна дата: "_s));
    }
    const SearchResult &s = result.search;
    QCOMPARE(s.status, CallStatus::HttpError);
    QCOMPARE(s.httpStatus, 400);
    QVERIFY(s.retried);
    QVERIFY(!s.searched && !s.used);
    QVERIFY(!result.searched);
    QVERIFY(result.sources.isEmpty());
    QCOMPARE(result.workers.at(0).status, CallStatus::Ok);
    QVERIFY(!result.workers.at(0).grounded);
    QCOMPARE(result.cost.lines.at(0).label, u"Търсене"_s);
    QCOMPARE(result.cost.lines.at(0).costUsd, 0.0);  // HTTP 400 — не е стигнало до модела
    QCOMPARE(result.cost.webSearchUsd, 0.0);         // никой не е търсил → и базовата линия не
}

void TestMoa::engine_conversationHistory()
{
    // Продължение на разговора: последните kHistoryTurns хода стигат до търсенето, worker-ите и Judge,
    // по-старите — не. Директният отговор (базовата линия) също би получил разговора.
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (body.contains("plugins"_L1))
            return {200, MockLlmServer::chatCompletion(
                             u"- България игра в квалификациите през 2026 г. [БФС](https://bfunion.bg/news/1)"_s, 500, 40)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 600, 8)};
        return {200, MockLlmServer::chatCompletion(u"Отговор от модел %1 с достатъчно дълъг текст."_s.arg(model), 80, 20)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.orchestration.workerTimeoutMs = 3'000;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    QStringList log;
    bool done = false;
    QString failure;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });

    QList<ConversationTurn> history;
    for (int i = 1; i <= OrchestratorEngine::kHistoryTurns + 1; ++i)
        history << ConversationTurn{u"Стар въпрос %1"_s.arg(i), u"Стар отговор %1"_s.arg(i)};
    const QString question = u"Напротив, България вече играе в квалификациите."_s;
    QVERIFY(engine.start(question, true, history));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QCOMPARE(result.historyTurns, OrchestratorEngine::kHistoryTurns);
    QCOMPARE(result.question, question);
    QCOMPARE(server.requests().size(), 5);  // търсене + 3 worker-а + Judge — всички с разговора
    for (const QJsonObject &req : server.requests()) {
        const QString user = userMessage(req);
        QVERIFY2(user.contains(u"Разговорът досега (най-старото първо):"_s), qPrintable(user));
        QVERIFY(!user.contains(u"Стар въпрос 1"_s));
        QVERIFY(user.contains(u"Потребител: Стар въпрос 2\nАсистент: Стар отговор 2"_s));
        QVERIFY(user.contains(u"Потребител: Стар въпрос 4\nАсистент: Стар отговор 4"_s));
        QVERIFY(user.contains(u"продължение на разговора"_s));
        QVERIFY(user.contains(question));
    }
    QVERIFY2(log.join(u'\n').contains(u"продължение на разговора (3 предишни въпроса в контекста)"_s),
             qPrintable(log.join(u'\n')));
    const qint64 baselineWithHistory = result.cost.baselineInputTokens;

    // Нов разговор: същият въпрос без история — нищо от стария разговор и по-малък вход за директния отговор.
    const qsizetype before = server.requests().size();
    done = false;
    QVERIFY(engine.start(question, true));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QCOMPARE(result.historyTurns, 0);
    QCOMPARE(server.requests().size(), before + 5);
    for (qsizetype i = before; i < server.requests().size(); ++i) {
        const QString user = userMessage(server.requests().at(i));
        QVERIFY(!user.contains(u"Разговорът досега"_s));
        QVERIFY(!user.contains(u"Стар въпрос"_s));
    }
    QVERIFY2(baselineWithHistory > result.cost.baselineInputTokens,
             qPrintable(u"%1 срещу %2"_s.arg(baselineWithHistory).arg(result.cost.baselineInputTokens)));
}

void TestMoa::engine_judgeRejectsAll()
{
    QString judgeReply = u"{\"selected_ids\": []}"_s;
    MockLlmServer server([&judgeReply](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(judgeReply, 400, 9)};
        return {200, MockLlmServer::chatCompletion(u"България не участва в квалификациите (%1)."_s.arg(model), 60, 20)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.orchestration.workerTimeoutMs = 3'000;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    bool done = false;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    QVERIFY(engine.start(u"В коя група е България за Евро 2028?"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);

    // {"selected_ids": []} е отговор, не грешка: няма резервен „всички абзаци“.
    QCOMPARE(result.judge.status, CallStatus::Ok);
    QCOMPARE(result.judge.method, SelectionMethod::Rejected);
    QVERIFY(result.judge.finalOrder.isEmpty());
    QVERIFY(result.finalAnswer.isEmpty());
    QCOMPARE(result.paragraphs.size(), 3);
    for (const Paragraph &p : std::as_const(result.paragraphs))
        QVERIFY(!p.selected);
    QVERIFY(!result.cost.comparable);
    QVERIFY(result.cost.orchestrationUsd > 0.0);  // платеното се отчита
    QVERIFY(result.judge.requestPreview.startsWith(u"Днешна дата: "_s));
    QVERIFY(result.judge.requestPreview.contains(u"{\"selected_ids\": []}"_s));

    // Само несъществуващи ID-та не е отхвърляне, а невалиден отговор → резервният ред.
    judgeReply = u"{\"selected_ids\": [\"P9\"]}"_s;
    done = false;
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QCOMPARE(result.judge.method, SelectionMethod::Fallback);
    QCOMPARE(result.judge.finalOrder, QStringList({u"P1"_s, u"P2"_s, u"P3"_s}));
    QVERIFY(result.cost.comparable);
}

// Отговор на Decisions API (OpenRouter POST /api/v1/decisions) по документацията му.
static QByteArray decisionsReply(const QJsonObject &answers, int inputTokens, double costUsd)
{
    const QJsonObject root{
        {u"id"_s, u"gen-dec-1"_s},
        {u"model"_s, u"google/gemini-decision-2-20261215"_s},
        {u"provider"_s, u"Google AI Studio"_s},
        {u"answers"_s, answers},
        {u"usage"_s, QJsonObject{{u"input_tokens"_s, inputTokens}, {u"output_tokens"_s, 0}, {u"cost"_s, costUsd}}},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static QJsonObject noul(double p)
{
    return QJsonObject{{u"type"_s, u"noul"_s}, {u"noul"_s, p}, {u"confidence"_s, qMax(p, 1.0 - p)}};
}

void TestMoa::decisionSelection()
{
    const QStringList ids{u"P1"_s, u"P2"_s, u"P3"_s};
    const auto json = [](const QJsonObject &o) { return QString::fromUtf8(QJsonDocument(o).toJson()); };

    // Абзаци: остават тези с вероятност ≥ прага, в естествения ред (не по вероятност).
    JudgeParseResult r = OrchestratorEngine::parseDecisionSelection(
        json({{u"P3"_s, noul(0.95)}, {u"P1"_s, noul(0.6)}, {u"P2"_s, noul(0.49)}}), ids, false, 0.5);
    QCOMPARE(r.method, SelectionMethod::Decisions);
    QCOMPARE(r.ids, (QStringList{u"P1"_s, u"P3"_s}));
    r = OrchestratorEngine::parseDecisionSelection(json({{u"P1"_s, noul(0.6)}, {u"P3"_s, noul(0.95)}}), ids, false, 0.8);
    QCOMPARE(r.ids, QStringList{u"P3"_s});  // прагът е от конфигурацията

    // Никой над прага: празен избор, но отговор (→ „няма надежден отговор“).
    r = OrchestratorEngine::parseDecisionSelection(json({{u"P1"_s, noul(0.1)}, {u"P2"_s, noul(0.2)}}), ids, false, 0.5);
    QCOMPARE(r.method, SelectionMethod::Decisions);
    QVERIFY(r.ids.isEmpty());

    // Отказ или липсващ ключ не е „не“: абзацът не се взема, а без нито един отговор — резервата.
    const QJsonObject refusal{{u"type"_s, u"refusal"_s}};
    r = OrchestratorEngine::parseDecisionSelection(json({{u"P1"_s, refusal}, {u"P2"_s, noul(0.9)}}), ids, false, 0.5);
    QCOMPARE(r.ids, QStringList{u"P2"_s});
    r = OrchestratorEngine::parseDecisionSelection(json({{u"P1"_s, refusal}, {u"P2"_s, refusal}}), ids, false, 0.5);
    QCOMPARE(r.method, SelectionMethod::None);
    r = OrchestratorEngine::parseDecisionSelection(u"не е JSON"_s, ids, false, 0.5);
    QCOMPARE(r.method, SelectionMethod::None);

    // Цели отговори: печелившият ключ на "choice"; непознат ключ и отказ → резервата.
    const auto choice = [](const QString &key) {
        return QJsonObject{{u"best"_s, QJsonObject{{u"type"_s, u"choice"_s}, {u"choice"_s, key},
                                                   {u"probabilities"_s, QJsonObject{{key, 0.8}}}}}};
    };
    r = OrchestratorEngine::parseDecisionSelection(json(choice(u"P2"_s)), ids, true, 0.5);
    QCOMPARE(r.method, SelectionMethod::Decisions);
    QCOMPARE(r.ids, QStringList{u"P2"_s});
    r = OrchestratorEngine::parseDecisionSelection(json(choice(u"P7"_s)), ids, true, 0.5);
    QCOMPARE(r.method, SelectionMethod::None);
    QCOMPARE(r.unknownIds, QStringList{u"P7"_s});
    r = OrchestratorEngine::parseDecisionSelection(json({{u"best"_s, refusal}}), ids, true, 0.5);
    QCOMPARE(r.method, SelectionMethod::None);

    // Въпросите: абзаци — по един noul с criteria true/false; цели отговори — един choice с P1…Pn.
    QList<Paragraph> paragraphs;
    for (const QString &id : ids) {
        Paragraph p;
        p.id = id;
        p.role = u"facts"_s;
        p.text = u"Текст на абзаца "_s + id;
        paragraphs << p;
    }
    const QJsonObject perParagraph = OrchestratorEngine::buildDecisionsJudgeQuestions(paragraphs, false, true, false);
    QCOMPARE(perParagraph.keys(), ids);
    QCOMPARE(perParagraph["P2"_L1]["type"_L1].toString(), u"noul"_s);
    QVERIFY(perParagraph["P2"_L1]["instructions"_L1].toString().contains(u"[P2]"_s));
    QVERIFY(perParagraph["P2"_L1]["criteria"_L1]["true"_L1].toString().contains(u"фактите от търсенето"_s));
    QVERIFY(!perParagraph["P2"_L1]["criteria"_L1]["false"_L1].toString().isEmpty());
    const QJsonObject best = OrchestratorEngine::buildDecisionsJudgeQuestions(paragraphs, true, false, true);
    QCOMPARE(best.keys(), QStringList{u"best"_s});
    QCOMPARE(best["best"_L1]["type"_L1].toString(), u"choice"_s);
    QCOMPARE(best["best"_L1]["criteria"_L1].toObject().keys(), ids);
    QVERIFY(best["best"_L1]["instructions"_L1].toString().contains(u"подробен"_s));

    // Тялото: model, state, questions — без messages и max_tokens.
    ModelSpec model = spec(u"google/gemini-decision-2"_s, 0.1, 0.0);
    model.api = u"decisions"_s;
    const QJsonObject body = OrchestratorEngine::buildDecisionsJudgeBody(model, u"състояние"_s, best);
    QCOMPARE(body.keys(), (QStringList{u"model"_s, u"questions"_s, u"state"_s}));
}

void TestMoa::config_decisionJudgeMigration()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(u"models_config.json"_s);

    // Файл отпреди Decision съдиите: свои judge_options без Gemini Decision 2 и без ревизия.
    AppConfig old = AppConfig::builtInDefaults();
    old.judgeOptions.removeLast();
    QString error;
    QVERIFY2(old.saveFile(path, &error), qPrintable(error));
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        root.remove(u"judge_options_revision"_s);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QJsonDocument(root).toJson());
    }

    AppConfig loaded;
    QVERIFY2(AppConfig::loadFile(path, &loaded, &error), qPrintable(error));
    QCOMPARE(loaded.judgeOptions.size(), 5);
    QCOMPARE(loaded.judgeOptions.constLast().model.id, u"google/gemini-decision-2"_s);
    QVERIFY(loaded.judgeOptions.constLast().model.isDecisionModel());

    // Записан веднъж с ревизия 2: изтрит от потребителя вариант не се връща.
    loaded.judgeOptions.removeLast();
    QVERIFY2(loaded.saveFile(path, &error), qPrintable(error));
    AppConfig again;
    QVERIFY2(AppConfig::loadFile(path, &again, &error), qPrintable(error));
    QCOMPARE(again.judgeOptions.size(), 4);

    // Полетата "api" и "decision_threshold" оцеляват при запис и четене; базовата линия е чат модел.
    QVERIFY(again.pinJudge(u"anthropic/claude-sonnet-5"_s));
    QCOMPARE(again.baselineModel().id, u"anthropic/claude-sonnet-5"_s);
    AppConfig defaults = AppConfig::builtInDefaults();
    defaults.judgeOptions.last().model.decisionThreshold = 0.7;
    QVERIFY(defaults.pinJudge(u"google/gemini-decision-2"_s));
    QVERIFY2(defaults.saveFile(path, &error), qPrintable(error));
    QVERIFY2(AppConfig::loadFile(path, &again, &error), qPrintable(error));
    QVERIFY(again.judge.isDecisionModel());
    QCOMPARE(again.judge.decisionThreshold, 0.7);
    QCOMPARE(again.baselineModel().id, u"anthropic/claude-sonnet-5"_s);
}

void TestMoa::engine_decisionJudgeParagraphs()
{
    QJsonObject answers{{u"P1"_s, noul(0.91)}, {u"P2"_s, noul(0.12)}, {u"P3"_s, noul(0.77)}};
    int decisionStatus = 200;
    MockLlmServer server([&](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.contains("questions"_L1))
            return {decisionStatus, decisionStatus == 200 ? decisionsReply(answers, 640, 0.000064)
                                                          : QByteArray(R"({"error":{"message":"bad question"}})")};
        const QString model = body.value("model"_L1).toString();
        return {200, MockLlmServer::chatCompletion(u"Отговорът на %1 е един достатъчно дълъг абзац с факти."_s.arg(model),
                                                   60, 20)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.workers[0].model = spec(u"mock/a"_s, 0.1, 0.4);
    cfg.workers[1].model = spec(u"mock/b"_s, 0.1, 0.4);
    cfg.workers[2].model = spec(u"mock/c"_s, 0.1, 0.4);
    cfg.orchestration.workerTimeoutMs = 3'000;
    QVERIFY(cfg.pinJudge(u"google/gemini-decision-2"_s));
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    EngineRun run = runEngine(engine, u"Кои са фактите?"_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    const OrchestrationResult &r = run.result;
    QCOMPARE(r.paragraphs.size(), 3);
    QCOMPARE(r.judge.status, CallStatus::Ok);
    QCOMPARE(r.judge.method, SelectionMethod::Decisions);
    QCOMPARE(r.judge.finalOrder, (QStringList{u"P1"_s, u"P3"_s}));  // P2 е под прага 0.5
    QVERIFY(r.finalAnswer.contains(u"mock/a"_s) && r.finalAnswer.contains(u"mock/c"_s));
    QVERIFY(!r.finalAnswer.contains(u"mock/b"_s));

    // Заявката: POST /v1/decisions — state с кандидатите и по един noul въпрос на абзац.
    QCOMPARE(server.requestPaths().constLast(), QByteArray("/v1/decisions"));
    const QJsonObject sent = server.requests().constLast();
    QCOMPARE(sent.value("model"_L1).toString(), u"google/gemini-decision-2"_s);
    QVERIFY(!sent.contains("messages"_L1) && !sent.contains("max_tokens"_L1));
    QVERIFY(sent.value("state"_L1).toString().contains(u"[P2]"_s));
    QVERIFY(sent.value("state"_L1).toString().contains(u"Кои са фактите?"_s));
    QCOMPARE(sent.value("questions"_L1).toObject().keys(), (QStringList{u"P1"_s, u"P2"_s, u"P3"_s}));
    QVERIFY(r.judge.requestPreview.contains(u"Въпроси към Decision модела"_s));
    QVERIFY(r.judge.rawContent.contains(u"\"noul\""_s));

    // Цената: таксуваната сума от usage.cost, 0 изходни токена; сравнение с чат модел.
    QCOMPARE(r.judge.usage.promptTokens, 640);
    QCOMPARE(r.judge.usage.completionTokens, 0);
    const CostLine &judgeLine = r.cost.lines.constLast();
    QCOMPARE(judgeLine.label, u"Judge"_s);
    QVERIFY(judgeLine.providerBilled);
    QCOMPARE(judgeLine.costUsd, 0.000064);
    QCOMPARE(r.cost.baselineModel, u"anthropic/claude-sonnet-5"_s);
    QVERIFY(r.cost.baselineUsd > 0.0);
    QVERIFY(r.cost.comparable);

    // Никой абзац над прага → „няма надежден отговор“, както при {"selected_ids": []}.
    answers = QJsonObject{{u"P1"_s, noul(0.1)}, {u"P2"_s, noul(0.2)}, {u"P3"_s, noul(0.3)}};
    run = runEngine(engine, u"Кои са фактите?"_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.judge.method, SelectionMethod::Rejected);
    QVERIFY(run.result.finalAnswer.isEmpty());
    QVERIFY(!run.result.cost.comparable);

    // Само откази → резервният ред (всички абзаци), не „няма отговор“.
    const QJsonObject refusal{{u"type"_s, u"refusal"_s}};
    answers = QJsonObject{{u"P1"_s, refusal}, {u"P2"_s, refusal}, {u"P3"_s, refusal}};
    run = runEngine(engine, u"Кои са фактите?"_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.judge.method, SelectionMethod::Fallback);
    QCOMPARE(run.result.judge.finalOrder, (QStringList{u"P1"_s, u"P2"_s, u"P3"_s}));

    // HTTP грешка от Decisions API → резервният ред.
    decisionStatus = 400;
    run = runEngine(engine, u"Кои са фактите?"_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.judge.status, CallStatus::HttpError);
    QCOMPARE(run.result.judge.method, SelectionMethod::Fallback);
    QVERIFY2(run.result.judge.error.contains(u"bad question"_s), qPrintable(run.result.judge.error));
}

void TestMoa::engine_decisionJudgeWhole()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.contains("questions"_L1)) {
            const QJsonObject best{{u"type"_s, u"choice"_s}, {u"choice"_s, u"P2"_s},
                                   {u"probabilities"_s, QJsonObject{{u"P1"_s, 0.2}, {u"P2"_s, 0.7}, {u"P3"_s, 0.1}}},
                                   {u"confidence"_s, 0.7}};
            return {200, decisionsReply(QJsonObject{{u"best"_s, best}}, 900, 0.00009)};
        }
        const QString model = body.value("model"_L1).toString();
        return {200, MockLlmServer::chatCompletion(u"1. Стъпка от %1.\n2. Втора стъпка.\n3. Готово."_s.arg(model), 80, 40)};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.workers[0].model = spec(u"mock/a"_s, 0.1, 0.4);
    cfg.workers[1].model = spec(u"mock/b"_s, 0.1, 0.4);
    cfg.workers[2].model = spec(u"mock/c"_s, 0.1, 0.4);
    QVERIFY(cfg.pinJudge(u"google/gemini-decision-2"_s));
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    const EngineRun run = runEngine(engine, u"Как да инсталирам Qt?"_s,
                                    RunOptions{SearchMode::Never, u"howto"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.route.mode, u"whole"_s);
    QCOMPARE(run.result.judge.method, SelectionMethod::Decisions);
    QCOMPARE(run.result.judge.finalOrder, QStringList{u"P2"_s});
    QVERIFY(run.result.finalAnswer.contains(u"mock/b"_s));
    const QJsonObject questions = server.requests().constLast().value("questions"_L1).toObject();
    QCOMPARE(questions.keys(), QStringList{u"best"_s});
    QCOMPARE(questions["best"_L1]["criteria"_L1].toObject().keys(), (QStringList{u"P1"_s, u"P2"_s, u"P3"_s}));
}

// Judge от менюто със задължително „мислене“ (като GPT-6.2 Sol, Gemini 4 Neon/Carbon).
void TestMoa::engine_reasoningJudgeOption()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge-think"_L1)  // 240 от 260-те изходни токена са „мислене“
            return {200, MockLlmServer::withReasoningTokens(
                             MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\", \"P1\"]}"_s, 300, 260), 240)};
        if (model == "mock/ok"_L1)
            return {200, MockLlmServer::chatCompletion(u"Първият факт е описан подробно тук.\n\n"
                                                       u"Вторият факт допълва първия с детайли."_s,
                                                       120, 40)};
        return {500, R"({"error":{"message":"down"}})"};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    ModelSpec think = spec(u"mock/judge-think"_s, 2.0, 10.0);
    think.extraParams = QJsonObject{{u"reasoning"_s, QJsonObject{{u"effort"_s, u"low"_s}}}};
    think.maxTokensOverride = 2000;
    cfg.judgeOptions = {JudgeOption{u"Mock Sol"_s, think}};
    QVERIFY(cfg.pinJudge(u"mock/judge-think"_s));

    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    bool done = false;
    QString failure;
    OrchestrationResult result;
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &r) {
        result = r;
        done = true;
    });
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) {
        failure = m;
        done = true;
    });
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(done, 10'000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QCOMPARE(result.judge.finalOrder, QStringList({u"P2"_s, u"P1"_s}));
    QCOMPARE(result.judge.usage.reasoningTokens, 240);

    // Заявката: max_tokens на варианта (място за reasoning + JSON), най-ниското усилие, JSON формат.
    QJsonObject judgeRequest;
    for (const QJsonObject &req : server.requests()) {
        if (req.value("model"_L1).toString() == "mock/judge-think"_L1)
            judgeRequest = req;
    }
    QCOMPARE(judgeRequest.value("max_tokens"_L1).toInt(), 2000);
    QCOMPARE(judgeRequest["reasoning"_L1]["effort"_L1].toString(), u"low"_s);
    QCOMPARE(judgeRequest["response_format"_L1]["type"_L1].toString(), u"json_object"_s);
    QCOMPARE(judgeRequest["messages"_L1][0]["content"_L1].toString(), Prompts::kJudge.toString());

    // Цена: reasoning токените са изход на Judge; базовата линия ги добавя (същият модел би мислил).
    const auto judgeLine = std::find_if(result.cost.lines.cbegin(), result.cost.lines.cend(),
                                        [](const CostLine &line) { return line.label == "Judge"_L1; });
    QVERIFY(judgeLine != result.cost.lines.cend());
    QCOMPARE(judgeLine->outputTokens, 260);
    QVERIFY(qFuzzyCompare(judgeLine->costUsd, (300 * 2.0 + 260 * 10.0) / 1e6));
    QVERIFY(result.cost.baselineOutputTokens > 240);
    QVERIFY2(result.cost.baselineMethod.contains(u"240 reasoning"_s), qPrintable(result.cost.baselineMethod));
}

void TestMoa::engine_allWorkersFail()
{
    MockLlmServer server([](const QJsonObject &) -> MockLlmServer::Response {
        return {500, R"({"error":{"message":"down"}})"};
    });
    QVERIFY(server.start());

    OrchestratorEngine engine;
    engine.setConfig(mockConfig(server.baseUrl()));
    engine.setApiKey(u"k"_s);
    QString failure;
    bool finished = false;
    connect(&engine, &OrchestratorEngine::failed, this, [&](const QString &m) { failure = m; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &) { finished = true; });
    QVERIFY(engine.start(u"Въпрос"_s));
    QTRY_VERIFY_WITH_TIMEOUT(!failure.isEmpty(), 10'000);
    QVERIFY(!finished);
    QVERIFY(!engine.isBusy());
    QCOMPARE(server.requests().size(), 3);  // Judge не е извикан
    // Еднаквите причини се показват веднъж
    QVERIFY2(failure.endsWith(u"Причина: HTTP 500: down"_s), qPrintable(failure));

    // Без API ключ start() връща false и обяснява защо.
    OrchestratorEngine noKey;
    noKey.setConfig(mockConfig(server.baseUrl()));
    QString noKeyMessage;
    connect(&noKey, &OrchestratorEngine::failed, this, [&](const QString &m) { noKeyMessage = m; });
    QVERIFY(!noKey.start(u"Въпрос"_s));
    QVERIFY(noKeyMessage.contains(u"API ключ"_s));
}

void TestMoa::engine_cancel()
{
    MockLlmServer server([](const QJsonObject &) -> MockLlmServer::Response {
        return {200, MockLlmServer::chatCompletion(u"Бавен отговор с достатъчно дълъг текст."_s, 10, 10), 1'500};
    });
    QVERIFY(server.start());

    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.orchestration.workerTimeoutMs = 5'000;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    bool cancelled = false;
    bool finished = false;
    connect(&engine, &OrchestratorEngine::cancelled, this, [&] { cancelled = true; });
    connect(&engine, &OrchestratorEngine::finished, this, [&](const OrchestrationResult &) { finished = true; });

    QVERIFY(engine.start(u"Въпрос"_s));
    QTimer::singleShot(100, &engine, &OrchestratorEngine::cancel);
    QTRY_VERIFY_WITH_TIMEOUT(cancelled, 5'000);
    QVERIFY(!engine.isBusy());
    QTest::qWait(300);
    QVERIFY(!finished);

    // След отказ двигателят приема нова заявка.
    QVERIFY(engine.start(u"Отново"_s));
    QTRY_VERIFY_WITH_TIMEOUT(finished, 10'000);
}

// ------------------------------------------------- код в абзаците ----

void TestMoa::splitParagraphs_keepsCodeBlocks()
{
    // Блокът с код е един абзац: празните редове, „#“ (коментар, не заглавие) и кратките редове остават.
    const QString code = u"```sql\n-- продажби по месеци\n\nSELECT month,\n  SUM(total)\n# не е заглавие\n"
                         u"FROM orders;\n```"_s;
    const QString text = u"Заявката групира поръчките по месец:\n\n"_s + code
                         + u"\n\nИндексът по month ускорява групирането."_s;
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(text, 25, false),
             (QStringList{code, u"Индексът по month ускорява групирането."_s}));

    // Без празни редове (резервата „по всеки ред“): прозата се реже по редове, блокът — не.
    const QString dense = u"Първи ред с достатъчно дълъг текст тук.\n```python\nx = 1\ny = 2\n```\n"
                          u"Последен ред с достатъчно дълъг текст."_s;
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(dense, 25, false),
             (QStringList{u"Първи ред с достатъчно дълъг текст тук."_s, u"```python\nx = 1\ny = 2\n```"_s,
                          u"Последен ред с достатъчно дълъг текст."_s}));

    // Незатворен блок (отрязан от max_tokens): затваря се — или отпада, ако опашката се маха.
    const QString unclosed = u"Ето кода, който решава задачата напълно.\n\n```cpp\nint main() {\n    return 0;"_s;
    const QStringList kept = OrchestratorEngine::splitIntoParagraphs(unclosed, 25, false);
    QCOMPARE(kept.size(), 2);
    QCOMPARE(kept.at(1), u"```cpp\nint main() {\n    return 0;\n```"_s);
    QCOMPARE(OrchestratorEngine::splitIntoParagraphs(unclosed, 25, true),
             QStringList{u"Ето кода, който решава задачата напълно."_s});
}

// ---------------------------------------------------------- маршрут ----

void TestMoa::route_localRules()
{
    const QDate today(2026, 12, 7);
    const auto chat = [&today](const QString &question) { return OrchestratorEngine::localRoute(question, today); };

    QVERIFY(chat(u"Здравей!"_s).chat);
    QCOMPARE(chat(u"Здравей!"_s).chatReason, u"поздрав"_s);
    QCOMPARE(chat(u"Добър ден"_s).chatReason, u"поздрав"_s);
    QCOMPARE(chat(u"Hello there"_s).chatReason, u"поздрав"_s);
    QCOMPARE(chat(u"Благодаря много за помощта!"_s).chatReason, u"благодарност"_s);
    QCOMPARE(chat(u"Мерси, чао!"_s).chatReason, u"благодарност"_s);
    QCOMPARE(chat(u"Чао, до скоро"_s).chatReason, u"сбогуване"_s);
    QCOMPARE(chat(u"Как си?"_s).chatReason, u"кратък разговор"_s);
    // Въпрос по същество — при рутера, дори да започва с поздрав.
    QVERIFY(!chat(u"Здравей, кой е създал C++?"_s).chat);
    QVERIFY(!chat(u"Как работи индексът в SQL?"_s).chat);
    QVERIFY(!chat(u"Благодаря, а какво е ACID и защо е важно за банките?"_s).chat);

    // Думи за време и скорошни години → търсене (при факти и инструкции).
    auto r = chat(u"Каква е цената на биткойн днес?"_s);
    QVERIFY(r.timeSensitive);
    QCOMPARE(r.timeMarker, u"цената"_s);
    QCOMPARE(chat(u"Кой е сегашният президент на Франция?"_s).timeMarker, u"сегашният"_s);
    QCOMPARE(chat(u"What is the latest Qt version?"_s).timeMarker, u"latest"_s);
    r = chat(u"Кой спечели Евро 2028?"_s);
    QVERIFY(r.timeSensitive);
    QCOMPARE(r.timeMarker, u"2028"_s);
    QVERIFY(chat(u"Какво се случи през 2025 г.?"_s).timeSensitive);  // миналата година
    QVERIFY(!chat(u"Какво се случи през 1989 година?"_s).timeSensitive);
    QVERIFY(!chat(u"Какво се е случило досега в историята на Рим?"_s).timeSensitive);  // „досега“ не е „сега“
    QVERIFY(!chat(u"Обясни как работи ценообразуването на опциите."_s).timeSensitive);  // не е „цена“
    QVERIFY(!chat(u"Здравей!"_s).timeSensitive);
}

void TestMoa::route_routerMessageAndParse()
{
    const QDate today(2026, 12, 7);
    const QString longAnswer = QString(400, u'а');
    const QString message = OrchestratorEngine::buildRouterUserMessage(
        u"А в коя година?"_s, today, ConversationTurn{u"Кой написа „Под игото“?"_s, longAnswer});
    QVERIFY(message.startsWith(u"Днешна дата: 7 декември 2026 г."_s));
    for (const QString &key : AppConfig::categoryKeys())
        QVERIFY2(message.contains(u"- %1:"_s.arg(key)), qPrintable(key));
    QVERIFY(message.contains(u"от 2025 г. насам"_s));
    QVERIFY(message.contains(u"Потребител: Кой написа „Под игото“?"_s));
    QVERIFY(message.contains(QString(300, u'а') + u" …"_s));  // отговорът — съкратен до 300 знака
    QVERIFY(!message.contains(QString(301, u'а')));
    QVERIFY(message.contains(u"Въпрос:\nА в коя година?"_s));
    QVERIFY(message.endsWith(u"\"difficulty\": 1, 2 или 3}"_s));
    QVERIFY(!OrchestratorEngine::buildRouterUserMessage(u"Въпрос"_s, today).contains(u"Предишен ход"_s));

    const QJsonObject schema = OrchestratorEngine::buildRouterResponseFormat(u"json_schema"_s);
    QCOMPARE(schema["type"_L1].toString(), u"json_schema"_s);
    QCOMPARE(schema["json_schema"_L1]["name"_L1].toString(), u"question_route"_s);
    QVERIFY(schema["json_schema"_L1]["strict"_L1].toBool());
    const QJsonObject properties = schema["json_schema"_L1]["schema"_L1]["properties"_L1].toObject();
    QCOMPARE(properties["category"_L1]["enum"_L1].toArray().toVariantList().size(), AppConfig::categoryKeys().size());
    QCOMPARE(properties["difficulty"_L1]["enum"_L1].toArray(), (QJsonArray{1, 2, 3}));
    QCOMPARE(properties["search"_L1]["type"_L1].toString(), u"boolean"_s);
    QCOMPARE(OrchestratorEngine::buildRouterResponseFormat(u"json_object"_s), (QJsonObject{{u"type"_s, u"json_object"_s}}));
    QVERIFY(OrchestratorEngine::buildRouterResponseFormat(u"none"_s).isEmpty());

    using Parsed = OrchestratorEngine::ParsedRoute;
    Parsed p = OrchestratorEngine::parseRoute(u"{\"category\": \"code\", \"search\": false, \"difficulty\": 3}"_s);
    QVERIFY(p.ok);
    QCOMPARE(p.category, u"code"_s);
    QVERIFY(!p.search);
    QCOMPARE(p.difficulty, 3);
    // ```json ограда, главни букви, search като низ, без трудност → 2
    p = OrchestratorEngine::parseRoute(u"```json\n{\"category\": \"Facts\", \"search\": \"true\"}\n```"_s);
    QVERIFY(p.ok);
    QCOMPARE(p.category, u"facts"_s);
    QVERIFY(p.search);
    QCOMPARE(p.difficulty, 2);
    // Текст около JSON-а; трудност извън 1..3 се ограничава.
    p = OrchestratorEngine::parseRoute(u"Ето: {\"category\": \"math\", \"search\": false, \"difficulty\": 7} край"_s);
    QVERIFY(p.ok);
    QCOMPARE(p.difficulty, 3);
    p = OrchestratorEngine::parseRoute(u"{\"category\": \"poetry\", \"search\": false}"_s);
    QVERIFY(!p.ok);
    QVERIFY2(p.error.contains(u"непозната категория"_s), qPrintable(p.error));
    p = OrchestratorEngine::parseRoute(u"{\"category\": \"chat\"}"_s);
    QVERIFY(!p.ok);
    QVERIFY2(p.error.contains(u"search"_s), qPrintable(p.error));
    QCOMPARE(OrchestratorEngine::parseRoute(QString()).error, u"празен отговор"_s);
    QVERIFY(!OrchestratorEngine::parseRoute(u"Мисля, че е въпрос за факти."_s).ok);
}

void TestMoa::route_pickEffortAndParams()
{
    const QStringList deepSeek{u"none"_s, u"low"_s, u"high"_s, u"max"_s};
    QCOMPARE(OrchestratorEngine::pickEffort(QString(), deepSeek, true, false), QString());
    QCOMPARE(OrchestratorEngine::pickEffort(u"low"_s, {}, false, false), u"low"_s);  // непознат модел → както е
    QCOMPARE(OrchestratorEngine::pickEffort(u"medium"_s, deepSeek, true, false), u"low"_s);  // най-близкото отдолу
    QCOMPARE(OrchestratorEngine::pickEffort(u"high"_s, deepSeek, true, false), u"high"_s);
    QCOMPARE(OrchestratorEngine::pickEffort(u"xhigh"_s, deepSeek, true, false), u"high"_s);
    QCOMPARE(OrchestratorEngine::pickEffort(u"MEDIUM"_s, {u"low"_s, u"medium"_s}, true, false), u"medium"_s);
    QCOMPARE(OrchestratorEngine::pickEffort(u"low"_s, {}, true, false), QString());  // не „мисли“ (Mistral)
    QCOMPARE(OrchestratorEngine::pickEffort(u"low"_s, {}, true, true), u"low"_s);    // задължително, без нива
    QCOMPARE(OrchestratorEngine::pickEffort(u"none"_s, {}, true, true), QString());
    // Задължително „мислене“ без ниво под поисканото → най-ниското поддържано; иначе по подразбиране.
    const QStringList mandatory{u"low"_s, u"medium"_s, u"high"_s};
    QCOMPARE(OrchestratorEngine::pickEffort(u"none"_s, mandatory, true, true), u"low"_s);
    QCOMPARE(OrchestratorEngine::pickEffort(u"minimal"_s, {u"low"_s, u"high"_s}, true, false), QString());

    // OpenRouter: reasoning.effort, без enabled/max_tokens (биха си противоречали); останалото остава.
    const QJsonObject openRouterExtra{
        {u"reasoning"_s, QJsonObject{{u"enabled"_s, false}, {u"exclude"_s, true}, {u"max_tokens"_s, 100}}},
        {u"reasoning_effort"_s, u"none"_s},
        {u"provider"_s, QJsonObject{{u"sort"_s, u"price"_s}}}};
    const QJsonObject openRouter =
        OrchestratorEngine::effortParams(openRouterExtra, u"low"_s, AppConfig::ProviderKind::OpenRouter);
    QCOMPARE(openRouter["reasoning"_L1].toObject(),
             (QJsonObject{{u"exclude"_s, true}, {u"effort"_s, u"low"_s}}));
    QVERIFY(!openRouter.contains("reasoning_effort"_L1));
    QCOMPARE(openRouter["provider"_L1]["sort"_L1].toString(), u"price"_s);
    // Concentrate, Google и др.: reasoning_effort.
    const QJsonObject generic = OrchestratorEngine::effortParams(
        QJsonObject{{u"reasoning_effort"_s, u"none"_s}, {u"top_p"_s, 0.9}}, u"high"_s,
        AppConfig::ProviderKind::Concentrate);
    QCOMPARE(generic["reasoning_effort"_L1].toString(), u"high"_s);
    QCOMPARE(generic["top_p"_L1].toDouble(), 0.9);
    QCOMPARE(OrchestratorEngine::effortParams(openRouterExtra, QString(), AppConfig::ProviderKind::OpenRouter),
             openRouterExtra);

    // Нивото в изпратеното тяло (за таблицата „Модели“ и лога): и двата формата, изключеното е "none".
    QCOMPARE(OrchestratorEngine::sentEffort(openRouter), u"low"_s);
    QCOMPARE(OrchestratorEngine::sentEffort(generic), u"high"_s);
    QCOMPARE(OrchestratorEngine::sentEffort(QJsonObject{{u"reasoning"_s, QJsonObject{{u"enabled"_s, false}}}}),
             u"none"_s);
    QCOMPARE(OrchestratorEngine::sentEffort(QJsonObject{{u"temperature"_s, 0.4}}), QString());
}

void TestMoa::route_wholeAndChatMessages()
{
    const QDate today(2026, 12, 7);
    const QString code = OrchestratorEngine::buildWholeAnswerUserMessage(u"Напиши SQL заявка."_s, u"code"_s, today,
                                                                         QString(), QString(), u"(бележка)"_s, 1500);
    QVERIFY(code.contains(u"Кодът е в един завършен блок"_s));
    QVERIFY(code.contains(u"Лимитът е около 1500 токена"_s));
    QVERIFY(code.contains(u"(бележка)"_s));
    QVERIFY(code.endsWith(u"Въпрос:\nНапиши SQL заявка."_s));
    QVERIFY(!code.contains(u"Факти от търсене"_s));
    QVERIFY(OrchestratorEngine::buildWholeAnswerUserMessage(u"2+2?"_s, u"math"_s, today, {}, {}, {}, 2500)
                .contains(u"краен отговор"_s));
    QVERIFY(OrchestratorEngine::buildWholeAnswerUserMessage(u"Стъпки?"_s, u"howto"_s, today, {}, {}, {}, 1200)
                .contains(u"номерирани стъпки"_s));
    const QString grounded = OrchestratorEngine::buildWholeAnswerUserMessage(
        u"Стъпки?"_s, u"howto"_s, today, u"Факт: X."_s, u"Разговорът досега: …"_s, {}, 1200);
    QVERIFY(grounded.contains(u"Факти от търсене в интернет, направено днес за този въпрос:\nФакт: X."_s));
    QVERIFY(grounded.contains(u"Нов въпрос (продължение на разговора):\nСтъпки?"_s));

    const QString chat = OrchestratorEngine::buildChatUserMessage(u"Здравей!"_s, today, QString(), QString());
    QVERIFY(chat.contains(u"като в разговор"_s));
    QVERIFY(chat.endsWith(u"Съобщение на потребителя:\nЗдравей!"_s));

    // Judge при цели отговори: кандидатите с ID-та, недовършеният е отбелязан, избира точно един.
    Paragraph a;
    a.id = u"P1"_s;
    a.text = u"```sql\nSELECT 1;\n```"_s;
    a.whole = true;
    Paragraph b = a;
    b.id = u"P2"_s;
    b.truncated = true;
    const QString judge = OrchestratorEngine::buildJudgeWholeUserMessage(u"SQL?"_s, {a, b}, today, {}, {});
    QVERIFY(judge.contains(u"[P1]\n```sql"_s));
    QVERIFY(judge.contains(u"[P2] (недовършен"_s));
    QVERIFY(judge.endsWith(u"с точно едно ID."_s));
    QVERIFY(!judge.contains(u"по-изчерпателния"_s));

    // „📏 Подробен отговор“: указанията са в user съобщенията (системните промптове са дословни).
    const QString detailed = OrchestratorEngine::buildWholeAnswerUserMessage(u"Какво е транзакция?"_s, u"facts"_s,
                                                                             today, {}, {}, {}, 1500, true);
    QVERIFY2(detailed.contains(u"Потребителят иска подробен отговор: обясни изчерпателно"_s)
                 && detailed.contains(u"Лимитът е около 1500 токена: използвай мястото"_s)
                 && !detailed.contains(u"пиши стегнато"_s),
             qPrintable(detailed));
    QVERIFY(code.contains(u"пиши стегнато"_s) && !code.contains(u"подробен отговор"_s));
    const QString chatDetailed =
        OrchestratorEngine::buildChatUserMessage(u"Разкажи ми за Пловдив."_s, today, QString(), QString(), true);
    QVERIFY2(chatDetailed.contains(u"Отговори подробно и естествено, като в разговор"_s)
                 && !chatDetailed.contains(u"Отговори кратко"_s),
             qPrintable(chatDetailed));
    QVERIFY(chat.contains(u"Отговори кратко и естествено"_s));
    QVERIFY(OrchestratorEngine::buildJudgeWholeUserMessage(u"SQL?"_s, {a, b}, today, {}, {}, true)
                .contains(u"при еднаква вярност предпочети по-изчерпателния кандидат"_s));
    // Лимитите: „абзаци“ → цели отговори с поне 1500 токена и 25 s; цели отговори ×2; разговор ×4 токена, ×2 време.
    QCOMPARE(OrchestratorEngine::detailedMaxTokens(450, true, false), 1500);
    QCOMPARE(OrchestratorEngine::detailedMaxTokens(2000, true, false), 2000);
    QCOMPARE(OrchestratorEngine::detailedMaxTokens(1500, false, false), 3000);
    QCOMPARE(OrchestratorEngine::detailedMaxTokens(200, false, true), 800);
    QCOMPARE(OrchestratorEngine::detailedTimeoutMs(10'000, true), 25'000);
    QCOMPARE(OrchestratorEngine::detailedTimeoutMs(30'000, true), 30'000);
    QCOMPARE(OrchestratorEngine::detailedTimeoutMs(8'000, false), 16'000);

    // Judge при абзаци: непроверимото не е причина за отказ, когато въпросът не търси факти.
    a.whole = false;
    QVERIFY(OrchestratorEngine::buildJudgeUserMessage(u"Здравей!"_s, {a}, today, {}, {})
                .contains(u"не изключвай абзац само защото твърденията в него не могат да се проверят"_s));
}

void TestMoa::config_routerAndCategories()
{
    const AppConfig defaults = AppConfig::builtInDefaults();
    QVERIFY(defaults.router.enabled);
    QCOMPARE(defaults.router.modelRole, u"facts"_s);
    QCOMPARE(defaults.router.maxTokens, 150);
    QCOMPARE(defaults.router.timeoutMs, 6'000);
    QCOMPARE(defaults.router.responseFormat, u"json_schema"_s);
    QCOMPARE(defaults.routerModel().id, defaults.workers.at(0).model.id);
    QStringList keys;
    for (const CategoryProfile &profile : defaults.categories)
        keys << profile.key;
    QCOMPARE(keys, AppConfig::categoryKeys());
    const CategoryProfile *chat = defaults.category(u"chat"_s);
    QVERIFY(chat);
    QCOMPARE(chat->mode, u"direct"_s);
    QCOMPARE(chat->workers, QStringList{u"facts"_s});
    QCOMPARE(chat->search, u"never"_s);
    QCOMPARE(defaults.category(u"facts"_s)->mode, u"paragraphs"_s);
    const CategoryProfile *code = defaults.category(u"code"_s);
    QVERIFY(code);
    QCOMPARE(code->mode, u"whole"_s);
    QCOMPARE(code->maxTokens, 1500);
    QCOMPARE(code->effortFor(1), u"none"_s);
    QCOMPARE(code->effortFor(2), u"low"_s);
    QCOMPARE(code->effortFor(3), u"medium"_s);
    QCOMPARE(defaults.category(u"math"_s)->effortFor(3), u"high"_s);
    QCOMPARE(defaults.category(u"howto"_s)->effortFor(2), QString());
    QCOMPARE(defaults.category(u"writing"_s)->temperature, 0.8);
    QVERIFY(!defaults.category(u"poetry"_s));
    // Нивата на „мислене“ в шаблона: Mistral не мисли, DeepSeek — своите нива, Qwen — не е казано.
    QVERIFY(defaults.workers.at(0).model.reasoningKnown);
    QVERIFY(defaults.workers.at(0).model.reasoningEfforts.isEmpty());
    QCOMPARE(defaults.workers.at(1).model.reasoningEfforts,
             (QStringList{u"none"_s, u"low"_s, u"high"_s, u"max"_s}));
    QVERIFY(!defaults.workers.at(2).model.reasoningKnown);

    // Шаблоните на другите доставчици: същият рутер и същите профили.
    for (const char *file : {"../config/examples/concentrate.json", "../config/examples/google_ai_studio.json"}) {
        AppConfig other;
        QString error;
        QVERIFY2(AppConfig::loadFile(QFINDTESTDATA(file), &other, &error), qPrintable(error));
        QVERIFY(other.router.enabled);
        QCOMPARE(other.router.modelRole, u"facts"_s);
        for (const CategoryProfile &profile : defaults.categories) {
            const CategoryProfile *same = other.category(profile.key);
            QVERIFY(same);
            QCOMPARE(same->mode, profile.mode);
            QCOMPARE(same->effort, profile.effort);
            QCOMPARE(same->search, profile.search);
            QCOMPARE(same->maxTokens, profile.maxTokens);
        }
    }

    // Запис и четене: непознатите полета остават; "effort" може да е едно ниво (низ); ролята — без значение
    // от главните букви.
    QJsonObject json = defaults.toJson();
    QJsonObject categories = json["categories"_L1].toObject();
    QJsonObject codeJson = categories["code"_L1].toObject();
    codeJson.insert(u"_note"_s, u"моя бележка"_s);
    codeJson.insert(u"effort"_s, u"high"_s);
    categories.insert(u"code"_s, codeJson);
    QJsonObject writing = categories["writing"_L1].toObject();
    writing.insert(u"temperature"_s, 0.5);
    categories.insert(u"writing"_s, writing);
    json.insert(u"categories"_s, categories);
    QJsonObject router = json["router"_L1].toObject();
    router.insert(u"model_role"_s, u"JUDGE"_s);
    json.insert(u"router"_s, router);
    const AppConfig parsed = AppConfig::fromJson(json);
    QString error;
    QVERIFY2(parsed.validate(&error), qPrintable(error));
    QCOMPARE(parsed.router.modelRole, u"judge"_s);
    QCOMPARE(parsed.routerModel().id, parsed.judge.id);
    QCOMPARE(parsed.category(u"code"_s)->effort, QStringList{u"high"_s});
    QCOMPARE(parsed.category(u"code"_s)->effortFor(1), u"high"_s);
    QCOMPARE(parsed.category(u"writing"_s)->temperature, 0.5);
    const QJsonObject again = parsed.toJson();
    QCOMPARE(again["categories"_L1]["code"_L1]["_note"_L1].toString(), u"моя бележка"_s);
    QCOMPARE(again["categories"_L1]["code"_L1]["effort"_L1].toArray(), QJsonArray{u"high"_s});
    QCOMPARE(again["router"_L1]["model_role"_L1].toString(), u"judge"_s);
    codeJson.insert(u"effort"_s, QString());  // "" = без усилие (по extra_params на модела)
    categories.insert(u"code"_s, codeJson);
    json.insert(u"categories"_s, categories);
    QCOMPARE(AppConfig::fromJson(json).category(u"code"_s)->effortFor(2), QString());

    // Файл отпреди рутера: вградените стойности.
    QJsonObject old = defaults.toJson();
    old.remove(u"router"_s);
    old.remove(u"categories"_s);
    const AppConfig migrated = AppConfig::fromJson(old);
    QVERIFY(migrated.router.enabled);
    QCOMPARE(migrated.categories.size(), 6);
    QCOMPARE(migrated.category(u"math"_s)->effortFor(3), u"high"_s);

    // Нивата на модела: "reasoning_efforts" [] = известно, че не мисли; без полето — неизвестно.
    AppConfig models = defaults;
    models.workers[2].model.reasoningKnown = true;
    models.workers[2].model.reasoningEfforts = {u"LOW"_s, u"High"_s};
    models.workers[2].model.reasoningMandatory = true;
    models.workers[0].model.reasoningKnown = false;
    const AppConfig modelsBack = AppConfig::fromJson(models.toJson());
    QCOMPARE(modelsBack.workers.at(2).model.reasoningEfforts, (QStringList{u"low"_s, u"high"_s}));
    QVERIFY(modelsBack.workers.at(2).model.reasoningMandatory);
    QVERIFY(!modelsBack.workers.at(0).model.reasoningKnown);
    const QJsonObject modelsJson = models.toJson();
    QVERIFY(!modelsJson["workers"_L1][0].toObject().contains("reasoning_efforts"_L1));

    // Грешки в конфигурацията — с името на полето.
    const auto rejects = [&defaults](const std::function<void(AppConfig &)> &mutate, const QString &field) {
        AppConfig bad = defaults;
        mutate(bad);
        QString message;
        QVERIFY2(!bad.validate(&message), qPrintable(field));
        QVERIFY2(message.contains(field), qPrintable(message));
    };
    const auto profile = [](AppConfig &c, const QString &key) -> CategoryProfile & {
        return *std::find_if(c.categories.begin(), c.categories.end(),
                             [&key](const CategoryProfile &p) { return p.key == key; });
    };
    rejects([](AppConfig &c) { c.router.modelRole = u"boss"_s; }, u"router.model_role"_s);
    rejects([](AppConfig &c) { c.router.responseFormat = u"xml"_s; }, u"router.response_format"_s);
    rejects([](AppConfig &c) { c.router.timeoutMs = 0; }, u"router.timeout_ms"_s);
    rejects([&profile](AppConfig &c) { profile(c, u"code"_s).mode = u"essay"_s; }, u"categories.code.mode"_s);
    rejects([&profile](AppConfig &c) { profile(c, u"code"_s).workers = {}; }, u"categories.code.workers"_s);
    rejects([&profile](AppConfig &c) { profile(c, u"code"_s).workers = {u"poet"_s}; }, u"categories.code.workers"_s);
    rejects([&profile](AppConfig &c) { profile(c, u"math"_s).effort = {u"turbo"_s}; }, u"categories.math.effort"_s);
    rejects([&profile](AppConfig &c) { profile(c, u"chat"_s).search = u"maybe"_s; }, u"categories.chat.search"_s);
}

// ------------------------------------------------- маршрут в двигателя ----

void TestMoa::engine_greetingIsDirect()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (isRouterRequest(body))
            return {200, MockLlmServer::chatCompletion(u"{\"category\": \"facts\", \"search\": true, \"difficulty\": 1}"_s,
                                                       200, 10)};
        return {200, MockLlmServer::chatCompletion(u"Здравей! С какво мога да помогна?"_s, 90, 9)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    // „Здравей!“: локалното правило — без рутер, търсене и Judge; един модел без ролевия промпт.
    EngineRun run = runEngine(engine, u"Здравей!"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 1);
    const QJsonObject request = server.requests().first();
    QCOMPARE(request.value("model"_L1).toString(), u"mock/ok"_s);  // W1 („Факти“)
    QCOMPARE(request["messages"_L1].toArray().size(), 1);
    QVERIFY(systemMessage(request).isEmpty());
    QVERIFY(userMessage(request).contains(u"като в разговор"_s));
    QCOMPARE(request.value("max_tokens"_L1).toInt(), 200);
    QCOMPARE(request.value("temperature"_L1).toDouble(), 0.7);

    const RouteDecision &route = run.result.route;
    QCOMPARE(run.routes.size(), 1);
    QCOMPARE(route.category, u"chat"_s);
    QCOMPARE(route.source, RouteSource::Rule);
    QCOMPARE(route.reason, u"поздрав"_s);
    QCOMPARE(route.mode, u"direct"_s);
    QCOMPARE(route.status, CallStatus::Skipped);
    QVERIFY(!route.search);
    QCOMPARE(route.workers, QList<int>{0});
    QCOMPARE(run.result.workers.at(1).status, CallStatus::Skipped);
    QCOMPARE(run.result.workers.at(2).status, CallStatus::Skipped);
    QCOMPARE(run.result.judge.method, SelectionMethod::SingleCandidate);
    QCOMPARE(run.result.finalAnswer, u"Здравей! С какво мога да помогна?"_s);
    QCOMPARE(run.result.cost.lines.size(), 1);
    QCOMPARE(run.result.cost.lines.first().label, u"W1 · директен отговор"_s);
    QVERIFY(run.result.cost.comparable);

    // Правилото важи и без рутер.
    cfg.router.enabled = false;
    engine.setConfig(cfg);
    run = runEngine(engine, u"Благодаря!"_s, RunOptions{SearchMode::Always, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 2);  // и при „Винаги“ разговорът не търси
    QCOMPARE(run.result.route.reason, u"благодарност"_s);
    QCOMPARE(run.result.route.searchReason, u"разговорът не търси"_s);
}

void TestMoa::engine_routerPicksWholeCode()
{
    const QString sql = u"Групиране по месец:\n\n```sql\n-- продажби по месеци\n\nSELECT month, SUM(total)\nFROM orders\n"
                        u"GROUP BY month;\n```\n\nИндекс по month ускорява заявката."_s;
    MockLlmServer server([&sql](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (isRouterRequest(body))
            return {200, MockLlmServer::chatCompletion(u"{\"category\": \"code\", \"search\": false, \"difficulty\": 2}"_s,
                                                       300, 18)};
        if (model == "mock/judge"_L1)  // две ID-та за цели отговори → важи първото
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\", \"P1\"]}"_s, 900, 12)};
        if (model == "mock/ok"_L1)
            return {200, MockLlmServer::chatCompletion(u"```sql\nSELECT 1;\n```"_s, 400, 30)};
        if (model == "mock/fail"_L1)
            return {200, MockLlmServer::chatCompletion(sql, 400, 120)};
        return {200, MockLlmServer::chatCompletion(u"```sql\n-- недовършено\nSELECT month,"_s, 400, 2524, u"length"_s)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    const QString question = u"Напиши SQL заявка за продажбите по месеци."_s;
    const EngineRun run = runEngine(engine, question, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 5);  // рутер + 3 цели отговора + Judge, без търсене

    int workers = 0;
    for (const QJsonObject &request : server.requests()) {
        if (isRouterRequest(request)) {
            QCOMPARE(request["response_format"_L1]["json_schema"_L1]["name"_L1].toString(), u"question_route"_s);
            QCOMPARE(request.value("temperature"_L1).toDouble(), 0.0);
            QCOMPARE(request.value("max_tokens"_L1).toInt(), 150);
            QVERIFY(systemMessage(request).isEmpty());
            QVERIFY(userMessage(request).contains(u"Въпрос:\n"_s + question));
        } else if (request.value("model"_L1).toString() == "mock/judge"_L1) {
            QCOMPARE(systemMessage(request), Prompts::kJudge.toString());
            const QString user = userMessage(request);
            QVERIFY2(user.contains(u"[P1]\n```sql"_s) && user.contains(u"[P3] (недовършен"_s)
                         && user.contains(u"точно едно ID"_s),
                     qPrintable(user));
        } else {
            ++workers;
            QVERIFY(systemMessage(request).isEmpty());  // без ролевите промптове
            QCOMPARE(request.value("max_tokens"_L1).toInt(), 1500 + 1024);  // + място за reasoning
            QCOMPARE(request.value("reasoning_effort"_L1).toString(), u"low"_s);
            const QString user = userMessage(request);
            QVERIFY(user.contains(u"Кодът е в един завършен блок"_s));
            QVERIFY(user.contains(u"Лимитът е около 1500 токена"_s));
        }
    }
    QCOMPARE(workers, 3);

    const RouteDecision &route = run.result.route;
    QCOMPARE(route.category, u"code"_s);
    QCOMPARE(route.source, RouteSource::Router);
    QCOMPARE(route.difficulty, 2);
    QCOMPARE(route.mode, u"whole"_s);
    QCOMPARE(route.effort, u"low"_s);
    QVERIFY(!route.search);
    QCOMPARE(route.searchReason, u"не е нужно според рутера"_s);
    QCOMPARE(route.status, CallStatus::Ok);
    QCOMPARE(route.usage.promptTokens, 300);
    QCOMPARE(run.result.search.status, CallStatus::Skipped);

    QCOMPARE(run.result.paragraphs.size(), 3);
    for (const Paragraph &p : run.result.paragraphs)
        QVERIFY(p.whole);
    QCOMPARE(run.result.paragraphs.at(1).text, sql);  // блокът с кода — цял
    QVERIFY(run.result.paragraphs.at(2).truncated);
    QVERIFY(run.result.paragraphs.at(2).text.endsWith(u"SELECT month,\n```"_s));  // затворен
    QCOMPARE(run.result.judge.method, SelectionMethod::Json);
    QCOMPARE(run.result.judge.finalOrder, QStringList{u"P2"_s});
    QCOMPARE(run.result.finalAnswer, sql);
    // Отговорът е на W2 (Judge само избира); и тримата са отговорили с усилие low.
    QCOMPARE(OrchestratorEngine::answerWorkers(run.result), QList<int>{1});
    for (const WorkerResult &w : run.result.workers)
        QCOMPARE(w.effort, u"low"_s);

    const QList<CostLine> &lines = run.result.cost.lines;
    QCOMPARE(lines.size(), 5);
    QCOMPARE(lines.at(0).label, u"Рутер"_s);
    QCOMPARE(lines.at(1).label, u"W1 · цял отговор"_s);
    QCOMPARE(lines.at(4).label, u"Judge"_s);
    QCOMPARE(run.result.cost.baselineModel, u"mock/judge"_s);
}

void TestMoa::engine_routerSearchDecision()
{
    QString routerReply;
    MockLlmServer server([&routerReply](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (isRouterRequest(body))
            return {200, MockLlmServer::chatCompletion(routerReply, 300, 18)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 500, 8)};
        if (body.contains("plugins"_L1))  // търсенето (web плъгинът на OpenRouter от шаблона)
            return {200, MockLlmServer::chatCompletion(u"Факт от търсенето, проверен днес."_s, 300, 40)};
        return {200, MockLlmServer::chatCompletion(u"Абзац от %1 с достатъчно дълъг текст."_s.arg(model), 100, 20)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    QVERIFY(cfg.webSearch.isAvailable());
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    const auto searches = [&server](qsizetype from) {
        return std::count_if(server.requests().cbegin() + from, server.requests().cend(),
                             [](const QJsonObject &r) { return r.contains("plugins"_L1); });
    };

    // „Авто“ + рутерът: не е нужно → без търсене.
    routerReply = u"{\"category\": \"facts\", \"search\": false, \"difficulty\": 1}"_s;
    qsizetype before = server.requests().size();
    EngineRun run = runEngine(engine, u"Какво е ACID в базите данни?"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 5);  // рутер + 3 worker-а + Judge
    QCOMPARE(searches(before), 0);
    QVERIFY(!run.result.route.search);
    QCOMPARE(run.result.route.searchReason, u"не е нужно според рутера"_s);
    QCOMPARE(run.result.search.status, CallStatus::Skipped);

    // „Авто“ + рутерът: нужно → търсене преди worker-ите.
    routerReply = u"{\"category\": \"facts\", \"search\": true, \"difficulty\": 2}"_s;
    before = server.requests().size();
    run = runEngine(engine, u"Кой е треньорът на Лудогорец?"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 6);
    QCOMPARE(searches(before), 1);
    QCOMPARE(run.result.route.searchReason, u"по преценка на рутера"_s);
    QVERIFY(run.result.searched);

    // Дума за време надделява над рутера (при факти).
    routerReply = u"{\"category\": \"facts\", \"search\": false, \"difficulty\": 1}"_s;
    before = server.requests().size();
    run = runEngine(engine, u"Колко струва златото днес?"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(searches(before), 1);
    QCOMPARE(run.result.route.searchReason, u"„днес“ във въпроса"_s);

    // „Никога“: рутерът пак определя вида, но търсене няма.
    routerReply = u"{\"category\": \"facts\", \"search\": true, \"difficulty\": 2}"_s;
    before = server.requests().size();
    run = runEngine(engine, u"Кой е треньорът на Лудогорец?"_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 5);
    QCOMPARE(searches(before), 0);
    QCOMPARE(run.result.route.searchReason, u"изключено (Никога)"_s);

    // „Винаги“: търси и за код, който рутерът не би търсил.
    routerReply = u"{\"category\": \"code\", \"search\": false, \"difficulty\": 1}"_s;
    before = server.requests().size();
    run = runEngine(engine, u"Напиши функция за сортиране."_s, RunOptions{SearchMode::Always, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(searches(before), 1);
    QCOMPARE(run.result.route.searchReason, u"Винаги"_s);
    QCOMPARE(run.result.route.mode, u"whole"_s);
}

void TestMoa::engine_routerFailureFallsBack()
{
    int failure = 0;  // 0: HTTP 500, 1: таймаут, 2: не е JSON
    MockLlmServer server([&failure](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (isRouterRequest(body)) {
            if (failure == 0)
                return {500, R"({"error":{"message":"router down"}})"};
            if (failure == 1)
                return {200, MockLlmServer::chatCompletion(u"{\"category\": \"code\", \"search\": false}"_s, 10, 5), 2'000};
            return {200, MockLlmServer::chatCompletion(u"Мисля, че е въпрос за факти."_s, 200, 9)};
        }
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\", \"P2\"]}"_s, 500, 10)};
        return {200, MockLlmServer::chatCompletion(u"Абзац от %1 с достатъчно дълъг текст за теста."_s.arg(model), 100, 20)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    cfg.router.timeoutMs = 300;
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    const QList<CallStatus> expected{CallStatus::HttpError, CallStatus::Timeout, CallStatus::BadResponse};
    for (failure = 0; failure < 3; ++failure) {
        const qsizetype before = server.requests().size();
        const EngineRun run = runEngine(engine, u"Обясни какво е индекс в база данни."_s,
                                        RunOptions{SearchMode::Never, {}, {}, false});
        QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
        const RouteDecision &route = run.result.route;
        QCOMPARE(route.status, expected.at(failure));
        QCOMPARE(route.source, RouteSource::Fallback);
        QCOMPARE(route.category, u"facts"_s);
        QCOMPARE(route.mode, u"paragraphs"_s);
        QVERIFY2(route.reason.startsWith(u"рутерът не отговори"_s), qPrintable(route.reason));
        // Както без рутер: ролите с дословните промптове.
        QCOMPARE(server.requests().size() - before, 1 + 3 + 1);
        QStringList systems;
        for (qsizetype i = before; i < server.requests().size(); ++i)
            systems << systemMessage(server.requests().at(i));
        QVERIFY(systems.contains(Prompts::kWorkerFacts.toString()));
        QVERIFY(systems.contains(Prompts::kWorkerRisks.toString()));
        QCOMPARE(run.result.judge.finalOrder, (QStringList{u"P1"_s, u"P2"_s}));
        QCOMPARE(run.result.cost.lines.first().label, u"Рутер"_s);
        QCOMPARE(run.result.cost.lines.first().aborted, failure == 1);
    }
    QVERIFY(server.requests().size() == 15);
}

void TestMoa::engine_routerJudgeRoleAndManualCategory()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (isRouterRequest(body))  // рутерът смята въпроса за факти, но видът е избран ръчно
            return {200, MockLlmServer::chatCompletion(u"{\"category\": \"facts\", \"search\": false, \"difficulty\": 3}"_s,
                                                       300, 18)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 800, 8)};
        return {200, MockLlmServer::chatCompletion(u"```cpp\n// %1\nint main() { return 0; }\n```"_s.arg(model), 200, 40)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    cfg.router.modelRole = u"judge"_s;   // предложението „Judge анализира пръв“ — за сравнение на цена и време
    cfg.judge.maxTokensOverride = 2'000;  // място за reasoning на „мислещ“ Judge
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    EngineRun run = runEngine(engine, u"Напиши функция за сортиране."_s, RunOptions{SearchMode::Auto, u"code"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 5);
    const QJsonObject router = server.requests().first();
    QVERIFY(isRouterRequest(router));
    QCOMPARE(router.value("model"_L1).toString(), u"mock/judge"_s);
    QCOMPARE(router.value("max_tokens"_L1).toInt(), 2'000);
    const RouteDecision &route = run.result.route;
    QCOMPARE(route.source, RouteSource::Manual);
    QCOMPARE(route.category, u"code"_s);  // ръчният избор остава
    QCOMPARE(route.difficulty, 3);        // трудността — от рутера
    QCOMPARE(route.effort, u"medium"_s);
    QCOMPARE(route.reason, u"избрана ръчно"_s);
    QCOMPARE(route.searchReason, u"не е нужно според рутера"_s);
    for (qsizetype i = 1; i < 4; ++i) {
        QCOMPARE(server.requests().at(i).value("max_tokens"_L1).toInt(), 1500 + 2048);
        QCOMPARE(server.requests().at(i).value("reasoning_effort"_L1).toString(), u"medium"_s);
    }
    QCOMPARE(run.result.cost.lines.first().label, u"Рутер"_s);
    QCOMPARE(run.result.cost.lines.first().model, u"mock/judge"_s);

    // Ръчен вид без усилие и без търсене („Никога“): рутерът не е нужен.
    run = runEngine(engine, u"Как да инсталирам Qt?"_s, RunOptions{SearchMode::Never, u"howto"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 5 + 4);
    QCOMPARE(run.result.route.status, CallStatus::Skipped);
    QCOMPARE(run.result.route.source, RouteSource::Manual);
    QCOMPARE(run.result.route.mode, u"whole"_s);

    // Непозната категория — грешка още преди заявката.
    run = runEngine(engine, u"Въпрос"_s, RunOptions{SearchMode::Auto, u"poetry"_s, {}, false});
    QVERIFY2(run.failure.contains(u"Непозната категория „poetry“"_s), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), 9);
}

void TestMoa::engine_effortFallbackAndWholeJudgeFallback()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge"_L1)  // празен избор при цели отговори → резерва, не „няма отговор“
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": []}"_s, 900, 8)};
        if (model == "mock/ok"_L1) {
            if (body.contains("reasoning_effort"_L1))
                return {400, R"({"error":{"message":"unsupported parameter: reasoning_effort"}})"};
            return {200, MockLlmServer::chatCompletion(u"Решение: x = 2, после y = 3 и"_s, 300, 2500, u"length"_s)};
        }
        return {200, MockLlmServer::chatCompletion(u"Отговор от %1: x = 2, y = 3."_s.arg(model), 300, 60)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());  // рутерът е изключен: трудност 2 → усилие medium
    cfg.workers[0].model.extraParams = QJsonObject{{u"top_p"_s, 0.9}};  // непознат модел
    cfg.workers[1].model.reasoningKnown = true;                         // не „мисли“ (като Mistral)
    cfg.workers[2].model.reasoningKnown = true;                         // нивата на DeepSeek
    cfg.workers[2].model.reasoningEfforts = {u"none"_s, u"low"_s, u"high"_s, u"max"_s};
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);

    const EngineRun run = runEngine(engine, u"Реши системата x + y = 5, x - y = -1."_s,
                                    RunOptions{SearchMode::Never, u"math"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.route.effort, u"medium"_s);
    QList<QJsonObject> w1, w2, w3;
    for (const QJsonObject &request : server.requests()) {
        const QString model = request.value("model"_L1).toString();
        if (model == "mock/ok"_L1)
            w1 << request;
        else if (model == "mock/fail"_L1)
            w2 << request;
        else if (model == "mock/slow"_L1)
            w3 << request;
    }
    QCOMPARE(w1.size(), 2);
    // Първият опит — с исканото ниво и място за него; HTTP 400 → със собствените параметри на модела
    // (top_p, temperature), а не с голото тяло.
    QCOMPARE(w1.at(0).value("reasoning_effort"_L1).toString(), u"medium"_s);
    QCOMPARE(w1.at(0).value("max_tokens"_L1).toInt(), 2500 + 2048);
    QVERIFY(!w1.at(1).contains("reasoning_effort"_L1));
    QCOMPARE(w1.at(1).value("top_p"_L1).toDouble(), 0.9);
    QVERIFY(w1.at(1).contains("temperature"_L1));
    QCOMPARE(w1.at(1).value("max_tokens"_L1).toInt(), 2500);
    QVERIFY(run.result.workers.at(0).retried);
    QVERIFY(run.result.workers.at(0).truncated);
    // Без „мислене“ → без параметъра; DeepSeek: medium → low.
    QCOMPARE(w2.size(), 1);
    QVERIFY(!w2.first().contains("reasoning_effort"_L1));
    QCOMPARE(w2.first().value("max_tokens"_L1).toInt(), 2500);
    QCOMPARE(w3.size(), 1);
    QCOMPARE(w3.first().value("reasoning_effort"_L1).toString(), u"low"_s);
    QCOMPARE(w3.first().value("max_tokens"_L1).toInt(), 2500 + 1024);
    // С какво ниво е отговорил всеки: W1 — без (отказа medium), W2 — без (не мисли), W3 — low.
    QCOMPARE(run.result.workers.at(0).effort, QString());
    QCOMPARE(run.result.workers.at(1).effort, QString());
    QCOMPARE(run.result.workers.at(2).effort, u"low"_s);

    // Judge не избра нищо: показва се първият недовършен ли не е — P2 (P1 е прекъснат).
    QCOMPARE(run.result.judge.method, SelectionMethod::Fallback);
    QCOMPARE(run.result.judge.finalOrder, QStringList{u"P2"_s});
    QCOMPARE(run.result.judge.error, u"Judge не избра нито един от целите отговори."_s);
    QCOMPARE(run.result.finalAnswer, u"Отговор от mock/fail: x = 2, y = 3."_s);
    QCOMPARE(OrchestratorEngine::answerWorkers(run.result), QList<int>{1});
    QVERIFY(run.result.cost.comparable);
}

void TestMoa::engine_manualEffort()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (isRouterRequest(body))  // профилът „Код“ при трудност 2 би поискал low
            return {200, MockLlmServer::chatCompletion(u"{\"category\": \"code\", \"search\": false, \"difficulty\": 2}"_s,
                                                       300, 18)};
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 800, 8)};
        return {200, MockLlmServer::chatCompletion(u"Отговор от %1 с достатъчно дълъг текст за теста."_s.arg(model), 200, 40)};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    cfg.router.enabled = true;
    cfg.workers[2].model.reasoningKnown = true;  // нивата на DeepSeek: high се приема, medium → low
    cfg.workers[2].model.reasoningEfforts = {u"none"_s, u"low"_s, u"high"_s, u"max"_s};
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    // Заявките от `from` нататък по модел: mock/ok = W1, mock/fail = W2, mock/slow = W3, mock/judge.
    const auto byModel = [&server](qsizetype from) {
        QHash<QString, QJsonObject> requests;
        for (qsizetype i = from; i < server.requests().size(); ++i) {
            const QJsonObject &request = server.requests().at(i);
            if (!isRouterRequest(request))
                requests.insert(request.value("model"_L1).toString(), request);
        }
        return requests;
    };

    // Ръчното high замества low на профила — за трите worker-а, с място за мисленето; Judge не се променя.
    qsizetype before = server.requests().size();
    EngineRun run = runEngine(engine, u"Напиши функция за сортиране."_s, RunOptions{SearchMode::Never, {}, u"high"_s, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 5);  // рутер (за вида) + 3 цели отговора + Judge
    QCOMPARE(run.result.route.category, u"code"_s);
    QCOMPARE(run.result.route.effort, u"high"_s);
    QVERIFY(run.result.route.effortManual);
    QHash<QString, QJsonObject> requests = byModel(before);
    for (const QString &model : {u"mock/ok"_s, u"mock/fail"_s, u"mock/slow"_s}) {
        QCOMPARE(requests.value(model).value("reasoning_effort"_L1).toString(), u"high"_s);
        QCOMPARE(requests.value(model).value("max_tokens"_L1).toInt(), 1500 + 4096);
    }
    QVERIFY(!requests.value(u"mock/judge"_s).contains("reasoning_effort"_L1));
    for (const WorkerResult &w : run.result.workers)
        QCOMPARE(w.effort, u"high"_s);

    // Ръчен вид + ръчно ниво + „Никога“: рутерът не е нужен — трудността не определя нивото.
    // DeepSeek не приема medium → low.
    before = server.requests().size();
    run = runEngine(engine, u"Реши x + 2 = 5."_s, RunOptions{SearchMode::Never, u"math"_s, u"medium"_s, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 4);
    QCOMPARE(run.result.route.status, CallStatus::Skipped);
    QCOMPARE(run.result.route.source, RouteSource::Manual);
    QCOMPARE(run.result.route.effort, u"medium"_s);
    requests = byModel(before);
    QCOMPARE(requests.value(u"mock/ok"_s).value("reasoning_effort"_L1).toString(), u"medium"_s);
    QCOMPARE(requests.value(u"mock/ok"_s).value("max_tokens"_L1).toInt(), 2500 + 2048);
    QCOMPARE(requests.value(u"mock/slow"_s).value("reasoning_effort"_L1).toString(), u"low"_s);
    QCOMPARE(requests.value(u"mock/slow"_s).value("max_tokens"_L1).toInt(), 2500 + 1024);
    QCOMPARE(run.result.workers.at(2).effort, u"low"_s);

    // Разговорът също получава ръчното ниво (none — без място за мислене).
    before = server.requests().size();
    run = runEngine(engine, u"Здравей!"_s, RunOptions{SearchMode::Auto, {}, u"none"_s, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 1);
    QCOMPARE(server.requests().last().value("reasoning_effort"_L1).toString(), u"none"_s);
    QCOMPARE(server.requests().last().value("max_tokens"_L1).toInt(), 200);
    QCOMPARE(run.result.route.mode, u"direct"_s);
    QVERIFY(run.result.route.effortManual);

    // Без ръчно ниво — пак по профила (low при код, трудност 2).
    before = server.requests().size();
    run = runEngine(engine, u"Напиши функция за сортиране."_s, RunOptions{SearchMode::Never, {}, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.route.effort, u"low"_s);
    QVERIFY(!run.result.route.effortManual);
    QCOMPARE(byModel(before).value(u"mock/ok"_s).value("reasoning_effort"_L1).toString(), u"low"_s);

    // Непознато ниво — грешка още преди заявката.
    before = server.requests().size();
    run = runEngine(engine, u"Въпрос"_s, RunOptions{SearchMode::Never, {}, u"turbo"_s, false});
    QVERIFY2(run.failure.contains(u"Непознато ниво на мислене „turbo“"_s), qPrintable(run.failure));
    QCOMPARE(server.requests().size(), before);
}

void TestMoa::engine_thinkingTimeAllowance()
{
    // Време за мисленето над таймаута на профила, по нивото, изпратено на модела.
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(QString()), 0);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"none"_s), 0);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"minimal"_s), 3'000);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"low"_s), 10'000);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"medium"_s), 20'000);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"high"_s), 40'000);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"xhigh"_s), 80'000);
    QCOMPARE(OrchestratorEngine::reasoningTimeAllowanceMs(u"max"_s), 80'000);

    // Случаят от теста с реален ключ: „Разговор“ (един модел, W1) с кратък таймаут, а моделът мисли и
    // отговаря по-късно. Тук: таймаут 300 ms, отговор след delayMs.
    int delayMs = 600;
    MockLlmServer server([&delayMs](const QJsonObject &) -> MockLlmServer::Response {
        return {200, MockLlmServer::chatCompletion(u"Да, готини са — и учат добре."_s, 50, 12), delayMs};
    });
    QVERIFY(server.start());
    AppConfig cfg = mockConfig(server.baseUrl());
    for (CategoryProfile &profile : cfg.categories) {
        if (profile.key == "chat"_L1)
            profile.timeoutMs = 300;
    }
    OrchestratorEngine engine;
    engine.setConfig(cfg);
    engine.setApiKey(u"k"_s);
    QStringList log;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });

    // Без мислене 300 ms не стигат: причината е таймаутът на викнатия модел. Без „не участва“ (W2 и W3 не
    // са викани) и без „Провери API ключа“ (ключът и мрежата са наред).
    EngineRun run = runEngine(engine, u"Готини ли са от Телерик?"_s, RunOptions{SearchMode::Never, u"chat"_s, {}, false});
    QVERIFY(run.done);
    QVERIFY2(run.failure.startsWith(u"Моделът не отговори навреме: W1 mock/ok: няма отговор за "_s), qPrintable(run.failure));
    QVERIFY2(run.failure.contains(u"\nОпитай пак или увеличи timeout_ms за „Разговор“"_s), qPrintable(run.failure));
    QVERIFY(!run.failure.contains(u"не участва"_s));
    QVERIFY(!run.failure.contains(u"Провери API ключа"_s));
    QVERIFY(!run.failure.contains(u"Причина:"_s));
    QVERIFY2(log.join(u'\n').contains(u"(таймаут 300 ms, max_tokens 200)"_s), qPrintable(log.join(u'\n')));

    // Ръчно „🧠 medium“: +20 s за мисленето — моделът отговаря; място и за reasoning токените.
    log.clear();
    run = runEngine(engine, u"Готини ли са от Телерик?"_s, RunOptions{SearchMode::Never, u"chat"_s, u"medium"_s, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.finalAnswer, u"Да, готини са — и учат добре."_s);
    QCOMPARE(run.result.workers.at(0).effort, u"medium"_s);
    QCOMPARE(server.requests().last().value("reasoning_effort"_L1).toString(), u"medium"_s);
    QCOMPARE(server.requests().last().value("max_tokens"_L1).toInt(), 200 + 2048);
    QVERIFY2(log.join(u'\n').contains(u"(таймаут 20300 ms = 300 + 20000 за мислене medium, max_tokens 200, усилие "
                                      u"medium (ръчно))"_s),
             qPrintable(log.join(u'\n')));

    // Абзаци по роли (таймаут 700 ms), никой не стига: всички викнати са изброени, без пропуснатите.
    delayMs = 1'000;
    run = runEngine(engine, u"Какво е транзакция?"_s, RunOptions{SearchMode::Never, u"facts"_s, {}, false});
    QVERIFY(run.done);
    QVERIFY2(run.failure.startsWith(u"Моделите не отговориха навреме: W1 mock/ok: няма отговор за "_s)
                 && run.failure.contains(u"; W2 mock/fail: "_s) && run.failure.contains(u"; W3 mock/slow: "_s)
                 && run.failure.contains(u"timeout_ms за „Факти и обяснения“"_s),
             qPrintable(run.failure));

    // Мислещ модел, който пак не стига: причината казва нивото и съветва „🧠 Мислене: Авто“.
    delayMs = 3'600;
    run = runEngine(engine, u"Готини ли са от Телерик?"_s, RunOptions{SearchMode::Never, u"chat"_s, u"minimal"_s, false});
    QVERIFY(run.done);
    QVERIFY2(run.failure.startsWith(u"Моделът не отговори навреме: W1 mock/ok (мислене minimal): няма отговор за "_s),
             qPrintable(run.failure));
    QVERIFY2(run.failure.contains(u"Опитай с „🧠 Мислене: Авто“ или увеличи timeout_ms за „Разговор“"_s),
             qPrintable(run.failure));
}

void TestMoa::engine_detailedAnswers()
{
    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        const QString model = body.value("model"_L1).toString();
        if (model == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P2\"]}"_s, 900, 8)};
        return {200, MockLlmServer::chatCompletion(u"Подробен отговор от %1: обяснение, причини и пример."_s.arg(model),
                                                   300, 400)};
    });
    QVERIFY(server.start());
    OrchestratorEngine engine;
    engine.setConfig(mockConfig(server.baseUrl()));
    engine.setApiKey(u"k"_s);
    QStringList log;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });
    const auto workerRequests = [&server](qsizetype from) {
        QList<QJsonObject> requests;
        for (qsizetype i = from; i < server.requests().size(); ++i) {
            if (server.requests().at(i).value("model"_L1).toString() != "mock/judge"_L1)
                requests << server.requests().at(i);
        }
        return requests;
    };

    // „Факти“ (абзаци по роли) → цели отговори: 1500 токена, 25 s и указание „подробно“; Judge избира един и
    // при еднаква вярност предпочита по-изчерпателния.
    EngineRun run = runEngine(engine, u"Какво е транзакция?"_s, RunOptions{SearchMode::Never, u"facts"_s, {}, true});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QVERIFY(run.result.route.detailed && run.result.route.detailedFromParagraphs);
    QCOMPARE(run.result.route.mode, u"whole"_s);
    QCOMPARE(server.requests().size(), 4);
    QList<QJsonObject> workers = workerRequests(0);
    QCOMPARE(workers.size(), 3);
    for (const QJsonObject &request : std::as_const(workers)) {
        QCOMPARE(request.value("max_tokens"_L1).toInt(), 1500);
        QVERIFY(systemMessage(request).isEmpty());  // ролевите промптове са за кратки абзаци
        const QString user = userMessage(request);
        QVERIFY2(user.contains(u"Потребителят иска подробен отговор"_s)
                     && user.contains(u"Лимитът е около 1500 токена: използвай мястото"_s),
                 qPrintable(user));
    }
    QVERIFY(userMessage(server.requests().last()).contains(u"предпочети по-изчерпателния кандидат"_s));
    QCOMPARE(run.result.finalAnswer, u"Подробен отговор от mock/fail: обяснение, причини и пример."_s);
    QString logText = log.join(u'\n');
    QVERIFY2(logText.contains(u"отговор: подробен"_s) && logText.contains(u" · подробно · трудност"_s)
                 && logText.contains(u"(таймаут 25000 ms, max_tokens 1500, подробно)"_s),
             qPrintable(logText));

    // „Код“ (цели отговори): ×2 токена и време; „none“ — без място за мислене.
    log.clear();
    qsizetype before = server.requests().size();
    run = runEngine(engine, u"Напиши функция за сортиране."_s, RunOptions{SearchMode::Never, u"code"_s, u"none"_s, true});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QVERIFY(run.result.route.detailed && !run.result.route.detailedFromParagraphs);
    workers = workerRequests(before);
    QCOMPARE(workers.size(), 3);
    for (const QJsonObject &request : std::as_const(workers)) {
        QCOMPARE(request.value("max_tokens"_L1).toInt(), 3000);
        QVERIFY(userMessage(request).contains(u"Лимитът е около 3000 токена: използвай мястото"_s));
    }
    logText = log.join(u'\n');
    QVERIFY2(logText.contains(u"(таймаут 60000 ms, max_tokens 3000, усилие none (ръчно), подробно)"_s), qPrintable(logText));

    // „Разговор“: ×4 токена (200 → 800), ×2 време, „подробно“ вместо „кратко“.
    log.clear();
    before = server.requests().size();
    run = runEngine(engine, u"Разкажи ми за Пловдив."_s, RunOptions{SearchMode::Never, u"chat"_s, u"none"_s, true});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(server.requests().size() - before, 1);
    QCOMPARE(server.requests().last().value("max_tokens"_L1).toInt(), 800);
    const QString chatUser = userMessage(server.requests().last());
    QVERIFY2(chatUser.contains(u"Отговори подробно и естествено"_s) && !chatUser.contains(u"Отговори кратко"_s),
             qPrintable(chatUser));
    logText = log.join(u'\n');
    QVERIFY2(logText.contains(u"(таймаут 16000 ms, max_tokens 800, усилие none (ръчно), подробно)"_s), qPrintable(logText));

    // Обичаен: „Факти“ остават абзаци по роли с обичайния лимит.
    before = server.requests().size();
    run = runEngine(engine, u"Какво е транзакция?"_s, RunOptions{SearchMode::Never, u"facts"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QVERIFY(!run.result.route.detailed);
    QCOMPARE(run.result.route.mode, u"paragraphs"_s);
    for (const QJsonObject &request : workerRequests(before)) {
        QCOMPARE(request.value("max_tokens"_L1).toInt(), 450);
        QVERIFY(!systemMessage(request).isEmpty());
    }
}

// „🧑 Профили → Имена…“: името на ИИ и (само ако е разрешено) името на потребителя — в служебната бележка
// към worker-ите. Без имена бележката и заявките са както преди.
void TestMoa::engine_namesInSystemNote()
{
    const QStringList workers{u"a/w1"_s, u"b/w2"_s, u"c/w3"_s};
    const QString plain = OrchestratorEngine::buildSystemNote(workers, u"d/judge"_s);
    QCOMPARE(OrchestratorEngine::buildSystemNote(workers, u"d/judge"_s, u"  "_s, QString()), plain);
    QVERIFY(!plain.contains(u"се казва"_s));

    const QString named = OrchestratorEngine::buildSystemNote(workers, u"d/judge"_s, u"Орфей"_s);
    QVERIFY2(named.startsWith(plain + u" Асистентът се казва „Орфей“ — представяй се с това име"_s), qPrintable(named));
    QVERIFY(!named.contains(u"Потребителят"_s));
    // Нови редове и излишни интервали не стигат до модела.
    const QString both = OrchestratorEngine::buildSystemNote(workers, u"d/judge"_s, u"Орфей"_s, u" Ивайло\n  Петров "_s);
    QVERIFY(both.contains(u"Асистентът се казва „Орфей“"_s));
    QVERIFY2(both.endsWith(u" Потребителят се казва „Ивайло Петров“ — можеш да се обръщаш към него по име, но не във "
                           u"всяко изречение."_s),
             qPrintable(both));

    MockLlmServer server([](const QJsonObject &body) -> MockLlmServer::Response {
        if (body.value("model"_L1).toString() == "mock/judge"_L1)
            return {200, MockLlmServer::chatCompletion(u"{\"selected_ids\": [\"P1\"]}"_s, 300, 8)};
        // Достатъчно дълъг, за да остане абзац след филтрирането (при „Факти“).
        return {200, MockLlmServer::chatCompletion(u"Здравей, аз съм Орфей. ACID са четирите гаранции на транзакциите: "
                                                   u"атомарност, консистентност, изолация и трайност."_s,
                                                   90, 30)};
    });
    QVERIFY(server.start());
    OrchestratorEngine engine;
    engine.setConfig(mockConfig(server.baseUrl()));
    engine.setApiKey(u"k"_s);
    QStringList log;
    connect(&engine, &OrchestratorEngine::logMessage, this, [&log](const QString &line) { log << line; });

    // Без имена: заявката е както преди.
    EngineRun run = runEngine(engine, u"Здравей!"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QVERIFY(!userMessage(server.requests().constLast()).contains(u"се казва"_s));

    // Само името на ИИ (по подразбиране името на потребителя не се праща) — и в директния отговор.
    engine.setNames(u"Орфей"_s, QString());
    run = runEngine(engine, u"Как се казваш?"_s, RunOptions{SearchMode::Never, u"chat"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.route.mode, u"direct"_s);
    QString user = userMessage(server.requests().constLast());
    QVERIFY2(user.contains(u"Асистентът се казва „Орфей“"_s), qPrintable(user));
    QVERIFY(!user.contains(u"Потребителят се казва"_s));
    QVERIFY(!log.join(u'\n').contains(u"името ти се праща"_s));

    // С разрешение — и името на потребителя; в абзаците по роли бележката е в съобщението на всеки worker.
    const qsizetype before = server.requests().size();
    log.clear();
    engine.setNames(u" Орфей "_s, u"Ивайло\n"_s);
    run = runEngine(engine, u"Какво е ACID?"_s, RunOptions{SearchMode::Never, u"facts"_s, {}, false});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QCOMPARE(run.result.route.mode, u"paragraphs"_s);
    int workerRequests = 0;
    for (qsizetype i = before; i < server.requests().size(); ++i) {
        const QJsonObject &request = server.requests().at(i);
        user = userMessage(request);
        if (request.value("model"_L1).toString() == "mock/judge"_L1) {
            QVERIFY(!user.contains(u"Ивайло"_s));  // Judge само подбира абзаците — имената не му трябват
            continue;
        }
        ++workerRequests;
        QVERIFY2(user.contains(u"Асистентът се казва „Орфей“"_s) && user.contains(u"Потребителят се казва „Ивайло“"_s),
                 qPrintable(user));
    }
    QCOMPARE(workerRequests, 3);
    QVERIFY2(log.join(u'\n').contains(u"· името ти се праща на моделите"_s), qPrintable(log.join(u'\n')));

    // Махнати имена — заявките отново са както преди.
    engine.setNames(QString(), QString());
    run = runEngine(engine, u"Здравей!"_s, RunOptions{});
    QVERIFY2(run.done && run.failure.isEmpty(), qPrintable(run.failure));
    QVERIFY(!userMessage(server.requests().constLast()).contains(u"се казва"_s));
}

QTEST_GUILESS_MAIN(TestMoa)

#include "tst_moa.moc"
