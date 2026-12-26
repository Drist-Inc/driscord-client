#pragma once
#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <vector>

class EmojiModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("EmojiModel belongs to Emoji")
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
public:
    enum Role
    {
        EmojiRole = Qt::UserRole + 1,
        GraphicRole,
        NameRole,
        GroupRole,
    };

    explicit EmojiModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString query() const;
    void setQuery(const QString& query);
    int count() const;

    Q_INVOKABLE QString firstEmoji() const;
    Q_INVOKABLE QString emojiAt(int index) const;

signals:
    void queryChanged();
    void countChanged();

private:
    friend class Emoji;

    void ensureLoaded() const;
    void refreshRecent();

    QString m_query;
    QString m_trimmedQuery;
    bool m_searching = false;
    mutable bool m_initialized = false;
    mutable std::vector<int> m_recentIndices;
    std::vector<int> m_searchIndices;
};

class Emoji : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Emoji come with the messages")
    Q_PROPERTY(QVariantList choices READ choices NOTIFY recentChanged)
    Q_PROPERTY(QVariantList groups READ groups NOTIFY recentChanged)
    Q_PROPERTY(EmojiModel* model READ model CONSTANT)
public:
    static constexpr int kRecent = 24;

    explicit Emoji(QObject* parent = nullptr);

    QVariantList choices() const;
    QVariantList groups() const;
    EmojiModel* model() const;
    Q_INVOKABLE QVariantList search(const QString& text) const;
    Q_INVOKABLE void use(const QString& emoji);

signals:
    void recentChanged();

private:
    QStringList recent() const;

    EmojiModel* m_model;
};
