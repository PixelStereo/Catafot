// The file of what is made by hand: written whole or not at all, versioned, and never lost to a file that cannot be read.
#include "Project.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <cstdio>

static int failures = 0;
#define CHECK(cond)                                                                                            \
    do {                                                                                                       \
        if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); ++failures; }       \
    } while (0)

static void write(const QString &path, const QByteArray &bytes) { QFile f(path); f.open(QIODevice::WriteOnly); f.write(bytes); }

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("synop.json"));
    QString problem;

    // Nothing yet: empty, and nothing to say
    CHECK(project::load(path, &problem).isEmpty() && problem.isEmpty());

    // Written, read back with its version, and no temporary file left
    QString error;
    CHECK(project::save(path, QJsonObject{{"registry", QJsonObject{{"a", 1}}}}, &error));
    const QJsonObject back = project::load(path, &problem);
    CHECK(problem.isEmpty());
    CHECK(back.value("registry").toObject().value("a").toInt() == 1);
    CHECK(back.value("version").toInt() == project::kVersion);
    CHECK(QDir(dir.path()).entryList(QDir::Files).size() == 1);

    // A second save replaces the first whole
    CHECK(project::save(path, QJsonObject{{"registry", QJsonObject{{"a", 2}}}}));
    CHECK(project::load(path).value("registry").toObject().value("a").toInt() == 2);

    // A file of the first Synop, with no version, is read
    write(path, "{\"registry\":{\"a\":3}}");
    CHECK(project::load(path, &problem).value("registry").toObject().value("a").toInt() == 3 && problem.isEmpty());

    // Damaged: put aside with its bytes, the reason said, and the next save starts from nothing
    write(path, "{\"registry\": {");
    CHECK(project::load(path, &problem).isEmpty());
    CHECK(!problem.isEmpty());
    CHECK(!QFile::exists(path));
    QFile aside(path + QStringLiteral(".unreadable"));
    CHECK(aside.open(QIODevice::ReadOnly) && aside.readAll() == "{\"registry\": {");
    aside.close();

    // Made by a newer Synop: kept as it is, not overwritten by this one
    write(path, "{\"version\":99,\"registry\":{}}");
    problem.clear();
    CHECK(project::load(path, &problem).isEmpty() && problem.contains(QStringLiteral("newer")));
    CHECK(!QFile::exists(path));

    // A path that cannot be written says why, and the file that is there stays
    CHECK(project::save(path, QJsonObject{{"registry", QJsonObject()}}));
    CHECK(!project::save(dir.filePath(QStringLiteral("no/such/folder/synop.json")), QJsonObject(), &error) && !error.isEmpty());
    CHECK(QFile::exists(path));

    // A file kept under a former name is copied once, never over a file that is there
    {
        QTemporaryDir other;
        const QString former = other.filePath(QStringLiteral("catafot.json")), target = other.filePath(QStringLiteral("synop.json"));
        write(former, "{\"registry\":{\"a\":7}}");
        CHECK(project::adopt(former, target));
        CHECK(QFile::exists(former)); // the old one stays
        CHECK(project::load(target).value("registry").toObject().value("a").toInt() == 7);
        write(former, "{\"registry\":{\"a\":8}}");
        CHECK(!project::adopt(former, target));
        CHECK(project::load(target).value("registry").toObject().value("a").toInt() == 7);
        CHECK(!project::adopt(other.filePath(QStringLiteral("none.json")), other.filePath(QStringLiteral("x.json"))));
    }
    std::printf(failures ? "%d failure(s)\n" : "project: ok\n", failures);
    return failures ? 1 : 0;
}
