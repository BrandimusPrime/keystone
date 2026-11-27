// Keystone — the signal desk. One window, one cron walk of the markets.

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSurfaceFormat>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <memory>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

struct Args {
    QString command = "open";
    QString deskPath;
    QString stateDir;
    bool installCron = false;
};

Args parseArgs(const QStringList &arguments) {
    Args args;
    for (int i = 0; i < arguments.size(); ++i) {
        const QString &token = arguments.at(i);
        if (token == "show" || token == "scan" || token == "cron" || token == "open")
            args.command = token;
        else if (token == "--json")
            continue;
        else if (token == "install" && args.command == "cron")
            args.installCron = true;
        else if ((token == "--file" || token == "--state") && i + 1 < arguments.size()) {
            if (token == "--file")
                args.deskPath = arguments.at(++i);
            else
                args.stateDir = arguments.at(++i);
        }
    }
    return args;
}

bool installCron(const QString &program, const Args &args) {
    QString wrapper = QStandardPaths::findExecutable("keystone-research");
    if (wrapper.isEmpty()) {
        const QFileInfo candidate(QDir(QFileInfo(program).absolutePath()).absoluteFilePath("../bin/keystone-research"));
        if (candidate.isFile() && candidate.isExecutable())
            wrapper = candidate.absoluteFilePath();
    }
    if (wrapper.isEmpty()) {
        QTextStream(stderr) << "keystone-research was not found; install the paper research runner first.\n";
        return false;
    }

    QString desk = args.deskPath.isEmpty() ? qEnvironmentVariable("KEYSTONE_DESK") : args.deskPath;
    if (!desk.isEmpty())
        desk = QFileInfo(desk).absoluteFilePath();
    const QString state = args.stateDir.isEmpty() ? QString() : QFileInfo(args.stateDir).absoluteFilePath();
    const QString binary = QFileInfo(program).absoluteFilePath();
    const auto quote = [](const QString &argument) {
        QString escaped = argument;
        escaped.replace("\\", "\\\\");
        escaped.replace("\"", "\\\"");
        return "\"" + escaped + "\"";
    };
    QStringList command{wrapper, "scan", "--due", "--binary", binary};
    if (!desk.isEmpty())
        command << "--desk" << desk;
    if (!state.isEmpty())
        command << "--state" << state;
    QStringList escaped;
    for (const QString &argument : command)
        escaped << quote(argument);

    const QString dir = QDir::homePath() + "/.config/systemd/user";
    QDir().mkpath(dir);
    QFile service(dir + "/keystone-scan.service");
    if (!service.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    service.write("[Unit]\nDescription=Keystone paper signal scan\n\n[Service]\nType=oneshot\nExecStart="
                  + escaped.join(' ').toUtf8() + "\n");
    service.close();
    QFile timer(dir + "/keystone-scan.timer");
    if (!timer.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    timer.write("[Unit]\nDescription=Check the Keystone scan schedule every minute\n\n"
                "[Timer]\nOnCalendar=*:*:00\nPersistent=true\nUnit=keystone-scan.service\n\n"
                "[Install]\nWantedBy=timers.target\n");
    timer.close();
    QProcess reload;
    reload.start("systemctl", {"--user", "daemon-reload"});
    reload.waitForFinished(5000);
    QProcess enable;
    enable.start("systemctl", {"--user", "enable", "--now", "keystone-scan.timer"});
    enable.waitForFinished(5000);
    if (enable.exitCode() != 0) {
        QTextStream(stderr) << enable.readAllStandardError();
        return false;
    }
    return true;
}

int runCommand(const Args &args) {
    QCoreApplication &app = *QCoreApplication::instance();
    if (args.command == "cron") {
        if (!args.installCron) {
            const Desk desk = readDesk(args.deskPath);
            bool ok = false;
            nextCron(desk.cron, QDateTime::currentDateTime(), &ok);
            QTextStream(stdout) << desk.cron << " keystone scan\n";
            return ok ? 0 : 1;
        }
        return installCron(QCoreApplication::applicationFilePath(), args) ? 0 : 1;
    }

    Backend::Launch launch;
    launch.deskPath = args.deskPath;
    launch.stateDir = args.stateDir;
    launch.requireBook = args.command == "show";
    launch.network = args.command == "scan";
    launch.loop = false;
    Backend backend(launch);
    if (args.command == "scan") {
        QObject::connect(&backend, &Backend::stepFinished, &app, &QCoreApplication::quit);
        QTimer::singleShot(0, &backend, &Backend::primaryAction);
        QTimer::singleShot(45000, &app, &QCoreApplication::quit);
        app.exec();
    }
    QTextStream out(stdout);
    out << backend.toJson();
    if (!backend.status().isEmpty()) {
        QTextStream(stderr) << backend.status() << "\n";
        return 1;
    }
    return 0;
}

} // namespace

int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i = 1; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);
    const Args args = parseArgs(arguments);

    if (args.command != "open") {
        QCoreApplication app(argc, argv);
        app.setApplicationName("keystone");
        app.setApplicationVersion("0.2.0");
        return runCommand(args);
    }

    QSurfaceFormat format;
    format.setAlphaBufferSize(8);
    QSurfaceFormat::setDefaultFormat(format);
    QQuickWindow::setDefaultAlphaBuffer(true);

    QGuiApplication app(argc, argv);
    app.setApplicationName("keystone");
    app.setApplicationVersion("0.2.0");
    // Matches the window to keystone.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon.
    app.setDesktopFileName("keystone");
    app.setWindowIcon(QIcon::fromTheme("keystone"));
    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    // KEYSTONE_GRAB saves the window offscreen and quits. The theme directory
    // is empty, so the picture uses the default accent, and the scan is the
    // sample tape. KEYSTONE_LANG points at a language file for a second look.
    const QString grabPath = qEnvironmentVariable("KEYSTONE_GRAB");
    const bool grabbing = !grabPath.isEmpty();
    std::unique_ptr<QTemporaryDir> grabTheme;
    std::unique_ptr<QTemporaryDir> grabState;
    std::unique_ptr<QTemporaryDir> grabLang;
    QString languageFile = qEnvironmentVariable("KEYSTONE_LANG");
    if (grabbing) {
        grabTheme = std::make_unique<QTemporaryDir>();
        grabState = std::make_unique<QTemporaryDir>();
        grabLang = std::make_unique<QTemporaryDir>();
        if (!grabTheme->isValid() || !grabState->isValid() || !grabLang->isValid())
            return 1;
        if (languageFile.isEmpty()) {
            languageFile = grabLang->path() + "/language";
            QFile language(languageFile);
            if (!language.open(QIODevice::WriteOnly | QIODevice::Truncate))
                return 1;
            language.write("en\n");
        }
    }

    Translator translator(grabbing ? languageFile : QString());
    app.installTranslator(&translator);

    Theme theme(grabbing ? grabTheme->path() : QString());
    Backend::Launch launch;
    launch.deskPath = args.deskPath;
    launch.stateDir = grabbing && args.stateDir.isEmpty() ? grabState->path() : args.stateDir;
    launch.loop = true;
    launch.network = !grabbing;
    Backend backend(launch);
    QObject::connect(&translator, &Translator::changed, &backend, &Backend::retranslate);

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.rootContext()->setContextProperty("grabbing", grabbing);
    engine.rootContext()->setContextProperty("openSources", qEnvironmentVariable("KEYSTONE_OPEN_SOURCES"));
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first()))
        window->setColor(Qt::transparent);

    if (grabbing) {
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        backend.primaryAction();
        backend.setFilter("Short");
        const bool shortSide = backend.signalCount() == 4 && backend.filter() == "Short";
        backend.setFilter("");
        backend.setAsset("Forex");
        const bool forex = backend.signalCount() == 4 && backend.assetId() == "Forex";
        backend.setAsset("");
        backend.nextMarket();
        const bool market = backend.market() == "GLBX.MDP3";
        backend.setMarket("");
        if (backend.signalCount() != 11 || !backend.status().isEmpty() || !shortSide || !forex || !market) {
            QTextStream(stderr) << "sample desk failed: signals " << backend.signalCount()
                                << " status " << backend.status() << " market " << backend.market() << "\n";
            return 1;
        }
        const auto press = [window](Qt::Key key) {
            QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier);
            QKeyEvent up(QEvent::KeyRelease, key, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &down);
            QCoreApplication::sendEvent(window, &up);
        };
        QTimer::singleShot(150, &app, [window, grabPath, &app, &backend, press] {
            window->requestActivate();
            press(Qt::Key_3);
            const bool keyFiltered = backend.filter() == "Short" && backend.signalCount() == 4;
            press(Qt::Key_1);
            const bool keyCleared = backend.filter().isEmpty() && backend.signalCount() == 11;
            press(Qt::Key_4);
            const bool keyForex = backend.assetId() == "Forex" && backend.signalCount() == 4;
            press(Qt::Key_7);
            const bool keyDex = backend.assetId() == "Dex" && backend.signalCount() == 0;
            press(Qt::Key_0);
            const bool keyAssets = backend.assetId().isEmpty() && backend.signalCount() == 11;
            if (!keyForex || !keyDex || !keyAssets) {
                QTextStream(stderr) << "keys did not filter forex\n";
                app.exit(1);
                return;
            }
            if (!keyFiltered || !keyCleared) {
                QTextStream(stderr) << "keys did not filter the desk\n";
                app.exit(1);
                return;
            }
            if (!window->grabWindow().save(grabPath)) {
                QTextStream(stderr) << "could not save " << grabPath << "\n";
                app.exit(1);
                return;
            }
            app.quit();
        });
    }

    return app.exec();
}
