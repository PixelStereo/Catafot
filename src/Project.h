// What is made by hand is kept in one JSON file. Written through a temporary file that replaces it only once complete (a crash or a full
// disk leaves the previous one), with a version of the format; one that cannot be read is put aside, never overwritten without a trace.
#pragma once
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace project {
constexpr int kVersion = 1;

// False: not written (the reason in `error`); the file on disk is then what it was
inline bool save(const QString &path, QJsonObject content, QString *error = nullptr)
{
    content.insert(QStringLiteral("version"), kVersion);
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly) || out.write(QJsonDocument(content).toJson()) < 0 || !out.commit()) {
        if (error) *error = out.errorString();
        return false;
    }
    return true;
}

// A file kept under a former name of the application (Catafot) comes along: copied, the old one left where it is, and only
// when there is no file yet. True when it was copied
inline bool adopt(const QString &former, const QString &path)
{
    return !QFile::exists(path) && QFile::exists(former) && QFile::copy(former, path);
}

// The content of the file; empty when there is none. One that is not a project (damaged, or made by a newer Synop) is moved to
// "<name>.unreadable" and the reason goes in `problem`
inline QJsonObject load(const QString &path, QString *problem = nullptr)
{
    QFile in(path);
    if (!in.exists()) return {};
    QString why;
    if (!in.open(QIODevice::ReadOnly)) why = in.errorString();
    else {
        QJsonParseError parse;
        const QJsonDocument doc = QJsonDocument::fromJson(in.readAll(), &parse);
        in.close();
        if (parse.error != QJsonParseError::NoError || !doc.isObject()) why = parse.error != QJsonParseError::NoError ? parse.errorString() : QStringLiteral("not an object");
        else if (doc.object().value("version").toInt(kVersion) > kVersion) why = QStringLiteral("written by a newer version");
        else return doc.object(); // no version: the first files, same format
    }
    const QString aside = path + QStringLiteral(".unreadable");
    QFile::remove(aside);
    QFile::rename(path, aside);
    if (problem) *problem = QStringLiteral("%1: %2 (kept as %3)").arg(QFileInfo(path).fileName(), why, QFileInfo(aside).fileName());
    return {};
}
} // namespace project
