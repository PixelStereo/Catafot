// Synop: a device manager as an application. See SynopWindow.h.
#include "Project.h"
#include "SynopWindow.h"

#include <Fields.h>
#include <pxs/Theme.h>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QStandardPaths>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Synop"));
    app.setApplicationDisplayName(QStringLiteral(SYNOP_NAME));
    pxs::apply(app, pxs::graphite());
    ignoreWheelOnFields(&app); // the wheel scrolls, it never changes a value

    pxs::devices::Devices devices(QStringLiteral("Synop"));
    pxs::dmx::Sender sender;
    QTimer save; // before the window: it may still say it changed while it closes
    SynopWindow window(devices, sender);
    window.setWindowTitle(QStringLiteral(SYNOP_NAME));
    window.resize(1100, 700);

    // What was made by hand is kept: the devices and the DMX outputs
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    const QString file = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/synop.json");
    // Named Catafot before: its file is taken over the first time
    project::adopt(QFileInfo(file).dir().absoluteFilePath(QStringLiteral("../Catafot/catafot.json")), file);
    QString problem;
    const QJsonObject o = project::load(file, &problem);
    if (!problem.isEmpty()) qWarning("%s", qPrintable(problem));
    window.fromJson(o);
    devices.setApplicationMidi(QStringLiteral("Synop")); // its own ports for others to see: "Synop Midi In" / "Out"
    save.setSingleShot(true);
    save.setInterval(500);
    const auto write = [&] {
        QString error;
        if (!project::save(file, window.toJson(), &error)) qWarning("Not saved: %s", qPrintable(error));
    };
    QObject::connect(&save, &QTimer::timeout, write);
    window.changed = [&] { save.start(); };
    devices.startDiscovery();

    window.show();
    if (app.arguments().contains(QStringLiteral("--check"))) return 0; // builds, starts and opens its window
    const int code = app.exec();
    if (save.isActive()) write(); // an edit made just before quitting
    return code;
}
