#include "ChatArchive.h"

#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringList>

using namespace Qt::StringLiterals;

namespace {

QString longDate(const QDate &date)
{
    return QLocale(QLocale::Bulgarian, QLocale::Bulgaria).toString(date, u"d MMMM yyyy"_s) + u" г."_s;
}

// Часът на въпроса или отговора; ако денят е друг (разговор след полунощ) — и датата.
QString timeText(const QDateTime &at, const QDate &chatDay)
{
    if (!at.isValid())
        return {};
    return at.date() == chatDay ? at.toString(u"HH:mm"_s) : at.toString(u"d.MM HH:mm"_s);
}

QString questionsText(qsizetype count)
{
    return count == 1 ? u"1 въпрос"_s : u"%1 въпроса"_s.arg(count);
}

// Заглавието е първият ред на въпроса — markdown, както и самият въпрос в цитата. Само „#“ в края получава
// „\“: иначе е затваряща последователност на заглавието („# Какво е #“) и изчезва при показване.
QString headingText(const QString &title)
{
    qsizetype start = title.size();
    while (start > 0 && title.at(start - 1) == u'#')
        --start;
    if (start == title.size() || (start > 0 && title.at(start - 1) != u' '))
        return title;
    QString text = title;
    text.insert(start, u'\\');
    return text;
}

// Въпросът като markdown цитат (и празните редове в него).
QString quoted(const QString &text)
{
    QStringList lines = text.trimmed().split(u'\n');
    for (QString &line : lines) {
        if (line.endsWith(u'\r'))
            line.chop(1);
        line = line.isEmpty() ? u">"_s : u"> "_s + line;
    }
    return lines.join(u'\n');
}

} // namespace

QString ChatArchive::defaultFolder()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::isTestModeEnabled()
                                                        ? QStandardPaths::AppLocalDataLocation
                                                        : QStandardPaths::DocumentsLocation);
    if (base.isEmpty())
        base = QDir::homePath();
    return QDir::cleanPath(QDir(base).filePath(u"Тракиа-Бенд/Чатове"_s));
}

QString ChatArchive::escapeMarkdown(const QString &text)
{
    // Само знаците, които в средата на ред стават формат, код, връзка или HTML. „-“, „+“, „.“, „#“ и т.н.
    // значат нещо само в началото на ред — там имената не стоят, така че „Тракиа-Бенд“ и „C++“ остават четими.
    static constexpr QStringView kInline = u"\\`*_~[]<";
    QString escaped;
    escaped.reserve(text.size() + 8);
    for (const QChar c : text) {
        if (kInline.contains(c))
            escaped += u'\\';
        escaped += c;
    }
    return escaped;
}

QString ChatArchive::title(const QString &question)
{
    QString line;
    for (const QString &candidate : question.split(u'\n')) {
        line = candidate.simplified();
        if (!line.isEmpty())
            break;
    }
    if (line.size() <= kMaxTitleLength)
        return line;
    // Място за „…“; ако може — до края на дума.
    int cut = kMaxTitleLength - 1;
    const int space = int(line.lastIndexOf(u' ', cut));
    if (space >= kMaxTitleLength / 2)
        cut = space;
    else if (line.at(cut - 1).isHighSurrogate())
        --cut;  // без половин емоджи
    return line.left(cut).trimmed() + u'…';
}

QString ChatArchive::fileName(const QDateTime &startedAt, const QString &firstQuestion)
{
    static constexpr QStringView kForbidden = u"\\/:*?\"<>|";
    QString name;
    for (const QChar c : title(firstQuestion)) {
        const QChar::Category category = c.category();
        if (kForbidden.contains(c) || category == QChar::Other_Control || category == QChar::Other_PrivateUse)
            name += u' ';
        else
            name += c;
    }
    name = name.simplified();
    while (name.endsWith(u'.') || name.endsWith(u' '))  // Windows не позволява точка или интервал в края
        name.chop(1);
    if (name.isEmpty())
        name = u"Чат"_s;
    return startedAt.toString(u"yyyy-MM-dd HH-mm"_s) + u' ' + name + u".md"_s;
}

