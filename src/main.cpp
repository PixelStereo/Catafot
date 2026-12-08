// Synop: the Device Manager of pxs-qt, as an application. See Manager.h.
#include "Manager.h"
#include "Project.h"

#include <pxs/Theme.h>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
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
    Manager manager(devices, sender);
    manager.setWindowTitle(QStringLiteral(SYNOP_NAME));
    manager.resize(1100, 700);

    // What was made by hand is kept: the devices and the DMX outputs
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    const QString file = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/synop.json");
    // Named Catafot before: its file is taken over the first time
    project::adopt(QFileInfo(file).dir().absoluteFilePath(QStringLiteral("../Catafot/catafot.json")), file);
    QString problem;
    const QJsonObject o = project::load(file, &problem);
    if (!problem.isEmpty()) qWarning("%s", qPrintable(problem));
    if (!o.isEmpty()) {
        QList<pxs::dmx::Output> outputs;
        for (const auto &v : o.value("dmx_outputs").toArray()) outputs.append(pxs::dmx::Output::fromJson(v.toObject()));
        manager.setOutputs(outputs);
        manager.timecodes().fromJson(o.value("timecodes").toObject());
        devices.fromJson(o.value("registry").toObject());
        manager.loadTimeline(o.value("timeline").toObject());
        manager.loadOscInput(o.value("osc_input").toObject());
    }
    devices.setApplicationMidi(QStringLiteral("Synop")); // its own ports for others to see: "Synop Midi In" / "Out"
    QTimer save;
    save.setSingleShot(true);
    save.setInterval(500);
    QObject::connect(&save, &QTimer::timeout, [&] {
        QJsonArray outputs;
        for (const auto &o : manager.outputs()) outputs.append(o.toJson());
        QString error;
        if (!project::save(file, QJsonObject{{"registry", devices.toJson()}, {"dmx_outputs", outputs}, {"timecodes", manager.timecodes().toJson()}, {"timeline", manager.timeline().toJson()}, {"osc_input", manager.oscInputJson()}}, &error))
            qWarning("Not saved: %s", qPrintable(error));
    });
    QObject::connect(&devices, &pxs::devices::Devices::changed, &save, QOverload<>::of(&QTimer::start));
    manager.changed = [&] { save.start(); };
    devices.startDiscovery();

    manager.show();
    if (app.arguments().contains(QStringLiteral("--check"))) return 0; // builds, starts and opens its window
    return app.exec();
}
