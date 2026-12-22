#include "AppConfig.h"

#include "Prompts.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace {

constexpr auto kPresetSettingsKey = "provider/preset"_L1;

// Еднакви пътища въпреки „\“ срещу „/“, „..“ и — на Windows — регистъра на буквите.
bool samePath(const QString &a, const QString &b)
{
#ifdef Q_OS_WIN
    constexpr Qt::CaseSensitivity cs = Qt::CaseInsensitive;
#else
    constexpr Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
    const auto normalized = [](const QString &path) { return QDir::cleanPath(QFileInfo(path).absoluteFilePath()); };
    return normalized(a).compare(normalized(b), cs) == 0;
}

int readInt(const QJsonObject &o, QLatin1StringView key, int def)
{
    const QJsonValue v = o.value(key);
    return v.isDouble() ? v.toInt(def) : def;
}

double readDouble(const QJsonObject &o, QLatin1StringView key, double def)
{
    const QJsonValue v = o.value(key);
    return v.isDouble() ? v.toDouble(def) : def;
}

bool readBool(const QJsonObject &o, QLatin1StringView key, bool def)
{
    const QJsonValue v = o.value(key);
    return v.isBool() ? v.toBool(def) : def;
}

QString readString(const QJsonObject &o, QLatin1StringView key, const QString &def)
{
    const QJsonValue v = o.value(key);
    return v.isString() ? v.toString() : def;
}

QStringList readStringList(const QJsonObject &o, QLatin1StringView key, const QStringList &def)
{
    const QJsonValue v = o.value(key);
    if (!v.isArray())
        return def;
    QStringList out;
    for (const QJsonValue &item : v.toArray()) {
        const QString s = item.toString().trimmed();
        if (!s.isEmpty())
            out << s;
    }
    return out;
}

QJsonArray toJsonArray(const QStringList &list)
{
    QJsonArray a;
    for (const QString &s : list)
        a.append(s);
    return a;
}

// tools[] на Responses API: search_context_size на инструмента web_search from → to (останалото — както е).
QJsonObject withSearchContextSize(QJsonObject params, QLatin1StringView from, const QString &to)
{
    QJsonArray tools = params.value("tools"_L1).toArray();
    for (qsizetype i = 0; i < tools.size(); ++i) {
        QJsonObject tool = tools.at(i).toObject();
        if (tool.value("type"_L1).toString() == "web_search"_L1 && tool.value("search_context_size"_L1).toString() == from) {
            tool.insert("search_context_size"_L1, to);
            tools.replace(i, tool);
        }
    }
    if (!tools.isEmpty())
        params.insert("tools"_L1, tools);
    return params;
}

QStringList toLowerList(QStringList list)
{
    for (QString &s : list)
        s = s.toLower();
    list.removeDuplicates();
    return list;
}

ModelSpec modelFromJson(const QJsonObject &o)
{
    ModelSpec m;
    m.id = readString(o, "model"_L1, QString()).trimmed();
    m.pricing.inputPerMillion = readDouble(o, "input_price_per_m"_L1, 0.0);
    m.pricing.outputPerMillion = readDouble(o, "output_price_per_m"_L1, 0.0);
    m.extraParams = o.value("extra_params"_L1).toObject();
    m.maxTokensOverride = readInt(o, "max_tokens"_L1, 0);
    m.reasoningKnown = o.value("reasoning_efforts"_L1).isArray();
    m.reasoningEfforts = toLowerList(readStringList(o, "reasoning_efforts"_L1, {}));
    m.reasoningMandatory = readBool(o, "reasoning_mandatory"_L1, false);
    m.api = readString(o, "api"_L1, QString()).trimmed().toLower();
    m.decisionThreshold = qBound(0.0, readDouble(o, "decision_threshold"_L1, 0.5), 1.0);
    return m;
}

QJsonObject modelToJson(const ModelSpec &m, QJsonObject base)
{
    base.insert("model"_L1, m.id);
    base.insert("input_price_per_m"_L1, m.pricing.inputPerMillion);
    base.insert("output_price_per_m"_L1, m.pricing.outputPerMillion);
    if (m.extraParams.isEmpty())
        base.remove("extra_params"_L1);
    else
        base.insert("extra_params"_L1, m.extraParams);
    if (m.maxTokensOverride > 0)
        base.insert("max_tokens"_L1, m.maxTokensOverride);
    else
        base.remove("max_tokens"_L1);
    if (m.reasoningKnown)
        base.insert("reasoning_efforts"_L1, toJsonArray(m.reasoningEfforts));
    else
        base.remove("reasoning_efforts"_L1);  // не се знае — нивото се праща както е поискано
    if (m.reasoningMandatory)
        base.insert("reasoning_mandatory"_L1, true);
    else
        base.remove("reasoning_mandatory"_L1);
    if (m.api.isEmpty())
        base.remove("api"_L1);
    else
        base.insert("api"_L1, m.api);
    if (m.isDecisionModel())
        base.insert("decision_threshold"_L1, m.decisionThreshold);
    else
        base.remove("decision_threshold"_L1);
    return base;
}

CategoryProfile categoryFromJson(const QJsonObject &o, CategoryProfile c)
{
    c.mode = readString(o, "mode"_L1, c.mode).trimmed().toLower();
    c.workers = toLowerList(readStringList(o, "workers"_L1, c.workers));
    c.maxTokens = readInt(o, "max_tokens"_L1, c.maxTokens);
    c.timeoutMs = readInt(o, "timeout_ms"_L1, c.timeoutMs);
    c.temperature = readDouble(o, "temperature"_L1, c.temperature);
    if (o.value("effort"_L1).isString()) {  // едно ниво за всички трудности; "" = без промяна
        const QString level = o.value("effort"_L1).toString().trimmed().toLower();
        c.effort = level.isEmpty() ? QStringList() : QStringList{level};
    } else
        c.effort = toLowerList(readStringList(o, "effort"_L1, c.effort));
    c.search = readString(o, "search"_L1, c.search).trimmed().toLower();
    return c;
}

