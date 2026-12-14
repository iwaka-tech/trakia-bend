#pragma once

// Минимален HTTP/1.1 сървър на 127.0.0.1, който имитира OpenAI-съвместим
// /chat/completions — за интеграционни тестове без реални API ключове.

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTcpServer>

#include <functional>

class QTcpSocket;

class MockLlmServer : public QObject
{
    Q_OBJECT

public:
    struct Response
    {
        int status = 200;
        QByteArray body;
        int delayMs = 0;  // за симулиране на бавен модел (таймаут)
    };
    using Handler = std::function<Response(const QJsonObject &requestBody)>;

    explicit MockLlmServer(Handler handler, QObject *parent = nullptr);
    ~MockLlmServer() override;

    bool start();
    QString baseUrl() const;  // http://127.0.0.1:<port>/v1
    const QList<QJsonObject> &requests() const { return m_requests; }
    const QList<QByteArray> &requestHeaders() const { return m_headers; }
    // Пътят на всяка заявка ("/v1/chat/completions", "/v1/responses") — в реда на requests().
    const QList<QByteArray> &requestPaths() const { return m_paths; }

    static QByteArray chatCompletion(const QString &content, int promptTokens, int completionTokens,
                                     const QString &finishReason = QStringLiteral("stop"));
    // Добавя уеб източници (message.annotations[].url_citation), както ги връщат OpenRouter
    // и Concentrate при търсене; urlAndTitle = {url, заглавие}.
    static QByteArray withCitations(const QByteArray &completion,
                                    const QList<QPair<QString, QString>> &urlAndTitle);
    // usage.completion_tokens_details.reasoning_tokens — както при модел със задължително
    // „мислене“ (reasoning токените са част от completion_tokens).
    static QByteArray withReasoningTokens(const QByteArray &completion, int reasoningTokens);
    // Отговор на Responses API (Concentrate POST /responses), както е в документацията му:
    // searches > 0 — толкова web_search_call елемента (sourceUrls са в първия) преди съобщението;
    // tool_usage.web_search.num_requests = searches (0 = моделът не е търсил);
    // costUsd >= 0 — "cost": {"total": costUsd, "byok": false}.
    static QByteArray responsesReply(const QString &text, int inputTokens, int outputTokens, int searches,
                                     const QStringList &sourceUrls = {}, double costUsd = -1.0,
                                     const QString &servedModel = QString());

private:
    void onNewConnection();
    void onReadyRead(QTcpSocket *socket);

    QTcpServer m_server;
    Handler m_handler;
    QHash<QTcpSocket *, QByteArray> m_buffers;
    QList<QJsonObject> m_requests;
    QList<QByteArray> m_headers;
    QList<QByteArray> m_paths;
};
