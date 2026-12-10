#pragma once

#include <QImage>
#include <QString>

// Профилите в разговора („⚙ Опции → 🧑 Профили“): име и снимка — твоите до всеки въпрос, на бота — над
// всеки отговор. Избраната картинка се завърта по EXIF (снимки от телефон), от нея се изрязва квадрат
// от средата, смалява се до kStoredSide и се пази като PNG копие в папката на конфигурацията
// (avatars/user.png и avatars/bot.png). Така оригиналът може да се мести или трие.
// Функциите са чисти (без прозорци и без QSettings) — проверяват се с unit тестове в tst_widgets.
namespace Avatar {

enum class Role { User, Bot };

inline constexpr int kStoredSide = 256;     // страната на запазеното копие; по-малките не се уголемяват
inline constexpr int kDecodeSide = 1024;    // огромните снимки се декодират смалени (по късата страна)
inline constexpr int kMaxNameLength = 40;   // имената от „Имена…“, в знаци

QString roleKey(Role role);          // "user" | "bot"
QString settingsKey(Role role);      // "ui/avatar_user" | "ui/avatar_bot" — пътят на запазеното копие
QString nameSettingsKey(Role role);  // "ui/user_name" | "ui/bot_name"
QString defaultBotName();            // „Тракиа-Бенд“ (името на приложението), докато не е избрано друго
// Име за показване и за моделите: без управляващи и частни знаци (маркерите на снимките са U+E000…),
// новите редове стават интервали, излишните интервали се махат; до kMaxNameLength знака. Празно = без име.
QString cleanName(const QString &name);
QString storageDirectory();          // <папката на конфигурацията>/avatars
QString storagePath(Role role);      // storageDirectory()/user.png | bot.png
QString fileDialogFilter();          // „Картинки (*.png *.jpg …)“ — само форматите, които Qt чете тук
QString formatNames();               // „PNG, JPEG, GIF, BMP“ — същите, за подсказки и грешки

// Квадрат от средата, плавно смален до maxSide (по-малък не се уголемява). Празна картинка → празна.
QImage squareCrop(const QImage &image, int maxSide);
// Кръгла снимка pixels × pixels: квадрат от средата, прозрачни ъгли, изгладен ръб. Празна → празна.
QImage circular(const QImage &image, int pixels);
// Чете картинка (при GIF — първия кадър), завъртяна по EXIF. При грешка връща празна картинка, а
// причината (на български, с името на файла) е в *error.
QImage readImage(const QString &path, QString *error = nullptr);
// source → квадрат от средата до kStoredSide → PNG в target (папката се създава). Записът е през
// QSaveFile: при грешка предишният target остава непокътнат и не остава полузаписан файл.
bool importFile(const QString &source, const QString &target, QString *error = nullptr);

} // namespace Avatar