// Непознатите полета на профила (напр. "_note") се запазват.
QJsonObject categoryToJson(const CategoryProfile &c, QJsonObject base)
{
    base.insert("mode"_L1, c.mode);
    base.insert("workers"_L1, toJsonArray(c.workers));
    if (c.maxTokens > 0)
        base.insert("max_tokens"_L1, c.maxTokens);
    else
        base.remove("max_tokens"_L1);
    if (c.timeoutMs > 0)
        base.insert("timeout_ms"_L1, c.timeoutMs);
    else
        base.remove("timeout_ms"_L1);
    if (c.temperature >= 0.0)
        base.insert("temperature"_L1, c.temperature);
    else
        base.remove("temperature"_L1);
    if (c.effort.isEmpty())
        base.remove("effort"_L1);
    else
        base.insert("effort"_L1, toJsonArray(c.effort));
    base.insert("search"_L1, c.search);
    return base;
}

// Варианти без модел се пропускат; повторен модел — също (менюто ги различава по модела).
QList<JudgeOption> judgeOptionsFromJson(const QJsonArray &array)
{
    QList<JudgeOption> out;
    for (const QJsonValue &value : array) {
        const QJsonObject o = value.toObject();
        JudgeOption option;
        option.model = modelFromJson(o);
        if (!option.model.isValid())
            continue;
        const bool duplicate = std::any_of(out.cbegin(), out.cend(), [&option](const JudgeOption &other) {
            return other.model.id == option.model.id;
        });
        if (duplicate)
            continue;
        option.title = readString(o, "title"_L1, QString()).trimmed();
        if (option.title.isEmpty())
            option.title = option.model.id;
        out << option;
    }
    return out;
}

// Непознатите полета на всеки вариант (напр. "_note") се запазват — търсим го по модела.
QJsonArray judgeOptionsToJson(const QList<JudgeOption> &options, const QJsonArray &old)
{
    QJsonArray out;
    for (const JudgeOption &option : options) {
        QJsonObject base;
        for (const QJsonValue &value : old) {
            if (value.toObject().value("model"_L1).toString().trimmed() == option.model.id) {
                base = value.toObject();
                break;
            }
        }
        QJsonObject o = modelToJson(option.model, base);
        o.insert("title"_L1, option.title);
        out.append(o);
    }
    return out;
}

CheckerRoleCriteria criteriaFromJson(const QJsonObject &o, const CheckerRoleCriteria &def)
{
    CheckerRoleCriteria c = def;
    c.minContext = readInt(o, "min_context"_L1, def.minContext);
    c.maxOutputPricePerM = readDouble(o, "max_output_price_per_m"_L1, def.maxOutputPricePerM);
    c.minParamsB = readInt(o, "min_params_b"_L1, def.minParamsB);
    c.typicalInputTokens = readInt(o, "typical_input_tokens"_L1, def.typicalInputTokens);
    c.typicalOutputTokens = readInt(o, "typical_output_tokens"_L1, def.typicalOutputTokens);
    c.allow = readStringList(o, "allow"_L1, def.allow);
    c.deny = readStringList(o, "deny"_L1, def.deny);
    return c;
}

QJsonObject criteriaToJson(const CheckerRoleCriteria &c, QJsonObject base)
{
    base.insert("min_context"_L1, c.minContext);
    base.insert("max_output_price_per_m"_L1, c.maxOutputPricePerM);
    base.insert("min_params_b"_L1, c.minParamsB);
    base.insert("typical_input_tokens"_L1, c.typicalInputTokens);
    base.insert("typical_output_tokens"_L1, c.typicalOutputTokens);
    base.insert("allow"_L1, toJsonArray(c.allow));
    base.insert("deny"_L1, toJsonArray(c.deny));
    return base;
}

CheckerRoleCriteria defaultWorkerCriteria()
{
    CheckerRoleCriteria c;
    c.minContext = 32'000;
    c.maxOutputPricePerM = 1.0;
    c.minParamsB = 20;
    c.typicalInputTokens = 250;
    c.typicalOutputTokens = 450;
    return c;
}

CheckerRoleCriteria defaultJudgeCriteria()
{
    CheckerRoleCriteria c;
    c.minContext = 64'000;
    c.maxOutputPricePerM = 0.0;
    c.minParamsB = 0;
    c.typicalInputTokens = 1'500;
    c.typicalOutputTokens = 60;
    return c;
}

// Структурни стойности по подразбиране (без модели) — ползват се само ако
// вграденият ресурс липсва (напр. в библиотека без ресурси).
AppConfig codeDefaults()
{
    AppConfig c;
    for (const Prompts::WorkerRole &role : Prompts::kWorkerRoles)
        c.workers.append(WorkerSlot{role.key.toString(), ModelSpec{}});
    c.checker.worker = defaultWorkerCriteria();
    c.checker.judge = defaultJudgeCriteria();
    c.webSearch.api = AppConfig::defaultWebSearchApi(c.providerKind());
    c.webSearch.params = AppConfig::defaultWebSearchParams(c.providerKind());
    c.categories = AppConfig::defaultCategories();
    return c;
}

QJsonObject findByRole(const QJsonArray &array, const QString &role)
{
    for (const QJsonValue &v : array) {
        const QJsonObject o = v.toObject();
        if (o.value("role"_L1).toString() == role)
            return o;
    }
    return {};
}

// "api.concentrate.ai" е поддомейн на "concentrate.ai"; "notconcentrate.ai" — не е.
bool hostIsOrUnder(const QString &host, QLatin1StringView domain)
{
    return host.compare(domain, Qt::CaseInsensitive) == 0
           || host.endsWith(u'.' + QString(domain), Qt::CaseInsensitive);
}

