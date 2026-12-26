#pragma once
#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <deque>
#include <optional>

class RecordModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A record model is built in C++")
public:
    explicit RecordModel(QList<QByteArray> roleKeys, QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const;

    Q_INVOKABLE QVariantMap get(int row) const;
    int indexOfId(const QVariant& id) const;
    // Optional previous snapshot must match the model, including any incremental updates.
    bool setRecords(const QVariantList& records, const QVariantList* previous = nullptr);
    bool updateRow(const QVariant& id, const QVariantMap& record);
    bool updateField(const QVariant& id, const QString& key, const QVariant& value);

private:
    enum class IdIndexState
    {
        Dirty,
        None,
        Integer,
        String,
    };

    struct PendingMutation {
        enum class Kind
        {
            Row,
            Field,
        };

        Kind kind = Kind::Row;
        QVariant id;
        QVariantMap record;
        QString key;
        QVariant value;
    };

    struct Row {
        QList<QVariant> values;
        QVariant id;
        QVariantMap extras;
        std::uint64_t presentMask = 0;
        QList<quint8> presentOverflow;

        bool hasPresent(int index) const;
        void setPresent(int index);
        bool operator==(const Row&) const = default;
    };

    Row makeRow(const QVariantMap& record) const;
    bool matchesCurrent(const QVariantList& records) const;
    bool applyRecords(const QVariantList& records, const QVariantList* previous = nullptr);
    bool applyRowUpdate(const QVariant& id, const QVariantMap& record);
    bool applyFieldUpdate(const QVariant& id, const QString& key, const QVariant& value);
    bool applyMutation(const PendingMutation& mutation);
    bool drainPending();
    void rebuildIdIndex() const;

    QList<QByteArray> m_roleKeys;
    QHash<int, QByteArray> m_roleNames;
    QList<QString> m_roleKeyStrings;
    QHash<QString, int> m_keyRoleIndices;
    int m_idRoleIndex = -1;
    QList<Row> m_rows;
    mutable IdIndexState m_idIndexState = IdIndexState::Dirty;
    mutable QHash<qint64, int> m_intIdIndex;
    mutable QHash<QString, int> m_strIdIndex;
    bool m_updating = false;
    std::optional<QVariantList> m_pendingRecords;
    std::deque<PendingMutation> m_pendingMutations;
};
