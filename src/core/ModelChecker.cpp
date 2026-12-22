#include "ModelChecker.h"

#include "Prompts.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>

using namespace Qt::StringLiterals;

namespace {

constexpr int kMaxPages = 10;  // защита от безкрайна пагинация (links.next)

// Каталогът дава цени в USD за 1 токен като низ ("0.0000001"); "-1" = променлива цена.
double pricePerMillion(const QJsonValue &value)
{
    bool ok = false;
    double perToken = -1.0;
    if (value.isString()) {
        perToken = value.toString().toDouble(&ok);
    } else if (value.isDouble()) {
        perToken = value.toDouble();
        ok = true;
    }
    if (!ok || perToken < 0.0)
        return -1.0;
    return std::round(perToken * 1e6 * 1e6) / 1e6;  // без шум от плаваща запетая в JSON-а
}

QStringList stringList(const QJsonValue &value)
{
    QStringList out;
    for (const QJsonValue &v : value.toArray()) {
        if (v.isString())
            out << v.toString();
    }
    return out;
}

bool matchesAny(const QStringList &patterns, const QString &id)
{
    return std::any_of(patterns.cbegin(), patterns.cend(),
                       [&id](const QString &p) { return ModelChecker::globMatch(p, id); });
}

QString usd(double value)
{
    return u"$"_s + QString::number(value, 'f', value < 0.01 ? 6 : (value < 1.0 ? 4 : 2));
}

QString shortId(const QString &id)
{
    const QString tail = id.section(u'/', 1);
    return tail.isEmpty() ? id : tail;
}

// ---- Каталог на Concentrate (GET https://api.concentrate.ai/v1/models) ----

// {"price": {"USD": 0.07}, "units": 1000000} → USD за 1M токена; -1 при липса.
double concentratePricePerMillion(const QJsonObject &tokenPrice)
{
    const QJsonValue usd = tokenPrice.value("price"_L1).toObject().value("USD"_L1);
    if (!usd.isDouble() || usd.toDouble() < 0.0)
        return -1.0;
    double units = tokenPrice.value("units"_L1).toDouble();
    if (units <= 0.0)
        units = 1'000'000.0;
    return std::round(usd.toDouble() / units * 1e6 * 1e6) / 1e6;
}

// Unix време в милисекунди (или секунди) → дата (UTC).
QDate dateFromEpoch(const QJsonValue &value)
{
    if (!value.isDouble() || value.toDouble() <= 0.0)
        return {};
    qint64 ms = qint64(value.toDouble());
    if (ms < 100'000'000'000LL)  // секунди
        ms *= 1000;
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).date();
}

// Записът важи за всяка заявка сега: без "condition" или само с начална дата ("date_gte";
// "description" е пояснение). Връща началото (0 = без дата) или -1, ако не е базова цена:
// бъдеща дата, регион, service_tier, обем на входа (input_gte), час от деня (schedule)…
qint64 basePriceStartMs(const QJsonObject &entry, qint64 nowMs)
{
    const QJsonValue condition = entry.value("condition"_L1);
    if (condition.isUndefined() || condition.isNull())
        return 0;
    if (!condition.isObject())
        return -1;
    qint64 start = 0;
    const QJsonObject c = condition.toObject();
    for (auto it = c.constBegin(); it != c.constEnd(); ++it) {
        if (it.key() == "description"_L1)
            continue;
        if (it.key() != "date_gte"_L1 || !it.value().isDouble())
            return -1;
        qint64 ms = qint64(it.value().toDouble());
        if (ms < 100'000'000'000LL)  // секунди
            ms *= 1000;
        if (ms > nowMs)
            return -1;  // още не е в сила
        start = qMax(start, ms);
    }
    return start;
}

struct ConcentrateHost
{
    QString slug;
    double input = -1.0;
    double output = -1.0;
    int context = 0;
    bool temperature = true;
    QStringList efforts;  // поддържаните стойности на reasoning_effort
    QDate deprecated;
};

// Един запис от каталога на Concentrate. Цените и възможностите са по хостинг доставчик
// ("providers": {"deepinfra": {...}, ...}). Рутерът на Concentrate праща заявката само към
// хостове, които поддържат всичко поискано (reasoning_effort, temperature); ако няма такъв,
// сваля първо temperature, после reasoning effort. Повтаряме същия подбор, за да оценим
// цената на хоста, който реално ще отговори при routing.provider.sort = "cost".
std::optional<ModelEntry> parseConcentrateModel(const QJsonObject &o, qint64 nowMs)
{
    ModelEntry m;
    m.format = CatalogFormat::Concentrate;
    m.id = o.value("slug"_L1).toString(o.value("id"_L1).toString()).trimmed();
    if (m.id.isEmpty())
        return std::nullopt;
    m.name = o.value("display_name"_L1).toString(o.value("name"_L1).toString());
    m.author = o.value("author"_L1).toObject().value("slug"_L1).toString(o.value("owned_by"_L1).toString()).trimmed();
    m.created = o.value("created"_L1).toInteger();
    if (m.created > 100'000'000'000LL)
        m.created /= 1000;  // милисекунди → секунди (както при OpenRouter)
    const bool thinking = o.value("capabilities"_L1).toObject().value("thinking"_L1).toObject().value("supported"_L1).toBool();

    QList<ConcentrateHost> hosts;
    const QJsonObject providers = o.value("providers"_L1).toObject();
    for (auto it = providers.constBegin(); it != providers.constEnd(); ++it) {
        const QJsonObject p = it.value().toObject();
        const QJsonObject supports = p.value("supports"_L1).toObject();
        if (!supports.value("endpoint"_L1).toObject().value("chat"_L1).toBool(true)
            || !supports.value("input"_L1).toObject().value("text"_L1).toBool(true))
            continue;  // само embeddings/decisions или без текстов вход

        // Базовата цена е записът без "condition" (другите са за регион, час от деня, обем…) —
        // или по-новият, вече действащ запис само с "date_gte": след края на промоция каталогът
        // пази и стария запис без условия (напр. gemini-4-carbon: $2/$10 → $4/$20 от 2026-12-01).
        const QJsonArray pricing = p.value("pricing"_L1).toArray();
        QJsonObject base;
        qint64 baseStart = -1;
        for (const QJsonValue &entry : pricing) {
            const qint64 start = basePriceStartMs(entry.toObject(), nowMs);
            if (start > baseStart) {
                baseStart = start;
                base = entry.toObject();
            }
        }
        if (baseStart < 0)
            continue;
        const QJsonObject tokens = base.value("tokens"_L1).toObject();

        ConcentrateHost h;
        h.slug = p.value("provider_slug"_L1).toString(it.key());
        h.input = concentratePricePerMillion(tokens.value("input"_L1).toObject());
        h.output = concentratePricePerMillion(tokens.value("output"_L1).toObject());
        if (h.input < 0.0 || h.output < 0.0)
            continue;
        h.context = p.value("context_window"_L1).toInt();
        h.temperature = supports.value("temperature"_L1).toBool(true);
        const QJsonObject effort = supports.value("reasoning"_L1).toObject().value("effort"_L1).toObject();
        for (auto e = effort.constBegin(); e != effort.constEnd(); ++e) {
            if (e.value().toBool())
                h.efforts << e.key();
        }
        h.deprecated = dateFromEpoch(p.value("deprecated_at"_L1));
        hosts << h;
    }
    if (hosts.isEmpty())
        return std::nullopt;  // моделът не може да се ползва през /chat/completions

    // Хостовете с обявено оттегляне се ползват само ако други няма.
    QList<ConcentrateHost> pool;
    std::copy_if(hosts.cbegin(), hosts.cend(), std::back_inserter(pool),
                 [](const ConcentrateHost &h) { return !h.deprecated.isValid(); });
    if (pool.isEmpty()) {
        pool = hosts;
        for (const ConcentrateHost &h : std::as_const(hosts))
            m.expirationDate = qMax(m.expirationDate, h.deprecated);
    }
    const auto narrow = [&pool](auto predicate) {
        QList<ConcentrateHost> subset;
        std::copy_if(pool.cbegin(), pool.cend(), std::back_inserter(subset), predicate);
        if (!subset.isEmpty())
            pool = subset;  // никой не поддържа функцията → Concentrate я сваля
    };
    if (thinking) {
        m.reasoningDefaultOn = true;  // консервативно: каталогът не казва дали е включен по подразбиране
        for (const ConcentrateHost &h : std::as_const(pool)) {
            for (const QString &e : h.efforts) {
                if (!m.reasoningEfforts.contains(e))
                    m.reasoningEfforts << e;
            }
        }
        narrow([](const ConcentrateHost &h) { return h.efforts.contains("none"_L1); });
    }
    // Без „thinking“ моделът не мисли; с него — известно, само ако хостовете изброяват нивата.
    m.reasoningKnown = !thinking || !m.reasoningEfforts.isEmpty();
    narrow([](const ConcentrateHost &h) { return h.temperature; });

    const auto cheapest = std::min_element(pool.cbegin(), pool.cend(),
                                           [](const ConcentrateHost &a, const ConcentrateHost &b) {
                                               return a.input + a.output < b.input + b.output;
                                           });
    m.host = cheapest->slug;
    m.inputPerMillion = cheapest->input;
    m.outputPerMillion = cheapest->output;
    for (const ConcentrateHost &h : std::as_const(pool))
        m.contextLength = qMax(m.contextLength, h.context);
    if (m.contextLength == 0)
        m.contextLength = o.value("max_input_tokens"_L1).toInt();
    return m;
}

// Какво „мислене“ приема моделът според каталога → спецификацията в конфигурацията (за pickEffort).
void copyReasoning(ModelSpec &spec, const ModelEntry &entry)
{
    spec.reasoningKnown = entry.reasoningKnown;
    spec.reasoningMandatory = entry.reasoningKnown && entry.reasoningMandatory;
    spec.reasoningEfforts.clear();
    if (!entry.reasoningKnown)
        return;
    for (const QString &effort : entry.reasoningEfforts) {
        const QString level = effort.trimmed().toLower();
        if (!level.isEmpty() && !spec.reasoningEfforts.contains(level))
            spec.reasoningEfforts << level;
    }
}

} // namespace

// ---------------------------------------------------------- ModelEntry ----

bool ModelEntry::isFree() const
{
    return id.endsWith(":free"_L1) || (inputPerMillion == 0.0 && outputPerMillion == 0.0);
}

bool ModelEntry::reasoningCanBeOff() const
{
    if (reasoningMandatory)
        return false;
    return !reasoningDefaultOn || reasoningEfforts.contains("none"_L1);
}

QJsonObject ModelEntry::reasoningOffParams() const
{
    if (reasoningMandatory || !reasoningEfforts.contains("none"_L1))
        return {};
    if (format == CatalogFormat::Concentrate)
        return QJsonObject{{u"reasoning_effort"_s, u"none"_s}};  // стандартното поле на Chat Completions
    return QJsonObject{{u"reasoning"_s, QJsonObject{{u"effort"_s, u"none"_s}}}};
}

double ModelEntry::typicalCostUsd(int inputTokens, int outputTokens) const
{
    return (inputPerMillion * inputTokens + outputPerMillion * outputTokens) / 1'000'000.0;
}

// ---------------------------------------------------- ModelCheckReport ----

QString ModelCheckReport::summary() const
{
    if (!ok)
        return u"Неуспешна проверка: %1"_s.arg(error);
    QStringList names;
    for (const RoleRecommendation &rec : workers)
        names << shortId(rec.model.id);
    QString s = u"%1 модела в каталога; workers: %2"_s.arg(totalModels).arg(names.join(u", "_s));
    if (!pinnedJudge.isEmpty())
        s += u"; judge: %1 (избран ръчно)"_s.arg(shortId(pinnedJudge));
    else if (hasJudge)
        s += u"; judge: %1"_s.arg(shortId(judge.model.id));
    if (!applied)
        s += u" (препоръки — обновени са само цените)"_s;
    else if (changes.isEmpty())
        s += u" — без промени"_s;
    else
        s += u" — %1 промени"_s.arg(changes.size());
    return s;
}

QJsonObject ModelCheckReport::toJson() const
{
    const auto recJson = [](const RoleRecommendation &rec) {
        QJsonObject o{
            {u"role"_s, rec.role},
            {u"model"_s, rec.model.id},
            {u"input_price_per_m"_s, rec.model.inputPerMillion},
            {u"output_price_per_m"_s, rec.model.outputPerMillion},
            {u"context_length"_s, rec.model.contextLength},
            {u"typical_cost_usd"_s, rec.typicalCostUsd},
            {u"reason"_s, rec.reason},
        };
        if (!rec.model.host.isEmpty())
            o.insert(u"host"_s, rec.model.host);
        if (!rec.extraParams.isEmpty())
            o.insert(u"extra_params"_s, rec.extraParams);
        return o;
    };

    QJsonArray ws;
    for (const RoleRecommendation &rec : workers)
        ws.append(recJson(rec));
    QJsonObject o{
        {u"fetched_at"_s, fetchedAt.toString(Qt::ISODate)},
        {u"source_url"_s, sourceUrl},
        {u"total_models"_s, totalModels},
        {u"worker_candidates"_s, workerCandidates},
        {u"judge_candidates"_s, judgeCandidates},
        {u"workers"_s, ws},
        {u"applied"_s, applied},
    };
    if (hasJudge) {
        QJsonObject j = recJson(judge);
        j.insert(u"tier"_s, judgeTier);
        o.insert(u"judge"_s, j);
    }
    if (!warnings.isEmpty())
        o.insert(u"warnings"_s, QJsonArray::fromStringList(warnings));
    return o;
}

// -------------------------------------------------------- ModelChecker ----

ModelChecker::ModelChecker(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

ModelChecker::~ModelChecker()
{
    m_running = false;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
    }
}

void ModelChecker::refresh(const QString &configPath)
{
    if (m_running)
        return;

    m_configPath = configPath;
    ModelCheckReport failure;
    failure.configPath = configPath;
    QString error;
    if (!AppConfig::loadFile(configPath, &m_config, &error)) {
        failure.error = error;
        emit logMessage(u"✗ ModelChecker: %1"_s.arg(error));
        emit finished(failure);
        return;
    }
    const QUrl url = QUrl::fromUserInput(m_config.checker.sourceUrl);  // поддържа и локален път/file://
    if (m_config.checker.sourceUrl.isEmpty() || !url.isValid()) {
        failure.error = u"Невалиден model_checker.source_url: „%1“."_s.arg(m_config.checker.sourceUrl);
        emit logMessage(u"✗ ModelChecker: %1"_s.arg(failure.error));
        emit finished(failure);
        return;
    }

    m_running = true;
    m_pages = 0;
    m_catalog.clear();
    emit started(url.toString());
    emit logMessage(u"⟳ ModelChecker: GET %1"_s.arg(url.toString()));
    fetchPage(url);
}

void ModelChecker::cancel()
{
    if (!m_running)
        return;
    m_running = false;
    QNetworkReply *reply = m_reply.data();
    m_reply = nullptr;
    if (!reply)
        return;
    // Откачаме и reply-я, и таймера му (дете на reply-я): след cancel() веднага може да започне
    // нова проверка (напр. при смяна на доставчика), без старият отговор да ѝ се намеси.
    reply->disconnect(this);
    for (QTimer *timer : reply->findChildren<QTimer *>()) {
        timer->stop();
        timer->disconnect(this);
    }
    reply->abort();
    reply->deleteLater();
}

void ModelChecker::fetchPage(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, AppConfig::userAgent());

    m_timedOut = false;
    QNetworkReply *reply = m_nam->get(request);
    m_reply = reply;

    auto *timer = new QTimer(reply);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, this, [this, reply] {
        m_timedOut = true;
        reply->abort();
    });
    timer->start(qMax(1'000, m_config.checker.timeoutMs));
    connect(reply, &QNetworkReply::finished, this, [this, reply, timer] {
        timer->stop();
        onPageFinished(reply);
    });
}

void ModelChecker::onPageFinished(QNetworkReply *reply)
{
    reply->deleteLater();
    m_reply = nullptr;
    if (!m_running)
        return;  // отказано
    ++m_pages;

    ModelCheckReport failure;
    if (m_timedOut) {
        failure.error = u"Таймаут при изтегляне на каталога (%1 ms)."_s.arg(m_config.checker.timeoutMs);
        complete(failure);
        return;
    }
    const QByteArray body = reply->isOpen() ? reply->readAll() : QByteArray();
    if (reply->error() != QNetworkReply::NoError) {
        failure.error = u"Грешка при изтегляне на каталога: %1"_s.arg(reply->errorString());
        complete(failure);
        return;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) {
        failure.error = u"Каталогът не е валиден JSON обект (%1)."_s.arg(pe.errorString());
        complete(failure);
        return;
    }

    QString next;
    m_catalog += parseCatalog(doc.object(), &next);
    if (!next.isEmpty() && m_pages < kMaxPages) {
        const QUrl nextUrl = reply->url().resolved(QUrl(next));
        if (nextUrl.isValid() && nextUrl != reply->url()) {
            fetchPage(nextUrl);
            return;
        }
    }
    finalize();
}

void ModelChecker::finalize()
{
    ModelCheckReport report = recommend(m_catalog, m_config.checker, QDate::currentDate());
    report.fetchedAt = QDateTime::currentDateTimeUtc();
    report.sourceUrl = m_config.checker.sourceUrl;
    if (!report.ok) {
        complete(report);
        return;
    }

    // Моделите се сменят само ако каталогът е на самия доставчик — иначе ID-тата може да не
    // важат (напр. Google AI Studio с каталога на OpenRouter): тогава се опресняват само цените.
    const CatalogFormat format = m_catalog.constFirst().format;  // recommend() отхвърля празен каталог
    const AppConfig::ProviderKind kind = m_config.providerKind();
    const bool catalogFitsProvider =
        (format == CatalogFormat::OpenRouter && kind == AppConfig::ProviderKind::OpenRouter)
        || (format == CatalogFormat::Concentrate && kind == AppConfig::ProviderKind::Concentrate);
    const bool applyModels = m_config.checker.autoApply && catalogFitsProvider;
    if (m_config.checker.autoApply && !catalogFitsProvider)
        report.warnings << u"Каталогът (%1) не е на доставчика „%2“ — моделите не се сменят автоматично, "
                           u"обновени са само цените им. Препоръките са записани в \"recommendations\"."_s
                               .arg(format == CatalogFormat::Concentrate ? u"Concentrate"_s : u"OpenRouter"_s,
                                    m_config.provider.name);

    QStringList warnings;
    report.changes = applyReport(report, m_catalog, &m_config, applyModels, &warnings);
    report.warnings += warnings;
    report.applied = applyModels;
    if (m_config.judgePinned)
        report.pinnedJudge = m_config.judge.id;

    m_config.checker.lastUpdated = report.fetchedAt.toString(Qt::ISODate);
    m_config.checker.lastSummary = report.summary();
    m_config.recommendations = report.toJson();

    QString error;
    if (!m_config.saveFile(m_configPath, &error)) {
        report.ok = false;
        report.error = error;
        complete(report);
        return;
    }
    emit configUpdated(m_config);
    complete(report);
}

void ModelChecker::complete(ModelCheckReport report)
{
    m_running = false;
    report.configPath = m_configPath;
    if (report.ok) {
        emit logMessage(u"✓ ModelChecker: %1"_s.arg(report.summary()));
        for (const QString &change : std::as_const(report.changes))
            emit logMessage(u"   • "_s + change);
        for (const QString &warning : std::as_const(report.warnings))
            emit logMessage(u"   ⚠ "_s + warning);
    } else {
        emit logMessage(u"✗ ModelChecker: %1"_s.arg(report.error));
    }
    emit finished(report);
}

// ------------------------------------------------------ чисти функции ----

QList<ModelEntry> ModelChecker::parseCatalog(const QJsonObject &root, QString *nextPageUrl, const QDateTime &now)
{
    QList<ModelEntry> out;
    const QJsonArray data = root.value("data"_L1).toArray();
    out.reserve(data.size());
    const qint64 nowMs = now.toMSecsSinceEpoch();

    for (const QJsonValue &value : data) {
        const QJsonObject o = value.toObject();
        if (o.value("providers"_L1).isObject()) {  // Concentrate: цени по хостинг доставчик
            if (std::optional<ModelEntry> m = parseConcentrateModel(o, nowMs))
                out << *m;
            continue;
        }

        ModelEntry m;  // OpenRouter
        m.id = o.value("id"_L1).toString().trimmed();
        if (m.id.isEmpty())
            continue;
        m.name = o.value("name"_L1).toString();

        const QJsonObject pricing = o.value("pricing"_L1).toObject();
        m.inputPerMillion = pricePerMillion(pricing.value("prompt"_L1));
        m.outputPerMillion = pricePerMillion(pricing.value("completion"_L1));
        m.contextLength = o.value("context_length"_L1).toInt();
        m.created = o.value("created"_L1).toInteger();
        m.supportedParameters = stringList(o.value("supported_parameters"_L1));

        const QJsonObject arch = o.value("architecture"_L1).toObject();
        const QStringList inMods = stringList(arch.value("input_modalities"_L1));
        const QStringList outMods = stringList(arch.value("output_modalities"_L1));
        if (!inMods.isEmpty() || !outMods.isEmpty()) {
            m.textInput = inMods.contains("text"_L1);
            m.textOutput = outMods.contains("text"_L1);
        } else if (const QString modality = arch.value("modality"_L1).toString(); !modality.isEmpty()) {
            // по-стар формат: "text+image->text"
            m.textInput = modality.section("->"_L1, 0, 0).contains("text"_L1);
            m.textOutput = modality.section("->"_L1, 1, 1).contains("text"_L1);
        }

        const QJsonArray endpoints = o.value("endpoints"_L1).toArray();
        if (!endpoints.isEmpty()) {
            m.chatCompletions = std::any_of(endpoints.begin(), endpoints.end(), [](const QJsonValue &e) {
                return e.toString().endsWith("/chat/completions"_L1);
            });
        }
        m.isAlias = m.id.startsWith(u'~') || o.value("alias_target"_L1).isObject();
        m.expirationDate = QDate::fromString(o.value("expiration_date"_L1).toString().left(10), Qt::ISODate);

        const QJsonObject reasoning = o.value("reasoning"_L1).toObject();
        if (!reasoning.isEmpty()) {
            m.reasoningMandatory = reasoning.value("mandatory"_L1).toBool();
            m.reasoningDefaultOn = reasoning.value("default_enabled"_L1).toBool();
            m.reasoningEfforts = stringList(reasoning.value("supported_efforts"_L1));
        }
        // Известно: изброени нива, задължително „мислене“ или параметри без "reasoning" (не мисли).
        // Обект "reasoning" без нива (напр. само бюджет в токени) — неизвестно: нивото се праща както е.
        m.reasoningKnown = !m.reasoningEfforts.isEmpty() || m.reasoningMandatory
                           || (reasoning.isEmpty() && !m.supportedParameters.isEmpty()
                               && !m.supportedParameters.contains("reasoning"_L1));
        out << m;
    }

    if (nextPageUrl)
        *nextPageUrl = root.value("links"_L1).toObject().value("next"_L1).toString();
    return out;
}

ModelCheckReport ModelChecker::recommend(const QList<ModelEntry> &catalog,
                                         const ModelCheckerSettings &s,
                                         const QDate &today)
{
    ModelCheckReport r;
    r.totalModels = int(catalog.size());
    if (catalog.isEmpty()) {
        r.error = u"Каталогът с модели е празен."_s;
        return r;
    }

    const auto usable = [&](const ModelEntry &m) {
        if (!m.textInput || !m.textOutput || !m.chatCompletions || m.isAlias)
            return false;
        if (m.inputPerMillion < 0.0 || m.outputPerMillion < 0.0)
            return false;  // променлива/неизвестна цена
        const bool freeVariant = m.id.endsWith(":free"_L1);
        if (m.id.contains(u':') && !(freeVariant && s.allowFreeModels))
            return false;  // :batch, :tee и др. варианти не са за интерактивна работа
        if (!s.allowFreeModels && m.isFree())
            return false;  // безплатните имат строги лимити и често надвишават таймаута
        if (m.expirationDate.isValid() && m.expirationDate <= today.addDays(s.expiryMarginDays))
            return false;  // скоро ще бъде оттеглен
        if (!m.supportedParameters.isEmpty() && !m.supportedParameters.contains("max_tokens"_L1))
            return false;
        return m.reasoningCanBeOff();  // задължителен reasoning = скрити, скъпи output токени
    };
    const auto passesSize = [](const ModelEntry &m, const CheckerRoleCriteria &c) {
        if (c.minParamsB <= 0)
            return true;
        const int b = parameterCountB(m.id);
        return b == 0 || b >= c.minParamsB;
    };
    const auto sortByCost = [](QList<ModelEntry> &list, const CheckerRoleCriteria &c) {
        std::stable_sort(list.begin(), list.end(), [&c](const ModelEntry &a, const ModelEntry &b) {
            const double ca = a.typicalCostUsd(c.typicalInputTokens, c.typicalOutputTokens);
            const double cb = b.typicalCostUsd(c.typicalInputTokens, c.typicalOutputTokens);
            if (std::abs(ca - cb) > 1e-12)
                return ca < cb;
            return a.created > b.created;  // при равна цена — по-новият модел
        });
    };

    // ---- Workers: трите най-евтини (за типична заявка), по възможност от различни доставчици
    const CheckerRoleCriteria &wc = s.worker;
    QList<ModelEntry> candidates;
    for (const ModelEntry &m : catalog) {
        if (!usable(m) || m.contextLength < wc.minContext || !passesSize(m, wc))
            continue;
        if (wc.maxOutputPricePerM > 0.0 && m.outputPerMillion > wc.maxOutputPricePerM)
            continue;
        if (!wc.allow.isEmpty() && !matchesAny(wc.allow, m.matchKey()))
            continue;
        if (matchesAny(wc.deny, m.matchKey()))
            continue;
        candidates << m;
    }
    sortByCost(candidates, wc);
    r.workerCandidates = int(candidates.size());

    QList<ModelEntry> picked;
    QSet<QString> vendors;
    for (const ModelEntry &m : std::as_const(candidates)) {  // разнообразие = по-добър MoA
        if (picked.size() == Prompts::kWorkerCount)
            break;
        if (vendors.contains(m.vendor()))
            continue;
        vendors.insert(m.vendor());
        picked << m;
    }
    for (const ModelEntry &m : std::as_const(candidates)) {  // допълване при < 3 доставчика
        if (picked.size() == Prompts::kWorkerCount)
            break;
        const bool already = std::any_of(picked.cbegin(), picked.cend(),
                                         [&m](const ModelEntry &p) { return p.id == m.id; });
        if (!already)
            picked << m;
    }
    if (picked.size() < Prompts::kWorkerCount) {
        r.error = u"Само %1 модела отговарят на критериите за Worker (нужни са %2). "
                  u"Разшири model_checker.worker.allow или лимитите."_s
                      .arg(picked.size())
                      .arg(Prompts::kWorkerCount);
        return r;
    }
    for (int i = 0; i < Prompts::kWorkerCount; ++i) {
        const ModelEntry &m = picked.at(i);
        RoleRecommendation rec;
        rec.role = Prompts::kWorkerRoles[i].key.toString();
        rec.model = m;
        rec.extraParams = m.reasoningOffParams();
        rec.typicalCostUsd = m.typicalCostUsd(wc.typicalInputTokens, wc.typicalOutputTokens);
        rec.reason = u"най-евтин от доставчика „%1“ (%2 кандидата общо)"_s.arg(m.vendor()).arg(candidates.size());
        if (!m.host.isEmpty())
            rec.reason += u"; хост: %1"_s.arg(m.host);
        r.workers << rec;
    }

    // ---- Judge: първото приоритетно семейство с кандидати → най-евтиният в него.
    // Цената се оценява с превес на input (Judge чете много, пише < 50 токена).
    const CheckerRoleCriteria &jc = s.judge;
    const QStringList tiers = jc.allow.isEmpty() ? QStringList{u"*"_s} : jc.allow;
    for (const QString &tier : tiers) {
        QList<ModelEntry> list;
        for (const ModelEntry &m : catalog) {
            if (!usable(m) || m.contextLength < jc.minContext || !passesSize(m, jc))
                continue;
            if (jc.maxOutputPricePerM > 0.0 && m.outputPerMillion > jc.maxOutputPricePerM)
                continue;
            if (!globMatch(tier, m.matchKey()) || matchesAny(jc.deny, m.matchKey()))
                continue;
            list << m;
        }
        if (list.isEmpty())
            continue;
        sortByCost(list, jc);
        const ModelEntry &best = list.first();
        r.hasJudge = true;
        r.judgeTier = tier;
        r.judgeCandidates = int(list.size());
        r.judge.role = u"judge"_s;
        r.judge.model = best;
        r.judge.extraParams = best.reasoningOffParams();
        r.judge.typicalCostUsd = best.typicalCostUsd(jc.typicalInputTokens, jc.typicalOutputTokens);
        r.judge.reason = u"най-евтиният вход в семейството „%1“ (%2 кандидата)"_s.arg(tier).arg(list.size());
        if (!best.host.isEmpty())
            r.judge.reason += u"; хост: %1"_s.arg(best.host);
        break;
    }
    if (!r.hasJudge)
        r.warnings << u"Няма Judge кандидат по шаблоните в model_checker.judge.allow — текущият Judge се запазва."_s;

    r.ok = true;
    return r;
}

QStringList ModelChecker::applyReport(const ModelCheckReport &report,
                                      const QList<ModelEntry> &catalog,
                                      AppConfig *config,
                                      bool applyModels,
                                      QStringList *warnings)
{
    QStringList changes;
    if (!config)
        return changes;

    QHash<QString, qsizetype> byId;
    for (qsizetype i = 0; i < catalog.size(); ++i)
        byId.insert(catalog.at(i).id, i);
    const auto find = [&](const QString &id) -> const ModelEntry * {
        if (const auto it = byId.constFind(id); it != byId.constEnd())
            return &catalog.at(*it);
        // Concentrate приема и "хост/модел" ("deepinfra/qwen3.7-flash"), а каталогът е по slug.
        const QString tail = id.section(u'/', 1);
        for (const ModelEntry &m : catalog) {
            if (m.id.section(u'/', 1) == id)  // "gemini-2.5-flash-lite" ↔ "google/gemini-2.5-flash-lite"
                return &m;
            if (!tail.isEmpty() && m.id == tail)
                return &m;
        }
        return nullptr;
    };

    const auto assign = [&](ModelSpec &spec, const RoleRecommendation &rec, const QString &label) {
        if (spec.id == rec.model.id)
            return;
        changes << u"%1: %2 → %3 (%4 / %5 за 1M токена)"_s.arg(label,
                                                               spec.id.isEmpty() ? u"—"_s : spec.id,
                                                               rec.model.id,
                                                               usd(rec.model.inputPerMillion),
                                                               usd(rec.model.outputPerMillion));
        spec.id = rec.model.id;
        spec.pricing = ModelPricing{rec.model.inputPerMillion, rec.model.outputPerMillion};
        spec.extraParams = rec.extraParams;
        spec.maxTokensOverride = 0;
        copyReasoning(spec, rec.model);  // друг модел — и неизвестното се изчиства
    };
    if (applyModels) {
        for (int i = 0; i < report.workers.size() && i < config->workers.size(); ++i) {
            assign(config->workers[i].model, report.workers.at(i),
                   u"W%1 (%2)"_s.arg(i + 1).arg(AppConfig::roleTitle(config->workers[i].role)));
        }
        if (report.hasJudge && !config->judgePinned)
            assign(config->judge, report.judge, u"Judge"_s);
    }
    // Избраният от менюто „Judge“ остава — препоръката е само за информация (и за „Авто“).
    if (config->judgePinned && report.hasJudge && warnings && config->judge.id != report.judge.model.id)
        *warnings << u"Judge е избран ръчно (%1) и не се сменя; автоматичният избор би бил %2 (%3 / %4 за 1M токена)."_s
                         .arg(config->judge.id, report.judge.model.id, usd(report.judge.model.inputPerMillion),
                              usd(report.judge.model.outputPerMillion));

    // Актуални цени и за моделите, които не са сменени.
    const auto refreshPrice = [&](ModelSpec &spec, const QString &label) {
        // Decision моделите (Decisions API) не са в каталога на чат моделите — цената им остава от файла.
        if (!spec.isValid() || spec.isDecisionModel())
            return;
        const ModelEntry *e = find(spec.id);
        if (!e) {
            if (warnings)
                *warnings << u"%1: „%2“ липсва в каталога (оттеглен или с друго име)."_s.arg(label, spec.id);
            return;
        }
        // Нивата на „мислене“ — тихо (факт за модела, не избор); каталог без данни не трие ръчно вписаните.
        if (e->reasoningKnown)
            copyReasoning(spec, *e);
        if (e->inputPerMillion < 0.0 || e->outputPerMillion < 0.0)
            return;
        if (!qFuzzyCompare(1.0 + spec.pricing.inputPerMillion, 1.0 + e->inputPerMillion)
            || !qFuzzyCompare(1.0 + spec.pricing.outputPerMillion, 1.0 + e->outputPerMillion)) {
            changes << u"%1: цена %2 / %3 → %4 / %5 за 1M токена"_s.arg(label,
                                                                       usd(spec.pricing.inputPerMillion),
                                                                       usd(spec.pricing.outputPerMillion),
                                                                       usd(e->inputPerMillion),
                                                                       usd(e->outputPerMillion));
            spec.pricing = ModelPricing{e->inputPerMillion, e->outputPerMillion};
        }
    };
    for (int i = 0; i < config->workers.size(); ++i)
        refreshPrice(config->workers[i].model, u"W%1"_s.arg(i + 1));
    refreshPrice(config->judge, u"Judge"_s);
    for (JudgeOption &option : config->judgeOptions)  // цените в менюто „Judge“
        refreshPrice(option.model, u"Judge вариант „%1“"_s.arg(option.title));
    return changes;
}

bool ModelChecker::globMatch(QStringView pattern, QStringView text)
{
    // Класическо съпоставяне с връщане назад при '*'; '/' не е специален символ.
    qsizetype p = 0, t = 0, star = -1, mark = 0;
    const auto same = [](QChar a, QChar b) { return a.toCaseFolded() == b.toCaseFolded(); };
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] != u'*' && (pattern[p] == u'?' || same(pattern[p], text[t]))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == u'*') {
            star = p++;
            mark = t;
        } else if (star >= 0) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == u'*')
        ++p;
    return p == pattern.size();
}

int ModelChecker::parameterCountB(const QString &modelId)
{
    static const QRegularExpression re(u"(?:^|[-_/])(\\d+(?:\\.\\d+)?)b(?=$|[-_:.])"_s,
                                       QRegularExpression::CaseInsensitiveOption);
    const QString name = modelId.contains(u'/') ? modelId.section(u'/', 1) : modelId;
    int best = 0;
    QRegularExpressionMatchIterator it = re.globalMatch(name);
    while (it.hasNext())
        best = qMax(best, int(std::lround(it.next().captured(1).toDouble())));
    return best;
}