const QStringList &providerKinds()
{
    static const QStringList kinds{u"auto"_s, u"generic"_s, u"openrouter"_s, u"concentrate"_s};
    return kinds;
}

} // namespace

// ---------------------------------------------------------------------------

AppConfig AppConfig::fromJson(const QJsonObject &root)
{
    AppConfig c = codeDefaults();
    c.m_raw = root;

    const QJsonObject p = root.value("provider"_L1).toObject();
    c.provider.name = readString(p, "name"_L1, c.provider.name);
    c.provider.baseUrl = readString(p, "base_url"_L1, c.provider.baseUrl).trimmed();
    c.provider.apiKeyEnv = readString(p, "api_key_env"_L1, c.provider.apiKeyEnv).trimmed();
    c.provider.kind = readString(p, "kind"_L1, c.provider.kind).trimmed().toLower();
    c.provider.extraHeaders = p.value("extra_headers"_L1).toObject();
    c.provider.extraParams = p.value("extra_params"_L1).toObject();

    const QJsonObject o = root.value("orchestration"_L1).toObject();
    OrchestrationSettings &s = c.orchestration;
    s.workerTimeoutMs = readInt(o, "worker_timeout_ms"_L1, s.workerTimeoutMs);
    s.judgeTimeoutMs = readInt(o, "judge_timeout_ms"_L1, s.judgeTimeoutMs);
    s.workerMaxTokens = readInt(o, "worker_max_tokens"_L1, s.workerMaxTokens);
    s.judgeMaxTokens = readInt(o, "judge_max_tokens"_L1, s.judgeMaxTokens);
    s.workerTemperature = readDouble(o, "worker_temperature"_L1, s.workerTemperature);
    s.judgeTemperature = readDouble(o, "judge_temperature"_L1, s.judgeTemperature);
    s.judgeResponseFormat = readString(o, "judge_response_format"_L1, s.judgeResponseFormat).trimmed().toLower();
    s.minParagraphChars = readInt(o, "min_paragraph_chars"_L1, s.minParagraphChars);
    s.maxParagraphsPerWorker = qMax(1, readInt(o, "max_paragraphs_per_worker"_L1, s.maxParagraphsPerWorker));
    s.dropTruncatedTail = readBool(o, "drop_truncated_tail"_L1, s.dropTruncatedTail);

    // Worker-ите се търсят по "role"; ако ролята липсва — по позиция.
    const QJsonArray ws = root.value("workers"_L1).toArray();
    for (int i = 0; i < c.workers.size(); ++i) {
        QJsonObject wo = findByRole(ws, c.workers[i].role);
        if (wo.isEmpty() && i < ws.size() && !ws.at(i).toObject().contains("role"_L1))
            wo = ws.at(i).toObject();
        c.workers[i].model = modelFromJson(wo);
    }
    const QJsonObject judgeObject = root.value("judge"_L1).toObject();
    c.judge = modelFromJson(judgeObject);
    c.judgePinned = readBool(judgeObject, "pinned"_L1, false);
    // Файл без "judge_options" (създаден преди менюто „Judge“) получава вариантите от шаблона
    // на доставчика; изрично [] означава „без варианти“.
    c.judgeOptions = root.contains("judge_options"_L1)
                         ? judgeOptionsFromJson(root.value("judge_options"_L1).toArray())
                         : defaultJudgeOptions(c.providerKind());
    // Файл отпреди Decision съдиите (judge_options_revision < 2) получава веднъж вариантите с
    // "api": "decisions" от шаблона (напр. Gemini Decision 2), ако ги няма. После ревизията е 2 и
    // изтрит от потребителя вариант не се връща.
    if (root.contains("judge_options"_L1) && readInt(root, "judge_options_revision"_L1, 1) < 2) {
        for (const JudgeOption &option : defaultJudgeOptions(c.providerKind())) {
            const bool present = std::any_of(c.judgeOptions.cbegin(), c.judgeOptions.cend(),
                                             [&option](const JudgeOption &o) { return o.model.id == option.model.id; });
            if (option.model.isDecisionModel() && !present)
                c.judgeOptions << option;
        }
    }

    // Файл без "web_search.params" (напр. създаден преди търсенето) получава параметрите на
    // доставчика; изрично {} означава „без търсене“.
    const QJsonObject search = root.value("web_search"_L1).toObject();
    WebSearchSettings &w = c.webSearch;
    // "roles" (до 2026-12-07 търсеха самите worker-и от списъка) → първата роля търси за всички.
    const QStringList legacyRoles = readStringList(search, "roles"_L1, {});
    w.searcher = readString(search, "searcher"_L1, legacyRoles.value(0, w.searcher)).trimmed().toLower();
    w.api = readString(search, "api"_L1, defaultWebSearchApi(c.providerKind())).trimmed().toLower();
    w.params = search.contains("params"_L1) ? search.value("params"_L1).toObject()
                                            : defaultWebSearchParams(c.providerKind());
    // Файл на Concentrate отпреди "api" (с web_search_options за Chat Completions): там търсенето
    // се приема, но не се изпълнява (0 източника) → същите настройки през Responses API.
    if (c.isConcentrate() && !search.contains("api"_L1) && w.params.contains("web_search_options"_L1)) {
        w.params = concentrateSearchFromChatOptions(w.params);
        w.api = u"responses"_s;
    }
    // Отпреди общото търсене (файл без "searcher"): тогава worker-ът търсеше само за себе си с малко
    // контекст (low). Сега едно търсене дава факти на всички — нужен е текстът на страниците (medium).
    if (c.isConcentrate() && !search.isEmpty() && !search.contains("searcher"_L1))
        w.params = withSearchContextSize(w.params, "low"_L1, u"medium"_s);
    w.maxTokens = readInt(search, "max_tokens"_L1, w.maxTokens);
    w.timeoutMs = readInt(search, "timeout_ms"_L1, w.timeoutMs);
    w.pricePerRequest = qMax(0.0, readDouble(search, "price_per_request"_L1, w.pricePerRequest));

    // Файл отпреди рутера (без "router" и "categories") получава вградените стойности.
    const QJsonObject ro = root.value("router"_L1).toObject();
    RouterSettings &rt = c.router;
    rt.enabled = readBool(ro, "enabled"_L1, rt.enabled);
    rt.modelRole = readString(ro, "model_role"_L1, rt.modelRole).trimmed().toLower();
    rt.maxTokens = readInt(ro, "max_tokens"_L1, rt.maxTokens);
    rt.timeoutMs = readInt(ro, "timeout_ms"_L1, rt.timeoutMs);
    rt.responseFormat = readString(ro, "response_format"_L1, rt.responseFormat).trimmed().toLower();
    const QJsonObject categories = root.value("categories"_L1).toObject();
    for (CategoryProfile &profile : c.categories)
        profile = categoryFromJson(categories.value(profile.key).toObject(), profile);

    const QJsonObject mc = root.value("model_checker"_L1).toObject();
    ModelCheckerSettings &k = c.checker;
    k.sourceUrl = readString(mc, "source_url"_L1, k.sourceUrl).trimmed();
    k.refreshOnStartup = readBool(mc, "refresh_on_startup"_L1, k.refreshOnStartup);
    k.autoApply = readBool(mc, "auto_apply"_L1, k.autoApply);
    k.allowFreeModels = readBool(mc, "allow_free_models"_L1, k.allowFreeModels);
    k.timeoutMs = readInt(mc, "timeout_ms"_L1, k.timeoutMs);
    k.expiryMarginDays = readInt(mc, "expiry_margin_days"_L1, k.expiryMarginDays);
    k.worker = criteriaFromJson(mc.value("worker"_L1).toObject(), k.worker);
    k.judge = criteriaFromJson(mc.value("judge"_L1).toObject(), k.judge);
    k.lastUpdated = readString(mc, "last_updated"_L1, QString());
    k.lastSummary = readString(mc, "last_summary"_L1, QString());

    c.recommendations = root.value("recommendations"_L1).toObject();
    return c;
}

