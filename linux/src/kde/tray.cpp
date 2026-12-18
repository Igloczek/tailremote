#include <KStatusNotifierItem>
#include <QApplication>
#include <QDBusConnection>
#include <QMenu>
#include <QProcess>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("tailremote");
    app.setApplicationDisplayName("TailRemote");
    app.setDesktopFileName("tailremote");
    app.setQuitOnLastWindowClosed(false);
    if (!QDBusConnection::sessionBus().registerService("org.tailremote.Tray"))
        return 0;

    QProcess panel;
    KStatusNotifierItem item;
    item.setTitle("TailRemote");
    item.setIconByName("tailremote");
    item.setToolTip("tailremote", "TailRemote", "Show or hide the device list");
    item.setStatus(KStatusNotifierItem::Active);
    item.setStandardActionsEnabled(false);
    auto *menu = new QMenu;
    auto toggle = [&panel]() {
        if (panel.state() == QProcess::NotRunning)
            panel.start(QCoreApplication::applicationDirPath() + "/tailremote", {"panel"});
        else
            panel.terminate();
    };
    QObject::connect(&item, &KStatusNotifierItem::activateRequested, &app, toggle);
    auto *action = menu->addAction("Open TailRemote", &app, toggle);
    QObject::connect(&panel, &QProcess::stateChanged, action, [action](QProcess::ProcessState state) {
        action->setText(state == QProcess::NotRunning ? "Open TailRemote" : "Hide TailRemote");
    });
    menu->addSeparator();
    menu->addAction("Quit Tray Icon", &app, &QApplication::quit);
    item.setContextMenu(menu);
    QObject::connect(&app, &QApplication::aboutToQuit, [&panel]() {
        if (panel.state() != QProcess::NotRunning) {
            panel.terminate();
            panel.waitForFinished(1000);
        }
    });
    return app.exec();
}
