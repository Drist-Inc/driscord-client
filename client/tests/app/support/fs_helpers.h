#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>

namespace test_support {

    inline bool writeFile(const QString& path, const QByteArray& content) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            return false;
        }
        QFile file(path);
        if (!file.open(QFile::WriteOnly)) {
            return false;
        }
        return file.write(content) == content.size();
    }

    inline QByteArray readFile(const QString& path) {
        QFile file(path);
        if (!file.open(QFile::ReadOnly)) {
            return {};
        }
        return file.readAll();
    }

    inline bool buildInstallTree(const QString& root, const QByteArray& stamp) {
        if (!writeFile(root + "/driscord", "launcher " + stamp) ||
            !writeFile(root + "/bin/driscord_client", "client " + stamp) ||
            !writeFile(root + "/lib/libcore.so", "core " + stamp)) {
            return false;
        }
        return QFile::setPermissions(root + "/driscord", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    inline bool buildPayload(const QString& dir, const QByteArray& stamp) {
        return buildInstallTree(dir, stamp) && writeFile(dir + "/lib/plugins/extra.so", "extra " + stamp) &&
               writeFile(dir + "/README.txt", "readme " + stamp);
    }

} // namespace test_support