QJsonObject AppConfig::toJson() const
{
    QJsonObject root = m_raw;
    root.insert("schema_version"_L1, 1);

    QJsonObject p = root.value("provider"_L1).toObject();
    p.insert("name"_L1, provider.name);
    p.insert("base_url"_L1, provider.baseUrl);
    p.insert("api_key_env"_L1, provider.apiKeyEnv);
    if (provider.kind.isEmpty() || provider.kind == "auto"_L1)
        p.remove("kind"_L1);  // по подразбиране — не замърсяваме файла
    else
        p.insert("kind"_L1, provider.kind);
    p.insert("extra_headers"_L1, provider.extraHeaders);
    if (provider.extraParams.isEmpty())
        p.remove("extra_params"_L1);
    else
        p.insert("extra_params"_L1, provider.extraParams);
    root.insert("provider"_L1, p);

    QJsonObject o = root.value("orchestration"_L1).toObject();
    const OrchestrationSettings &s = orchestration;
    o.insert("worker_timeout_ms"_L1, s.workerTimeoutMs);
    o.insert("judge_timeout_ms"_L1, s.judgeTimeoutMs);
    o.insert("worker_max_tokens"_L1, s.workerMaxTokens);
    o.insert("judge_max_tokens"_L1, s.judgeMaxTokens);
    o.insert("worker_temperature"_L1, s.workerTemperature);
    o.insert("judge_temperature"_L1, s.judgeTemperature);
    o.insert("judge_response_format"_L1, s.judgeResponseFormat);
    o.insert("min_paragraph_chars"_L1, s.minParagraphChars);
    o.insert("max_paragraphs_per_worker"_L1, s.maxParagraphsPerWorker);
    o.insert("drop_truncated_tail"_L1, s.dropTruncatedTail);
    root.insert("orchestration"_L1, o);

    const QJsonArray oldWorkers = root.value("workers"_L1).toArray();
    QJsonArray ws;
    for (const WorkerSlot &slot : workers) {
        QJsonObject w = modelToJson(slot.model, findByRole(oldWorkers, slot.role));
        w.insert("role"_L1, slot.role);
        ws.append(w);
    }
    root.insert("workers"_L1, ws);
    QJsonObject judgeObject = modelToJson(judge, root.value("judge"_L1).toObject());
    if (judgePinned)
        judgeObject.insert("pinned"_L1, true);
    else
        judgeObject.remove("pinned"_L1);  // по подразбиране — ModelChecker избира
    root.insert("judge"_L1, judgeObject);
    root.insert("judge_options"_L1, judgeOptionsToJson(judgeOptions, root.value("judge_options"_L1).toArray()));
    root.insert("judge_options_revision"_L1, 2);

    QJsonObject search = root.value("web_search"_L1).toObject();
    search.remove("roles"_L1);  // заменено от "searcher" (едно търсене за всички worker-и)
    search.insert("searcher"_L1, webSearch.searcher);
    search.insert("api"_L1, webSearch.api);
    search.insert("params"_L1, webSearch.params);
    search.insert("max_tokens"_L1, webSearch.maxTokens);
    search.insert("timeout_ms"_L1, webSearch.timeoutMs);
    search.insert("price_per_request"_L1, webSearch.pricePerRequest);
    root.insert("web_search"_L1, search);

    QJsonObject ro = root.value("router"_L1).toObject();
    ro.insert("enabled"_L1, router.enabled);
    ro.insert("model_role"_L1, router.modelRole);
    ro.insert("max_tokens"_L1, router.maxTokens);
    ro.insert("timeout_ms"_L1, router.timeoutMs);
    ro.insert("response_format"_L1, router.responseFormat);
    root.insert("router"_L1, ro);
    QJsonObject categoriesObject = root.value("categories"_L1).toObject();
    for (const CategoryProfile &profile : categories)
        categoriesObject.insert(profile.key, categoryToJson(profile, categoriesObject.value(profile.key).toObject()));
    root.insert("categories"_L1, categoriesObject);

    QJsonObject mc = root.value("model_checker"_L1).toObject();
    const ModelCheckerSettings &k = checker;
    mc.insert("source_url"_L1, k.sourceUrl);
    mc.insert("refresh_on_startup"_L1, k.refreshOnStartup);
    mc.insert("auto_apply"_L1, k.autoApply);
    mc.insert("allow_free_models"_L1, k.allowFreeModels);
    mc.insert("timeout_ms"_L1, k.timeoutMs);
    mc.insert("expiry_margin_days"_L1, k.expiryMarginDays);
    mc.insert("worker"_L1, criteriaToJson(k.worker, mc.value("worker"_L1).toObject()));
    mc.insert("judge"_L1, criteriaToJson(k.judge, mc.value("judge"_L1).toObject()));
    mc.insert("last_updated"_L1, k.lastUpdated);
    mc.insert("last_summary"_L1, k.lastSummary);
    root.insert("model_checker"_L1, mc);

    root.insert("recommendations"_L1, recommendations);
    return root;
}

