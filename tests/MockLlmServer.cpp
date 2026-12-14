#include "MockLlmServer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpSocket>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace {

QByteArray reasonPhrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 404: return "Not Found";
    case 429: return "Too Many Requests";
    case 500: return "Internal Server Error";
    default:  return "Status";
    }
}

} // namespace

MockLlmServer::MockLlmServer(Handler handler, QObject *parent)
    : QObject(parent)
    , m_handler(std::move(handler))
{
    connect(&m_server, &QTcpServer::newConnection, this, &MockLlmServer::onNewConnection);
}

MockLlmServer::~MockLlmServer()
{
    // Отворените сокети се трият след m_buffers (като деца на m_server/this). Без това
    // техният disconnected() handler би писал във вече унищожения m_buffers (use-after-destroy).
    const auto sockets = m_buffers.keys();
    for (QTcpSocket *socket : sockets)
        socket->disconnect(this);
    m_buffers.clear();
}

bool MockLlmServer::start()
{
    return m_server.listen(QHostAddress::LocalHost, 0);
}

QString MockLlmServer::baseUrl() const
{
    return u"http://127.0.0.1:%1/v1"_s.arg(m_server.serverPort());
}

QByteArray MockLlmServer::chatCompletion(const QString &content, int promptTokens, int completionTokens,
                                         const QString &finishReason)
{
    const QJsonObject message{{u"role"_s, u"assistant"_s}, {u"content"_s, content}};
    const QJsonObject choice{{u"index"_s, 0}, {u"message"_s, message}, {u"finish_reason"_s, finishReason}};
    const QJsonObject usage{{u"prompt_tokens"_s, promptTokens},
                            {u"completion_tokens"_s, completionTokens},
                            {u"total_tokens"_s, promptTokens + completionTokens}};
    const QJsonObject root{{u"id"_s, u"mock-1"_s},
                           {u"object"_s, u"chat.completion"_s},
                           {u"choices"_s, QJsonArray{choice}},
                           {u"usage"_s, usage}};
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray MockLlmServer::withCitations(const QByteArray &completion,
                                        const QList<QPair<QString, QString>> &urlAndTitle)
{
    QJsonObject root = QJsonDocument::fromJson(completion).object();
    QJsonArray choices = root.value("choices"_L1).toArray();
    QJsonObject choice = choices.at(0).toObject();
    QJsonObject message = choice.value("message"_L1).toObject();
    QJsonArray annotations;
    for (const auto &[url, title] : urlAndTitle) {
        annotations.append(QJsonObject{
            {u"type"_s, u"url_citation"_s},
            {u"url_citation"_s, QJsonObject{{u"url"_s, url}, {u"title"_s, title},
                                            {u"start_index"_s, 0}, {u"end_index"_s, 10}}}});
    }
    message.insert(u"annotations"_s, annotations);
    choice.insert(u"message"_s, message);
    choices.replace(0, choice);
    root.insert(u"choices"_s, choices);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray MockLlmServer::withReasoningTokens(const QByteArray &completion, int reasoningTokens)
{
    QJsonObject root = QJsonDocument::fromJson(completion).object();
    QJsonObject usage = root.value("usage"_L1).toObject();
    usage.insert(u"completion_tokens_details"_s, QJsonObject{{u"reasoning_tokens"_s, reasoningTokens}});
    root.insert(u"usage"_s, usage);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

QByteArray MockLlmServer::responsesReply(const QString &text, int inputTokens, int outputTokens, int searches,
                                         const QStringList &sourceUrls, double costUsd, const QString &servedModel)
{
    QJsonArray output;
    for (int i = 0; i < searches; ++i) {
        QJsonArray sources;
        if (i == 0) {
            for (const QString &url : sourceUrls)
                sources.append(QJsonObject{{u"type"_s, u"url"_s}, {u"url"_s, url}});
        }
        output.append(QJsonObject{
            {u"type"_s, u"web_search_call"_s},
            {u"id"_s, u"ws_%1"_s.arg(i + 1)},
            {u"status"_s, u"completed"_s},
            {u"action"_s, QJsonObject{{u"type"_s, u"search"_s}, {u"query"_s, u"mock query"_s}, {u"sources"_s, sources}}},
        });
    }
    const QJsonObject part{{u"type"_s, u"output_text"_s}, {u"text"_s, text}, {u"annotations"_s, QJsonArray{}}};
    output.append(QJsonObject{{u"type"_s, u"message"_s},
                              {u"id"_s, u"msg_1"_s},
                              {u"role"_s, u"assistant"_s},
                              {u"status"_s, u"completed"_s},
                              {u"content"_s, QJsonArray{part}}});
    const QJsonObject usage{
        {u"input_tokens"_s, inputTokens},
        {u"input_tokens_details"_s, QJsonObject{{u"cached_tokens"_s, 0}}},
        {u"output_tokens"_s, outputTokens},
        {u"output_tokens_details"_s, QJsonObject{{u"reasoning_tokens"_s, 0}}},
        {u"total_tokens"_s, inputTokens + outputTokens},
    };
    QJsonObject root{
        {u"id"_s, u"resp_mock"_s},
        {u"object"_s, u"response"_s},
        {u"model"_s, servedModel.isEmpty() ? u"mock"_s : servedModel},
        {u"status"_s, u"completed"_s},
        {u"output"_s, output},
        {u"usage"_s, usage},
        {u"tool_usage"_s, QJsonObject{{u"web_search"_s, QJsonObject{{u"num_requests"_s, searches}}}}},
    };
    if (costUsd >= 0.0)
        root.insert(u"cost"_s, QJsonObject{{u"total"_s, costUsd}, {u"byok"_s, false}});
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

void MockLlmServer::onNewConnection()
{
    while (QTcpSocket *socket = m_server.nextPendingConnection()) {
        m_buffers.insert(socket, QByteArray());
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            m_buffers.remove(socket);
            socket->deleteLater();
        });
    }
}

void MockLlmServer::onReadyRead(QTcpSocket *socket)
{
    QByteArray &buffer = m_buffers[socket];
    buffer += socket->readAll();

    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return;
    const QByteArray header = buffer.left(headerEnd);
    qsizetype contentLength = 0;
    for (const QByteArray &line : header.split('\n')) {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.toLower().startsWith("content-length:"))
            contentLength = trimmed.mid(15).trimmed().toLongLong();
    }
    if (buffer.size() < headerEnd + 4 + contentLength)
        return;  // тялото още не е пристигнало изцяло

    const QByteArray body = buffer.mid(headerEnd + 4, contentLength);
    buffer.clear();

    const QJsonObject json = QJsonDocument::fromJson(body).object();
    m_requests << json;
    m_headers << header;
    // "POST /v1/responses HTTP/1.1" → "/v1/responses"
    const QList<QByteArray> requestLine = header.left(header.indexOf("\r\n")).split(' ');
    m_paths << (requestLine.size() > 1 ? requestLine.at(1) : QByteArray());
    const Response response = m_handler(json);

    QPointer<QTcpSocket> guard(socket);
    const auto send = [guard, response] {
        if (!guard || guard->state() != QAbstractSocket::ConnectedState)
            return;  // клиентът вече е прекратил (напр. таймаут)
        QByteArray out = "HTTP/1.1 " + QByteArray::number(response.status) + ' ' + reasonPhrase(response.status)
                         + "\r\nContent-Type: application/json\r\nContent-Length: "
                         + QByteArray::number(response.body.size()) + "\r\nConnection: close\r\n\r\n"
                         + response.body;
        guard->write(out);
        guard->disconnectFromHost();
    };
    if (response.delayMs > 0)
        QTimer::singleShot(response.delayMs, socket, send);
    else
        send();
}
