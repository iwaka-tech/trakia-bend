#pragma once

// ModelChecker — ценови одит на моделите.
//
// GET към каталог на OpenRouter (https://openrouter.ai/api/v1/models) или на Concentrate
// (https://api.concentrate.ai/v1/models) — форматът се разпознава автоматично; URL-ът е
// конфигурируем, вкл. file://. Филтриране по актуални цени, контекст, режим на reasoning
// и срок на валидност, избор на най-изгодните модели за трите Worker роли (различни
// автори) и за Judge (приоритетни семейства, минимална цена с превес на input токените)
// и запис в models_config.json.

#include "AppConfig.h"

#include <QDate>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

enum class CatalogFormat
{
    OpenRouter,   // id = "vendor/model"; една цена на модел
    Concentrate,  // id = slug ("qwen3.7-flash"); цени и възможности по хостинг доставчик
};

struct ModelEntry
{
    CatalogFormat format = CatalogFormat::OpenRouter;
    QString id;      // точно както се праща в "model"
    QString author;  // Concentrate: author.slug ("alibaba"); OpenRouter: празно (вендорът е в id)
    QString host;    // Concentrate: хостът с най-ниска цена ("deepinfra"); за информация
    QString name;
    double inputPerMillion = -1.0;   // USD / 1M входни токена (-1 = неизвестна/променлива)
    double outputPerMillion = -1.0;
    int contextLength = 0;
    qint64 created = 0;
    QStringList supportedParameters;
    bool textInput = true;
    bool textOutput = true;
    bool chatCompletions = true;  // поддържа /chat/completions
    bool isAlias = false;         // "~vendor/...-latest" псевдоними
    QDate expirationDate;

    bool reasoningMandatory = false;
    bool reasoningDefaultOn = false;
    QStringList reasoningEfforts;
    // Каталогът казва какво „мислене“ приема моделът: изброени нива, задължително „мислене“ или изрично
    // без такова (тогава reasoningEfforts е празен). Записва се в спецификацията на модела (pickEffort).
    bool reasoningKnown = false;

    QString vendor() const { return author.isEmpty() ? id.section(u'/', 0, 0) : author; }
    // Срещу него се проверяват шаблоните allow/deny: "vendor/model" и в двата формата.
    QString matchKey() const { return author.isEmpty() ? id : author + u'/' + id; }
    bool isFree() const;
    // Може ли моделът да работи без скрити „мисловни“ токени (те се таксуват като output).
    bool reasoningCanBeOff() const;
    // Параметри за изключване на reasoning, ако моделът поддържа effort "none":
    // OpenRouter — {"reasoning": {"effort": "none"}}; Concentrate — {"reasoning_effort": "none"}.
    QJsonObject reasoningOffParams() const;
    double typicalCostUsd(int inputTokens, int outputTokens) const;
};

struct RoleRecommendation
{
    QString role;  // facts | examples | risks | judge
    ModelEntry model;
    QJsonObject extraParams;
    double typicalCostUsd = 0.0;  // за типична заявка от тази роля
    QString reason;
};

struct ModelCheckReport
{
    bool ok = false;
    QString error;
    QString sourceUrl;
    QString configPath;
    QDateTime fetchedAt;
    int totalModels = 0;
    int workerCandidates = 0;
    int judgeCandidates = 0;
    QList<RoleRecommendation> workers;
    bool hasJudge = false;
    RoleRecommendation judge;
    QString judgeTier;   // шаблонът, по който е избран Judge
    QString pinnedJudge;   // Judge, избран ръчно (judge.pinned) — препоръката не го сменя
    bool applied = false;  // моделите са сменени в конфигурацията
    QStringList changes;   // човешки четими промени
    QStringList warnings;

    QString summary() const;
    QJsonObject toJson() const;
};

Q_DECLARE_METATYPE(ModelCheckReport)

class ModelChecker : public QObject
{
    Q_OBJECT

public:
    explicit ModelChecker(QObject *parent = nullptr);
    ~ModelChecker() override;

    bool isRunning() const { return m_running; }

    // Асинхронно: зарежда configPath, тегли каталога, избира модели, записва файла.
    void refresh(const QString &configPath);
    void cancel();

    // ---- Чисти функции (без мрежа) -------------------------------------
    // Форматът (OpenRouter или Concentrate) се разпознава по записите в "data".
    // now: от кога важат цените на Concentrate с начална дата ("date_gte", напр. края на промоция).
    static QList<ModelEntry> parseCatalog(const QJsonObject &root, QString *nextPageUrl = nullptr,
                                          const QDateTime &now = QDateTime::currentDateTimeUtc());
    static ModelCheckReport recommend(const QList<ModelEntry> &catalog,
                                      const ModelCheckerSettings &settings,
                                      const QDate &today);
    // Прилага препоръките (ако applyModels) и обновява цените на конфигурираните модели.
    static QStringList applyReport(const ModelCheckReport &report,
                                   const QList<ModelEntry> &catalog,
                                   AppConfig *config,
                                   bool applyModels,
                                   QStringList *warnings);
    static bool globMatch(QStringView pattern, QStringView text);  // '*' и '?', без значение от регистъра
    static int parameterCountB(const QString &modelId);           // "...-24b-..." → 24; 0 = неизвестно

signals:
    void started(const QString &url);
    void finished(const ModelCheckReport &report);
    void configUpdated(const AppConfig &config);
    void logMessage(const QString &line);

private:
    void fetchPage(const QUrl &url);
    void onPageFinished(QNetworkReply *reply);
    void finalize();
    void complete(ModelCheckReport report);

    QNetworkAccessManager *m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;
    bool m_running = false;
    bool m_timedOut = false;
    int m_pages = 0;
    QString m_configPath;
    AppConfig m_config;
    QList<ModelEntry> m_catalog;
};