bool AppConfig::loadFile(const QString &path, AppConfig *out, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = u"Не може да се отвори „%1“: %2"_s.arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error)
            *error = u"Невалиден JSON в „%1“ (байт %2): %3"_s
                         .arg(QDir::toNativeSeparators(path))
                         .arg(pe.offset)
                         .arg(pe.error != QJsonParseError::NoError ? pe.errorString()
                                                                    : u"очаква се JSON обект"_s);
        return false;
    }
    if (out)
        *out = fromJson(doc.object());
    return true;
}

bool AppConfig::saveFile(const QString &path, QString *error) const
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    const QByteArray data = QJsonDocument(toJson()).toJson(QJsonDocument::Indented);

    // Атомарен запис: при грешка старият файл остава непокътнат. Под Windows подмяната
    // (rename) може да се провали за миг, ако антивирус/индексатор/редактор държи файла
    // отворен — напр. Defender сканира току-що създадения файл. Затова: до 3 опита.
    QString lastError;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt > 0)
            QThread::msleep(attempt * 150);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {  // няма права / само за четене — без смисъл да се повтаря
            if (error)
                *error = u"Не може да се запише „%1“: %2"_s.arg(QDir::toNativeSeparators(path), file.errorString());
            return false;
        }
        file.write(data);
        if (file.commit())
            return true;
        lastError = u"Грешка при запис на „%1“: %2"_s.arg(QDir::toNativeSeparators(path), file.errorString());
    }
    if (error)
        *error = lastError;
    return false;
}

QByteArray AppConfig::defaultConfigJson()
{
    QFile resource(u":/config/models_config.json"_s);
    if (resource.open(QIODevice::ReadOnly))
        return resource.readAll();
    return QJsonDocument(codeDefaults().toJson()).toJson(QJsonDocument::Indented);
}

AppConfig AppConfig::builtInDefaults()
{
    const QJsonDocument doc = QJsonDocument::fromJson(defaultConfigJson());
    return doc.isObject() ? fromJson(doc.object()) : codeDefaults();
}

const QList<AppConfig::ProviderPreset> &AppConfig::providerPresets()
{
    // Първият файл е досегашният models_config.json — съществуващите инсталации не се променят.
    static const QList<ProviderPreset> presets{
        {u"openrouter"_s, u"OpenRouter"_s, u"models_config.json"_s, u":/config/models_config.json"_s},
        {u"concentrate"_s, u"Concentrate"_s, u"concentrate.json"_s, u":/config/examples/concentrate.json"_s},
        {u"google"_s, u"Google AI Studio"_s, u"google_ai_studio.json"_s, u":/config/examples/google_ai_studio.json"_s},
    };
    return presets;
}

const AppConfig::ProviderPreset *AppConfig::findPreset(QStringView key)
{
    for (const ProviderPreset &preset : providerPresets()) {
        if (key.compare(preset.key, Qt::CaseInsensitive) == 0)
            return &preset;
    }
    return nullptr;
}

const AppConfig::ProviderPreset *AppConfig::presetForPath(const QString &configPath)
{
    if (configPath.isEmpty())
        return nullptr;
    for (const ProviderPreset &preset : providerPresets()) {
        if (samePath(configPath, presetConfigPath(preset)))
            return &preset;
    }
    return nullptr;
}

QString AppConfig::presetConfigPath(const ProviderPreset &preset)
{
    return QDir(configDirectory()).filePath(preset.fileName);
}

QByteArray AppConfig::presetTemplateJson(const ProviderPreset &preset)
{
    if (preset.key == providerPresets().constFirst().key)
        return defaultConfigJson();  // има и резервен вариант в кода
    QFile resource(preset.templateResource);
    return resource.open(QIODevice::ReadOnly) ? resource.readAll() : QByteArray();
}

QString AppConfig::configDirectory()
{
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (!exeDir.isEmpty() && QFileInfo::exists(QDir(exeDir).filePath(u"models_config.json"_s)))
        return exeDir;  // портативен режим

    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (dir.isEmpty())
        dir = QDir::home().filePath(u".moa-orchestrator"_s);
    return dir;
}

QString AppConfig::rememberedPresetKey()
{
    return QSettings().value(kPresetSettingsKey).toString();
}

