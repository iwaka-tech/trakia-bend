#include "AppConfig.h"
#include "MainWindow.h"

#include <QApplication>
#include <QFont>
#include <QLibraryInfo>
#include <QLocale>
#include <QNetworkProxyFactory>
#include <QStyleFactory>
#include <QTranslator>

using namespace Qt::StringLiterals;

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(u"MoALab"_s);
    QApplication::setApplicationName(u"MoAOrchestrator"_s);
    QApplication::setApplicationVersion(u"1.0.0"_s);
    QApplication::setStyle(QStyleFactory::create(u"Fusion"_s));

    QFont font = QApplication::font();
    font.setPointSizeF(qMax(font.pointSizeF(), 10.0));
    QApplication::setFont(font);

    // Стандартните диалози на Qt (бутони OK/Cancel и т.н.) — на български, като останалия UI.
    QTranslator qtTranslator;
    if (qtTranslator.load(QLocale(QLocale::Bulgarian, QLocale::Bulgaria), u"qt"_s, u"_"_s,
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QApplication::installTranslator(&qtTranslator);

    // Корпоративни proxy сървъри: ползваме системните настройки.
    QNetworkProxyFactory::setUseSystemConfiguration(true);

    // --config <път> | models_config.json до .exe | %LOCALAPPDATA%/MoALab/MoAOrchestrator/
    const QString configPath = AppConfig::resolveConfigPath(QApplication::arguments());

    MainWindow window(configPath);
    window.show();
    return QApplication::exec();
}
