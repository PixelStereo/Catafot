// The names the Device Manager's headers share
#pragma once
#include <pxs/Devices.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QString>

namespace dev = pxs::devices;
using dev::Direction;
using dev::Kind;
using Patch = pxs::core::device::Patch;

inline QString q(const std::string &s) { return QString::fromStdString(s); }
inline QString json(const QJsonArray &v) { return QString::fromUtf8(QJsonDocument(v).toJson(QJsonDocument::Compact)); }