void AppConfig::rememberPresetKey(const QString &key)
{
    QSettings().setValue(kPresetSettingsKey, key);
}

QString AppConfig::resolveConfigPath(const QStringList &arguments)
{
    for (qsizetype i = 0; i < arguments.size(); ++i) {
        const QString &arg = arguments.at(i);
        if (arg == "--config"_L1 && i + 1 < arguments.size())
            return QFileInfo(arguments.at(i + 1)).absoluteFilePath();
        if (arg.startsWith("--config="_L1))
            return QFileInfo(arg.mid(9)).absoluteFilePath();
    }

    const ProviderPreset *remembered = findPreset(rememberedPresetKey());
    return presetConfigPath(remembered ? *remembered : providerPresets().constFirst());
}

bool AppConfig::ensureConfigFile(const QString &path, QString *error)
{
    if (QFileInfo::exists(path))
        return true;
    // Шаблонът се избира по името: concentrate.json → Concentrate и т.н. (и при --config), иначе OpenRouter.
    const QString fileName = QFileInfo(path).fileName();
    const QList<ProviderPreset> &presets = providerPresets();
    const auto preset = std::find_if(presets.cbegin(), presets.cend(), [&fileName](const ProviderPreset &p) {
        return fileName.compare(p.fileName, Qt::CaseInsensitive) == 0;
    });
    const QByteArray templateJson = preset != presets.cend() ? presetTemplateJson(*preset) : defaultConfigJson();
    if (templateJson.isEmpty()) {
        if (error)
            *error = u"Липсва вграденият шаблон за „%1“."_s.arg(QDir::toNativeSeparators(path));
        return false;
    }
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error)
            *error = u"Не може да се създаде директорията за „%1“."_s.arg(QDir::toNativeSeparators(path));
        return false;
    }
    // Не ползваме QFile::copy от ресурса — копието би наследило read-only права.
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error)
            *error = u"Не може да се създаде „%1“: %2"_s.arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    file.write(templateJson);
    if (!file.commit()) {
        if (error)
            *error = file.errorString();
        return false;
    }
    return true;
}

AppConfig::ProviderKind AppConfig::providerKind() const
{
    const QString kind = provider.kind.trimmed().toLower();
    if (kind == "openrouter"_L1)
        return ProviderKind::OpenRouter;
    if (kind == "concentrate"_L1)
        return ProviderKind::Concentrate;
    if (kind == "generic"_L1)
        return ProviderKind::Generic;

    // "auto": по хоста — напр. локален proxy пред Concentrate изисква изричен kind.
    const QString host = providerHost();
    if (hostIsOrUnder(host, "openrouter.ai"_L1))
        return ProviderKind::OpenRouter;
    if (hostIsOrUnder(host, "concentrate.ai"_L1))
        return ProviderKind::Concentrate;
    return ProviderKind::Generic;
}

QString AppConfig::userAgent()
{
    return u"MoAOrchestrator/1.0 (Qt)"_s;
}

QJsonObject AppConfig::defaultWebSearchParams(ProviderKind kind)
{
    switch (kind) {
    case ProviderKind::OpenRouter:  // web плъгинът: Exa ($0.007 до 10 резултата) или вграденото търсене
        return QJsonObject{{u"plugins"_s, QJsonArray{QJsonObject{{u"id"_s, u"web"_s}, {u"max_results"_s, 3}}}}};
    case ProviderKind::Concentrate:
        // Responses API: инструментът web_search — родното търсене на модела или Exa (~$0.007), ако
        // моделът няма свое. medium: повече текст от страниците — търсенето е едно и от него зависят
        // фактите на всички worker-и. "required" кара модела да потърси, вместо да отговори по памет;
        // max_tool_calls пази от поредица търсения; include връща посетените страници.
        return QJsonObject{
            {u"tools"_s, QJsonArray{QJsonObject{{u"type"_s, u"web_search"_s}, {u"search_context_size"_s, u"medium"_s}}}},
            {u"tool_choice"_s, u"required"_s},
            {u"max_tool_calls"_s, 2},
            {u"include"_s, QJsonArray{u"web_search_call.action.sources"_s}},
        };
    case ProviderKind::Generic:
        break;
    }
    return {};
}

QString AppConfig::defaultWebSearchApi(ProviderKind kind)
{
    return kind == ProviderKind::Concentrate ? u"responses"_s : u"chat_completions"_s;
}

QJsonObject AppConfig::concentrateSearchFromChatOptions(const QJsonObject &chatParams)
{
    QJsonObject params = defaultWebSearchParams(ProviderKind::Concentrate);
    QJsonArray tools = params.value("tools"_L1).toArray();
    QJsonObject tool = tools.at(0).toObject();
    const QJsonObject options = chatParams.value("web_search_options"_L1).toObject();
    if (options.value("search_context_size"_L1).isString())
        tool.insert("search_context_size"_L1, options.value("search_context_size"_L1));
    // Chat: {"type": "approximate", "approximate": {"country": "BG"}} → Responses: {"type": "approximate", "country": "BG"}
    const QJsonObject location = options.value("user_location"_L1).toObject();
    if (!location.isEmpty()) {
        QJsonObject flat = location.value("approximate"_L1).toObject();
        flat.insert("type"_L1, u"approximate"_s);
        tool.insert("user_location"_L1, flat);
    }
    tools.replace(0, tool);
    params.insert("tools"_L1, tools);
    // Други ключове до web_search_options (добавени на ръка) се запазват.
    for (auto it = chatParams.constBegin(); it != chatParams.constEnd(); ++it) {
        if (it.key() != "web_search_options"_L1)
            params.insert(it.key(), it.value());
    }
    return params;
}

