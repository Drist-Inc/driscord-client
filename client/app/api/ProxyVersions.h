#pragma once

#include <QDateTime>
#include <QFuture>
#include <QHash>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <utility>

class ProxyVersions final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(ProxyVersions)
    QML_UNCREATABLE("Owned by Application")
    Q_PROPERTY(QVariantList versions READ versions NOTIFY changed FINAL)
    Q_PROPERTY(QString current READ current NOTIFY changed FINAL)
    Q_PROPERTY(QString downloading READ downloading NOTIFY changed FINAL)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged FINAL)
    Q_PROPERTY(bool repairNeeded READ repairNeeded NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
public:
    explicit ProxyVersions(QObject* parent, QNetworkAccessManager* network = nullptr);
    QVariantList versions() const;
    static QString selectedVersion();
    static QFuture<bool> verifyDownloaded(const QString& version);
    bool repairNeeded() const;
    static QString executable(const QString& version);
    QString current() const { return selectedVersion(); }
    QString downloading() const { return m_downloading; }
    QString error() const { return m_error; }
    int progress() const { return m_progress; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void repair();
    Q_INVOKABLE void select(const QString& version);
    Q_INVOKABLE void download(const QString& version);
    Q_INVOKABLE void remove(const QString& version);
    Q_INVOKABLE void cancel();

signals:
    void changed();
    void progressChanged();
    void selected();

private:
    void startDownload(const QString& version, bool repair);
    void setProgress(int percent);
    void finish(QString error = {});
    quint64 m_revision = 0;
    QString m_corruptVersion;
    // UI hint only. ProxyTunnel always verifies the digest before execution.
    QHash<QString, std::pair<qint64, QDateTime>> m_installed;
    QNetworkAccessManager* m_network;
    QPointer<QNetworkReply> m_reply;
    QByteArray m_archive;
    QString m_error;
    QString m_downloading;
    int m_progress = -1;
};
