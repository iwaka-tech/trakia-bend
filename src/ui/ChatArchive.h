#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

// Записаните чатове („⚙ Опции → Чатове: 💾 Записване“): всеки разговор е един Markdown файл в папка по
// избор — „2026-12-08 21-30 <първият въпрос>.md“, който се чете във всеки редактор. Функциите са чисти
// (без прозорци и без QSettings) — проверяват се с unit тестове в tst_widgets.
namespace ChatArchive {

// Един въпрос и отговорът му.
struct Turn
{
    QDateTime askedAt;
    QDateTime answeredAt;
    QString question;
    QString answer;   // markdown; празен — „Няма надежден отговор“
    QString sources;  // markdown списък с уеб връзките (може да е празен)
    QString note;     // как е получен отговорът и колко струва: „Сглобен отговор · … · $0.0089“
};

struct Chat
{
    QString app;       // името на приложението — в реда под заглавието
    QString userName;  // празно — „Въпрос“
    QString botName;
    QString provider;
    QDateTime startedAt;
    QList<Turn> turns;
};

inline constexpr int kMaxTitleLength = 60;  // знаци от първия въпрос — в заглавието и в името на файла

// Документи/Тракиа-Бенд/Чатове. В тестов режим (QStandardPaths::setTestModeEnabled) — тестова папка, за да
// не пишат тестовете в истинските документи на потребителя.
QString defaultFolder();
// „\“ пред знаците, които в средата на ред стават формат, код, връзка или HTML (\ ` * _ ~ [ ] <): името
// остава текст. За текст в началото на ред не стига („-“, „#“, „1.“ не се пипат — така имената са четими).
QString escapeMarkdown(const QString &text);
// Първият непразен ред на въпроса без излишни интервали; по-дългият се съкращава до kMaxTitleLength с „…“.
QString title(const QString &question);
// „2026-12-08 21-30 Готини ли са от SoftUni.md“: без знаците, забранени в имената на файлове (\ / : * ? " < > |),
// без управляващи знаци и без точки в края; празен въпрос — „Чат“.
QString fileName(const QDateTime &startedAt, const QString &firstQuestion);
// Целият чат: заглавие, ред с приложението, датата и доставчика, после всеки въпрос (цитат, с името на
// потребителя и часа) и отговорът (с името на бота, източниците и бележката).
QString toMarkdown(const Chat &chat);
// fileName в folder. Ако там вече има друг файл със същото име (не ownPath) — „… (2).md“, „… (3).md“ и т.н.
QString uniquePath(const QString &folder, const QString &fileName, const QString &ownPath = {});
// Един и същ файл или папка (абсолютните пътища; под Windows — без значение главни/малки букви).
bool samePath(const QString &a, const QString &b);
// Записва markdown (UTF-8) през QSaveFile и създава папката, ако я няма. При грешка връща false, а
// причината (на български, с пътя) е в *error; предишният файл остава непокътнат.
bool save(const QString &path, const QString &markdown, QString *error = nullptr);

} // namespace ChatArchive