QList<JudgeOption> AppConfig::defaultJudgeOptions(ProviderKind kind)
{
    QString presetKey;
    switch (kind) {
    case ProviderKind::OpenRouter:
        presetKey = u"openrouter"_s;
        break;
    case ProviderKind::Concentrate:
        presetKey = u"concentrate"_s;
        break;
    case ProviderKind::Generic:  // ID-тата на моделите зависят от доставчика — няма общ списък
        break;
    }
    const ProviderPreset *preset = presetKey.isEmpty() ? nullptr : findPreset(presetKey);
    if (!preset)
        return {};
    // Само масивът от шаблона — без fromJson (той вика тази функция).
    const QJsonDocument doc = QJsonDocument::fromJson(presetTemplateJson(*preset));
    return judgeOptionsFromJson(doc.object().value("judge_options"_L1).toArray());
}

const JudgeOption *AppConfig::currentJudgeOption() const
{
    for (const JudgeOption &option : judgeOptions) {
        if (option.model.id == judge.id)
            return &option;
    }
    return nullptr;
}

bool AppConfig::pinJudge(const QString &modelId)
{
    for (const JudgeOption &option : std::as_const(judgeOptions)) {
        if (option.model.id == modelId) {
            judge = option.model;
            judgePinned = true;
            return true;
        }
    }
    return false;
}

bool AppConfig::unpinJudge()
{
    judgePinned = false;
    // Препоръката е за същия доставчик само ако ModelChecker я е приложил ("applied").
    if (!recommendations.value("applied"_L1).toBool())
        return false;
    ModelSpec recommended = modelFromJson(recommendations.value("judge"_L1).toObject());
    if (!recommended.isValid())
        return false;
    recommended.maxTokensOverride = 0;  // ModelChecker избира само модели с изключено „мислене“
    judge = recommended;
    return true;
}

QString AppConfig::autoJudgeId() const
{
    if (!judgePinned)
        return judge.id;
    if (!recommendations.value("applied"_L1).toBool())
        return {};
    return recommendations.value("judge"_L1).toObject().value("model"_L1).toString().trimmed();
}

QString AppConfig::chatCompletionsUrl() const
{
    QString base = provider.baseUrl.trimmed();
    while (base.endsWith(u'/'))
        base.chop(1);
    return base + "/chat/completions"_L1;
}

QString AppConfig::responsesUrl() const
{
    QString base = provider.baseUrl.trimmed();
    while (base.endsWith(u'/'))
        base.chop(1);
    return base + "/responses"_L1;
}

QString AppConfig::decisionsUrl() const
{
    QString base = provider.baseUrl.trimmed();
    while (base.endsWith(u'/'))
        base.chop(1);
    return base + "/decisions"_L1;
}

ModelSpec AppConfig::baselineModel() const
{
    if (!judge.isDecisionModel())
        return judge;
    for (const JudgeOption &option : judgeOptions) {
        if (!option.model.isDecisionModel())
            return option.model;
    }
    if (recommendations.value("applied"_L1).toBool()) {
        const ModelSpec recommended = modelFromJson(recommendations.value("judge"_L1).toObject());
        if (recommended.isValid() && !recommended.isDecisionModel())
            return recommended;
    }
    return judge;  // няма с какво друго — сравнението ще е с цената на самия Decision модел
}

QString AppConfig::apiKeyFromEnvironment() const
{
    if (provider.apiKeyEnv.isEmpty())
        return {};
    return qEnvironmentVariable(provider.apiKeyEnv.toLocal8Bit().constData()).trimmed();
}

QString AppConfig::providerHost() const
{
    return QUrl(provider.baseUrl).host();
}

bool AppConfig::validate(QString *error) const
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    const QUrl url(provider.baseUrl);
    if (!url.isValid() || url.host().isEmpty()
        || (url.scheme() != "https"_L1 && url.scheme() != "http"_L1))
        return fail(u"Невалиден provider.base_url: „%1“."_s.arg(provider.baseUrl));
    if (!provider.kind.isEmpty() && !providerKinds().contains(provider.kind.trimmed().toLower()))
        return fail(u"Невалиден provider.kind: „%1“ (позволени: %2)."_s.arg(provider.kind,
                                                                           providerKinds().join(u", "_s)));
    if (workers.size() != Prompts::kWorkerCount)
        return fail(u"Очакват се точно %1 worker модела."_s.arg(Prompts::kWorkerCount));
    for (const WorkerSlot &slot : workers) {
        if (!slot.model.isValid())
            return fail(u"Липсва модел за worker ролята „%1“ в models_config.json."_s.arg(slot.role));
    }
    if (!judge.isValid())
        return fail(u"Липсва Judge модел в models_config.json."_s);
    if (orchestration.workerTimeoutMs <= 0 || orchestration.judgeTimeoutMs <= 0)
        return fail(u"Таймаутите трябва да са положителни."_s);
    if (orchestration.workerMaxTokens <= 0 || orchestration.judgeMaxTokens <= 0)
        return fail(u"max_tokens трябва да е положително число."_s);
    if (webSearch.api != "chat_completions"_L1 && webSearch.api != "responses"_L1)
        return fail(u"Невалиден web_search.api: „%1“ (позволени: chat_completions, responses)."_s.arg(webSearch.api));
    if (!isWorkerRole(webSearch.searcher))
        return fail(u"Невалиден web_search.searcher: „%1“ (позволени: facts, examples, risks)."_s.arg(webSearch.searcher));
    if (webSearch.maxTokens <= 0 || webSearch.timeoutMs <= 0)
        return fail(u"web_search.max_tokens и web_search.timeout_ms трябва да са положителни."_s);

    if (!isWorkerRole(router.modelRole) && router.modelRole != "judge"_L1)
        return fail(u"Невалиден router.model_role: „%1“ (позволени: facts, examples, risks, judge)."_s.arg(router.modelRole));
    if (router.maxTokens <= 0 || router.timeoutMs <= 0)
        return fail(u"router.max_tokens и router.timeout_ms трябва да са положителни."_s);
    static const QStringList formats{u"json_schema"_s, u"json_object"_s, u"none"_s};
    if (!formats.contains(router.responseFormat))
        return fail(u"Невалиден router.response_format: „%1“ (позволени: %2)."_s.arg(router.responseFormat,
                                                                                    formats.join(u", "_s)));
    static const QStringList modes{u"direct"_s, u"paragraphs"_s, u"whole"_s};
    static const QStringList searchModes{u"auto"_s, u"always"_s, u"never"_s};
    for (const CategoryProfile &profile : categories) {
        const QString where = u"categories.%1"_s.arg(profile.key);
        if (!modes.contains(profile.mode))
            return fail(u"Невалиден %1.mode: „%2“ (позволени: %3)."_s.arg(where, profile.mode, modes.join(u", "_s)));
        if (profile.workers.isEmpty())
            return fail(u"%1.workers е празен — нужна е поне една роля (facts, examples, risks)."_s.arg(where));
        for (const QString &role : profile.workers) {
            if (!isWorkerRole(role))
                return fail(u"Невалидна роля в %1.workers: „%2“ (позволени: facts, examples, risks)."_s.arg(where, role));
        }
        if (!searchModes.contains(profile.search))
            return fail(u"Невалиден %1.search: „%2“ (позволени: %3)."_s.arg(where, profile.search,
                                                                           searchModes.join(u", "_s)));
        for (const QString &level : profile.effort) {
            if (!reasoningLevels().contains(level))
                return fail(u"Невалидно ниво в %1.effort: „%2“ (позволени: %3)."_s.arg(where, level,
                                                                                    reasoningLevels().join(u", "_s)));
        }
        if (profile.maxTokens < 0 || profile.timeoutMs < 0)
            return fail(u"%1.max_tokens и %1.timeout_ms не може да са отрицателни."_s.arg(where));
    }
    return true;
}