QString ChatArchive::toMarkdown(const Chat &chat)
{
    const QDate day = chat.startedAt.date();
    const QString user = chat.userName.trimmed().isEmpty() ? u"Въпрос"_s : escapeMarkdown(chat.userName.trimmed());
    const QString bot = escapeMarkdown(chat.botName.trimmed());
    QString heading = chat.turns.isEmpty() ? QString() : title(chat.turns.constFirst().question);
    if (heading.isEmpty())
        heading = u"Чат"_s;

    QStringList meta;
    if (!chat.app.trimmed().isEmpty())
        meta << escapeMarkdown(chat.app.trimmed());
    if (day.isValid())
        meta << longDate(day);
    if (!chat.provider.trimmed().isEmpty())
        meta << escapeMarkdown(chat.provider.trimmed());
    meta << questionsText(chat.turns.size());

    QString markdown = u"# "_s + headingText(heading) + u"\n\n*"_s + meta.join(u" · "_s) + u"*\n"_s;
    for (const Turn &turn : chat.turns) {
        markdown += u"\n---\n\n"_s;
        const QString asked = timeText(turn.askedAt, day);
        markdown += u"**"_s + user + u"**"_s + (asked.isEmpty() ? QString() : u" · "_s + asked) + u"\n\n"_s;
        markdown += quoted(turn.question) + u"\n\n"_s;
        const QString answered = timeText(turn.answeredAt, day);
        if (!bot.isEmpty())
            markdown += u"**"_s + bot + u"**"_s + (answered.isEmpty() ? QString() : u" · "_s + answered) + u"\n\n"_s;
        markdown += (turn.answer.trimmed().isEmpty() ? u"_Няма надежден отговор._"_s : turn.answer.trimmed()) + u'\n';
        if (!turn.sources.trimmed().isEmpty())
            markdown += u'\n' + turn.sources.trimmed() + u'\n';
        if (!turn.note.trimmed().isEmpty())
            markdown += u"\n*"_s + turn.note.trimmed() + u"*\n"_s;
    }
    return markdown;
}

bool ChatArchive::samePath(const QString &a, const QString &b)
{
    if (a.trimmed().isEmpty() || b.trimmed().isEmpty())
        return false;
    const QString left = QDir::cleanPath(QFileInfo(a).absoluteFilePath());
    const QString right = QDir::cleanPath(QFileInfo(b).absoluteFilePath());
#ifdef Q_OS_WIN
    return left.compare(right, Qt::CaseInsensitive) == 0;
#else
    return left == right;
#endif
}

QString ChatArchive::uniquePath(const QString &folder, const QString &fileName, const QString &ownPath)
{
    const QDir dir(folder);
    const QFileInfo info(fileName);
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QString() : u"."_s + info.suffix();
    QString candidate = QDir::cleanPath(dir.filePath(fileName));
    // Друг разговор със същото име (същата минута и същият въпрос) — „ (2)“, „ (3)“…; своят файл се презаписва.
    for (int n = 2; n < 1000 && QFileInfo::exists(candidate) && !samePath(candidate, ownPath); ++n)
        candidate = QDir::cleanPath(dir.filePath(u"%1 (%2)%3"_s.arg(base, QString::number(n), suffix)));
    return candidate;
}

bool ChatArchive::save(const QString &path, const QString &markdown, QString *error)
{
    const auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    const QString shown = QDir::toNativeSeparators(path);
    const QString folder = QFileInfo(path).absolutePath();
    if (!QDir().mkpath(folder))
        return fail(u"папката „%1“ не може да се създаде"_s.arg(QDir::toNativeSeparators(folder)));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(u"„%1“ не може да се запише: %2"_s.arg(shown, file.errorString()));
    const QByteArray bytes = markdown.toUtf8();
    if (file.write(bytes) != bytes.size()) {
        const QString why = file.errorString();
        file.cancelWriting();
        return fail(u"„%1“ не може да се запише: %2"_s.arg(shown, why));
    }
    if (!file.commit())
        return fail(u"„%1“ не може да се запише: %2"_s.arg(shown, file.errorString()));
    if (error)
        error->clear();
    return true;
}
