#pragma once

#include <QSortFilterProxyModel>
#include <QtQml/qqmlregistration.h>

class OverlayParticipants : public QSortFilterProxyModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool onlySpeaking READ onlySpeaking WRITE setOnlySpeaking NOTIFY onlySpeakingChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    explicit OverlayParticipants(QObject* parent = nullptr);

    bool onlySpeaking() const;
    void setOnlySpeaking(bool onlySpeaking);
    int count() const;

signals:
    void onlySpeakingChanged();
    void countChanged();

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;

private:
    bool m_onlySpeaking = false;
};