ModelSpec AppConfig::webSearchModel() const
{
    for (const WorkerSlot &slot : workers) {
        if (slot.role == webSearch.searcher)
            return slot.model;
    }
    return workers.isEmpty() ? ModelSpec{} : workers.first().model;
}

ModelSpec AppConfig::routerModel() const
{
    if (router.modelRole == "judge"_L1)
        return judge;
    for (const WorkerSlot &slot : workers) {
        if (slot.role == router.modelRole)
            return slot.model;
    }
    return workers.isEmpty() ? ModelSpec{} : workers.first().model;
}

const QStringList &AppConfig::categoryKeys()
{
    static const QStringList keys{u"chat"_s, u"facts"_s, u"code"_s, u"math"_s, u"howto"_s, u"writing"_s};
    return keys;
}

QString AppConfig::categoryTitle(const QString &key)
{
    if (key == "chat"_L1)
        return u"Разговор"_s;
    if (key == "facts"_L1)
        return u"Факти и обяснения"_s;
    if (key == "code"_L1)
        return u"Код"_s;
    if (key == "math"_L1)
        return u"Математика"_s;
    if (key == "howto"_L1)
        return u"Стъпки и таблици"_s;
    if (key == "writing"_L1)
        return u"Писане"_s;
    return key;
}

QString AppConfig::categoryShortTitle(const QString &key)
{
    if (key == "facts"_L1)
        return u"Факти"_s;
    if (key == "howto"_L1)
        return u"Стъпки"_s;
    return categoryTitle(key);
}

QList<CategoryProfile> AppConfig::defaultCategories()
{
    const QStringList all{u"facts"_s, u"examples"_s, u"risks"_s};
    // facts: днешният MoA — ролите с дословните промптове; лимитите са от "orchestration".
    // chat: най-бързият worker (без „мислене“) отговаря директно, без Judge и без търсене.
    // code / math: цели отговори; усилието за „мислене“ расте с трудността.
    return {
        CategoryProfile{u"chat"_s, u"direct"_s, {u"facts"_s}, 200, 8'000, 0.7, {}, u"never"_s},
        CategoryProfile{u"facts"_s, u"paragraphs"_s, all, 0, 0, -1.0, {}, u"auto"_s},
        CategoryProfile{u"code"_s, u"whole"_s, all, 1'500, 30'000, -1.0, {u"none"_s, u"low"_s, u"medium"_s}, u"auto"_s},
        CategoryProfile{u"math"_s, u"whole"_s, all, 2'500, 45'000, -1.0, {u"low"_s, u"medium"_s, u"high"_s}, u"auto"_s},
        CategoryProfile{u"howto"_s, u"whole"_s, all, 1'200, 25'000, -1.0, {}, u"auto"_s},
        CategoryProfile{u"writing"_s, u"whole"_s, all, 1'200, 25'000, 0.8, {}, u"never"_s},
    };
}

const CategoryProfile *AppConfig::category(const QString &key) const
{
    for (const CategoryProfile &profile : categories) {
        if (profile.key == key)
            return &profile;
    }
    return nullptr;
}

const QStringList &AppConfig::reasoningLevels()
{
    static const QStringList levels{u"none"_s, u"minimal"_s, u"low"_s, u"medium"_s, u"high"_s, u"xhigh"_s, u"max"_s};
    return levels;
}

QString AppConfig::roleTitle(const QString &roleKey)
{
    for (const Prompts::WorkerRole &role : Prompts::kWorkerRoles) {
        if (role.key == roleKey)
            return role.title.toString();
    }
    return roleKey;
}

bool AppConfig::isWorkerRole(const QString &roleKey)
{
    for (const Prompts::WorkerRole &role : Prompts::kWorkerRoles) {
        if (role.key == roleKey)
            return true;
    }
    return false;
}
