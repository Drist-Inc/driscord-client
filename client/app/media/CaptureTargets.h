#pragma once
#include <QAbstractListModel>
#include <QList>
#include <QString>
#include <QtQml/qqmlregistration.h>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

#include "media/audio/system/capture.hpp"
#include "media/video/screen/capture.hpp"
#include "media/video/screen/sharing.hpp"

class ThumbnailStore;

class CaptureTargets : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Capture targets belong to App.Media")
    Q_PROPERTY(int count READ count NOTIFY listed)
    Q_PROPERTY(int preselected READ preselected NOTIFY listed)
public:
    enum Role
    {
        TargetIdRole = Qt::UserRole + 1,
        NameRole,
        ThumbnailRole,
        PortalRole,
    };

    static constexpr auto kThumbnailProvider = "thumbs";

    explicit CaptureTargets(QObject* parent = nullptr);
    ~CaptureTargets() override;

    void retranslate();
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const;
    [[nodiscard]] int preselected() const;
    [[nodiscard]] std::optional<driscord::media::CaptureSelection> selection(int row) const;
    [[nodiscard]] std::pair<driscord::media::ShareAudio, AudioCaptureTarget> audio(int row) const;

    void showVideo(const std::vector<driscord::media::DesktopCaptureTarget>& targets);
    void showAudio(const std::vector<AudioCaptureTarget>& targets);
    bool setThumbnail(const driscord::media::CaptureSelection& selection,
                      const driscord::media::DesktopCaptureThumbnail& thumbnail);
    [[nodiscard]] std::shared_ptr<const ThumbnailStore> thumbnails() const;

signals:
    void listed();

private:
    using Target = std::variant<driscord::media::DesktopCaptureTarget, AudioCaptureTarget, driscord::media::ShareAudio>;

    struct Row {
        Target target;
        QString thumbnail;
    };

    static bool portal(const Target& target);
    void show(QList<Row> rows);

    QList<Row> m_rows;
    const std::shared_ptr<ThumbnailStore> m_thumbnails;
};
