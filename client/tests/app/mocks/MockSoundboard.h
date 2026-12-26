#pragma once
#include <QObject>
#include <QSet>
#include <QUrl>
#include <QVariantList>

class MockSoundboard final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList sounds MEMBER sounds_ NOTIFY changed)
    Q_PROPERTY(bool busy MEMBER busy_ NOTIFY changed)
    Q_PROPERTY(bool canPlay MEMBER canPlay_ NOTIFY changed)
    Q_PROPERTY(bool canManage MEMBER canManage_ NOTIFY changed)
    Q_PROPERTY(QString error MEMBER error_ NOTIFY changed)
    Q_PROPERTY(double volume MEMBER volume_ NOTIFY changed)
    Q_PROPERTY(int played MEMBER played_ NOTIFY changed)
    Q_PROPERTY(int previewed MEMBER previewed_ NOTIFY changed)
    Q_PROPERTY(int removed MEMBER removed_ NOTIFY changed)
    Q_PROPERTY(int refreshes MEMBER refreshes_ NOTIFY changed)
    Q_PROPERTY(int stops MEMBER stops_ NOTIFY changed)
public:
    QVariantList sounds_;
    bool busy_ = false;
    bool canPlay_ = true;
    bool canManage_ = true;
    QString error_;
    double volume_ = 1;
    int played_ = 0, previewed_ = 0, removed_ = 0, refreshes_ = 0, stops_ = 0;
    QSet<int> mutedUsers_;
    Q_INVOKABLE bool userMuted(int userId) const;
    Q_INVOKABLE void setUserMuted(int userId, bool muted);
    Q_INVOKABLE void refresh() {
        ++refreshes_;
        emit changed();
    }
    Q_INVOKABLE void play(int id) {
        played_ = id;
        emit changed();
    }
    Q_INVOKABLE void preview(int id) {
        previewed_ = id;
        emit changed();
    }
    Q_INVOKABLE void remove(int id) {
        removed_ = id;
        emit changed();
    }
    Q_INVOKABLE void upload(const QUrl&, const QString&) {}
    Q_INVOKABLE void stop() {
        ++stops_;
        emit changed();
    }
signals:
    void playbackStarted(int userId, int durationMs);
    void changed();
    void userMutesChanged();
};
