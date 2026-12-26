#include "testing/TestControlServer.h"

#include "activities/Activities.h"
#include "api/validation.hpp"
#include "app/AppearanceSettings.h"
#include "app/Application.h"
#include "app/ProcessMemory.h"
#include "app/UiResponsivenessMonitor.h"
#include "calls/Call.h"
#ifndef Q_OS_WASM
#include "calls/CallEngine.h"
#endif
#include "calls/Participants.h"
#include "calls/VoiceMode.h"
#include "data/Directory.h"
#include "data/Messages.h"
#include "driscord/version.hpp"
#include "media/AudioEngine.h"
#include "media/CaptureTargets.h"
#include "media/LocalMedia.h"
#include "media/Soundboard.h"
#include "media/audio/denoisers/mode.hpp"
#include "media/stats.hpp"
#include "session/AuthManager.h"
#include "session/Profile.h"
#include "session/Session.h"
#include "spaces/SpaceEditSession.h"
#include "spaces/SpacesScene.h"
#include "utils/log.hpp"

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QKeyEvent>
#include <QMetaType>
#include <QMouseEvent>
#include <QPainter>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace {
    constexpr qsizetype kMaxHeaderBytes = 16 * 1024;
    constexpr qsizetype kMaxBodyBytes = 1024 * 1024;
    constexpr int kDefaultUiTreeMaxDepth = 32;
    constexpr int kMaxUiTreeDepth = 128;
    constexpr int kCaptureRefreshTimeoutMs = 5000;
    constexpr int kMessageSendTimeoutMs = 10000;
    constexpr qsizetype kMaxRecentMessagesInState = 20;
    const QColor kScreenshotRedactionColor(0x1e, 0x1f, 0x22, 0xff);

    bool constantTimeEquals(const QByteArray& a, const QByteArray& b) {
        if (a.size() != b.size())
            return false;
        unsigned char diff = 0;
        for (qsizetype i = 0; i < a.size(); ++i)
            diff |= static_cast<unsigned char>(a.at(i)) ^ static_cast<unsigned char>(b.at(i));
        return diff == 0;
    }

    QByteArray reasonPhrase(int statusCode) {
        switch (statusCode) {
            case 200:
                return QByteArrayLiteral("OK");
            case 400:
                return QByteArrayLiteral("Bad Request");
            case 401:
                return QByteArrayLiteral("Unauthorized");
            case 403:
                return QByteArrayLiteral("Forbidden");
            case 404:
                return QByteArrayLiteral("Not Found");
            case 405:
                return QByteArrayLiteral("Method Not Allowed");
            case 409:
                return QByteArrayLiteral("Conflict");
            case 413:
                return QByteArrayLiteral("Payload Too Large");
            case 502:
                return QByteArrayLiteral("Bad Gateway");
            case 503:
                return QByteArrayLiteral("Service Unavailable");
            case 504:
                return QByteArrayLiteral("Gateway Timeout");
            default:
                return QByteArrayLiteral("Internal Server Error");
        }
    }

    QString screenName(Application::Screen screen) {
        switch (screen) {
            case Application::Screen::Restoring:
                return QStringLiteral("Restoring");
            case Application::Screen::Login:
                return QStringLiteral("Login");
            case Application::Screen::Main:
                return QStringLiteral("Main");
        }
        LOG_ERROR() << "[test-control] unknown application screen" << static_cast<int>(screen);
        return QStringLiteral("Unknown");
    }

    QString callStateName(Call::State state) {
        switch (state) {
            case Call::State::Connecting:
                return QStringLiteral("Connecting");
            case Call::State::Connected:
                return QStringLiteral("Connected");
            case Call::State::Reconnecting:
                return QStringLiteral("Reconnecting");
            case Call::State::Ended:
                return QStringLiteral("Ended");
        }
        LOG_ERROR() << "[test-control] unknown call state" << static_cast<int>(state);
        return QStringLiteral("Unknown");
    }

    QString qualityLimitationName(driscord::media::QualityLimitation limitation) {
        switch (limitation) {
            case driscord::media::QualityLimitation::None:
                return QStringLiteral("none");
            case driscord::media::QualityLimitation::Cpu:
                return QStringLiteral("cpu");
            case driscord::media::QualityLimitation::Bandwidth:
                return QStringLiteral("bandwidth");
            case driscord::media::QualityLimitation::Other:
                return QStringLiteral("other");
        }
        LOG_ERROR() << "[test-control] unknown quality limitation" << static_cast<int>(limitation);
        return QStringLiteral("unknown");
    }

    QString voiceModeName(VoiceMode::Value mode) {
        switch (mode) {
            case VoiceMode::Active:
                return QStringLiteral("active");
            case VoiceMode::Muted:
                return QStringLiteral("muted");
            case VoiceMode::Deafened:
                return QStringLiteral("deafened");
        }
        LOG_ERROR() << "[test-control] unknown voice mode" << static_cast<int>(mode);
        return QStringLiteral("active");
    }

    std::optional<VoiceMode::Value> parseVoiceMode(const QString& text) {
        const QString normalized = text.trimmed().toLower();
        if (normalized == QLatin1StringView("active"))
            return VoiceMode::Active;
        if (normalized == QLatin1StringView("muted"))
            return VoiceMode::Muted;
        if (normalized == QLatin1StringView("deafened"))
            return VoiceMode::Deafened;
        return std::nullopt;
    }

    QString activityViewName(Activities::View view) {
        switch (view) {
            case Activities::View::Call:
                return QStringLiteral("Call");
            case Activities::View::Picker:
                return QStringLiteral("Picker");
            case Activities::View::Activity:
                return QStringLiteral("Activity");
        }
        LOG_ERROR() << "[test-control] unknown activity view" << static_cast<int>(view);
        return QStringLiteral("Call");
    }

    std::optional<qint64> exactInt64(const QJsonValue& value) {
        if (!value.isDouble())
            return std::nullopt;
        const double raw = value.toDouble();
        if (!std::isfinite(raw) || std::trunc(raw) != raw)
            return std::nullopt;
        if (raw < -9007199254740991.0 || raw > 9007199254740991.0)
            return std::nullopt;
        return value.toInteger();
    }

    std::optional<int> exactInt(const QJsonValue& value) {
        const auto parsed = exactInt64(value);
        if (!parsed || *parsed < std::numeric_limits<int>::min() || *parsed > std::numeric_limits<int>::max())
            return std::nullopt;
        return static_cast<int>(*parsed);
    }

    bool validThemeId(const QString& theme) {
        static const QRegularExpression id(QStringLiteral("\\A[a-z][a-z0-9-]{0,31}\\z"));
        return id.match(theme).hasMatch();
    }

    bool validAccent(const QString& accent) {
        static const QRegularExpression hex(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"));
        return accent.isEmpty() || hex.match(accent).hasMatch();
    }

    bool isPasswordProtected(const QQuickItem* item) {
        if (!item)
            return false;

        const QVariant echoMode = item->property("echoMode");
        if (echoMode.isValid()) {
            bool ok = false;
            const int mode = echoMode.toInt(&ok);
            if (ok && mode != 0)
                return true;
        }

        const QVariant hints = item->property("inputMethodHints");
        if (hints.isValid()) {
            bool ok = false;
            const int flags = hints.toInt(&ok);
            if (ok && (flags & (Qt::ImhHiddenText | Qt::ImhSensitiveData)) != 0)
                return true;
        }

        return false;
    }

    QString itemText(const QQuickItem* item) {
        if (!item)
            return {};
        const QVariant text = item->property("text");
        if (text.isValid() && text.metaType().id() == QMetaType::QString)
            return text.toString();
        return {};
    }

    void collectUiTree(QQuickItem* item, int depth, int maxDepth, bool includeAll, QJsonArray& out) {
        if (!item || !item->isVisible() || depth > maxDepth)
            return;

        const QString objectName = item->objectName();
        const bool redacted = isPasswordProtected(item);
        const QString rawText = itemText(item);
        const bool hasText = !rawText.isEmpty();
        const QString exposedText = redacted ? (hasText ? QStringLiteral("[REDACTED]") : QString{}) : rawText;

        if (includeAll || !objectName.isEmpty() || hasText || redacted) {
            const QRectF rect = item->mapRectToScene(QRectF(0.0, 0.0, item->width(), item->height()));
            QJsonObject entry;
            entry.insert(QStringLiteral("objectName"), objectName);
            entry.insert(QStringLiteral("className"), QString::fromLatin1(item->metaObject()->className()));
            entry.insert(QStringLiteral("text"), exposedText);
            entry.insert(QStringLiteral("redacted"), redacted);
            entry.insert(QStringLiteral("hasText"), hasText);
            entry.insert(QStringLiteral("x"), rect.x());
            entry.insert(QStringLiteral("y"), rect.y());
            entry.insert(QStringLiteral("w"), rect.width());
            entry.insert(QStringLiteral("h"), rect.height());
            entry.insert(QStringLiteral("enabled"), item->isEnabled());
            entry.insert(QStringLiteral("visible"), item->isVisible());
            entry.insert(QStringLiteral("depth"), depth);
            out.append(entry);
        }

        if (depth == maxDepth)
            return;

        for (QQuickItem* child : item->childItems()) collectUiTree(child, depth + 1, maxDepth, includeAll, out);
    }

    void collectPasswordRects(QQuickItem* item, const QRectF& clipRect, bool hasClip, QList<QRectF>& out) {
        if (!item || !item->isVisible())
            return;

        const QRectF itemRect = item->mapRectToScene(QRectF(0.0, 0.0, item->width(), item->height()));
        const QRectF effectiveRect = hasClip ? itemRect.intersected(clipRect) : itemRect;
        if (isPasswordProtected(item) && item->width() > 0.0 && item->height() > 0.0 && !effectiveRect.isEmpty())
            out.append(effectiveRect);

        QRectF childClip = clipRect;
        bool childHasClip = hasClip;
        if (item->clip()) {
            childClip = hasClip ? itemRect.intersected(clipRect) : itemRect;
            childHasClip = true;
            if (childClip.isEmpty())
                return;
        }

        for (QQuickItem* child : item->childItems()) collectPasswordRects(child, childClip, childHasClip, out);
    }

    void
    findMatchingItems(QQuickItem* item, const QString& objectName, const QString& text, QList<QQuickItem*>& matches) {
        if (!item || !item->isVisible())
            return;

        bool matched = false;
        if (!objectName.isEmpty())
            matched = (item->objectName() == objectName);
        else if (!text.isEmpty() && !isPasswordProtected(item))
            matched = (itemText(item) == text);

        if (matched && item->width() > 0.0 && item->height() > 0.0)
            matches.append(item);

        for (QQuickItem* child : item->childItems()) findMatchingItems(child, objectName, text, matches);
    }

    QQuickItem* findTextEditor(QQuickItem* item) {
        if (!item || !item->isVisible())
            return nullptr;
        if (item->inherits("QQuickTextInput") || item->inherits("QQuickTextEdit"))
            return item;
        for (QQuickItem* child : item->childItems()) {
            if (QQuickItem* found = findTextEditor(child))
                return found;
        }
        return nullptr;
    }

    std::optional<int> resolveServerId(Directory* directory, const QJsonObject& body) {
        if (!directory)
            return std::nullopt;

        if (body.contains(QStringLiteral("id")) && body.value(QStringLiteral("id")).isDouble())
            return body.value(QStringLiteral("id")).toInt();
        if (body.contains(QStringLiteral("serverId")) && body.value(QStringLiteral("serverId")).isDouble())
            return body.value(QStringLiteral("serverId")).toInt();

        const QString name = body.contains(QStringLiteral("name")) ? body.value(QStringLiteral("name")).toString()
                                                                   : body.value(QStringLiteral("server")).toString();
        if (name.isEmpty())
            return std::nullopt;

        std::optional<int> caseInsensitive;
        for (const auto sid : directory->serverIds()) {
            const QString candidate = directory->serverName(sid);
            if (candidate == name)
                return static_cast<int>(sid.value);
            if (!caseInsensitive && candidate.compare(name, Qt::CaseInsensitive) == 0)
                caseInsensitive = static_cast<int>(sid.value);
        }
        return caseInsensitive;
    }

    std::optional<int> resolveVoiceChannelId(Directory* directory, const QJsonObject& body) {
        if (!directory)
            return std::nullopt;

        if (body.contains(QStringLiteral("channelId")) && body.value(QStringLiteral("channelId")).isDouble())
            return body.value(QStringLiteral("channelId")).toInt();

        const QString name = body.value(QStringLiteral("channel")).toString();
        if (name.isEmpty())
            return std::nullopt;

        std::optional<int> caseInsensitive;
        for (const auto& channel : directory->voiceChannels()) {
            if (channel.name == name)
                return channel.id;
            if (!caseInsensitive && channel.name.compare(name, Qt::CaseInsensitive) == 0)
                caseInsensitive = channel.id;
        }
        return caseInsensitive;
    }

    std::optional<int> resolveTextChannelId(Directory* directory, const QJsonObject& body) {
        if (!directory)
            return std::nullopt;

        if (body.contains(QStringLiteral("channelId")) && body.value(QStringLiteral("channelId")).isDouble())
            return body.value(QStringLiteral("channelId")).toInt();

        const QString name = body.value(QStringLiteral("channel")).toString();
        if (name.isEmpty())
            return std::nullopt;

        std::optional<int> caseInsensitive;
        for (const auto& channel : directory->messageChannels()) {
            if (channel.name == name)
                return static_cast<int>(channel.id.value);
            if (!caseInsensitive && channel.name.compare(name, Qt::CaseInsensitive) == 0)
                caseInsensitive = static_cast<int>(channel.id.value);
        }
        return caseInsensitive;
    }

    std::optional<int> resolveSpaceChannelId(Directory* directory, const QJsonObject& body) {
        if (!directory)
            return std::nullopt;

        if (body.contains(QStringLiteral("channelId"))) {
            const auto id = exactInt(body.value(QStringLiteral("channelId")));
            if (!id || *id <= 0)
                return std::nullopt;
            for (const auto& entry : directory->spaceChannels()) {
                if (entry.toMap().value(QStringLiteral("id")).toInt() == *id)
                    return *id;
            }
            return std::nullopt;
        }

        const QString name = body.value(QStringLiteral("channel")).toString();
        if (name.isEmpty())
            return std::nullopt;

        std::optional<int> caseInsensitive;
        for (const auto& entry : directory->spaceChannels()) {
            const QVariantMap map = entry.toMap();
            const QString candidate = map.value(QStringLiteral("name")).toString();
            const int id = map.value(QStringLiteral("id")).toInt();
            if (candidate == name)
                return id;
            if (!caseInsensitive && candidate.compare(name, Qt::CaseInsensitive) == 0)
                caseInsensitive = id;
        }
        return caseInsensitive;
    }

    void applyVoiceMode(AudioEngine* audio, VoiceMode::Value target) {
        if (!audio)
            return;

        switch (target) {
            case VoiceMode::Active:
                if (audio->voice() != VoiceMode::Active)
                    audio->toggleMute();
                return;
            case VoiceMode::Muted:
                if (audio->voice() == VoiceMode::Deafened)
                    audio->toggleMute();
                if (audio->voice() == VoiceMode::Active)
                    audio->toggleMute();
                return;
            case VoiceMode::Deafened:
                if (audio->voice() != VoiceMode::Deafened)
                    audio->toggleDeafen();
                return;
        }
        LOG_ERROR() << "[test-control] unknown target voice mode" << static_cast<int>(target);
    }

    struct RouteError {
        int status = 400;
        QString code;
    };

    bool isSpaceReadyForMove(const SpacesScene* scene) {
        if (!scene || !scene->live())
            return false;
        const SpaceEditSession* editor = scene->editor();
        if (!editor || editor->savedLayout() == nullptr || editor->editing() || editor->waiting())
            return false;
        if (scene->selfUserId() <= 0)
            return false;
        return editor->statusUsesDefaultText() || editor->saving();
    }

    std::expected<void, RouteError>
    ensureMessageChannelOpen(Directory* directory, Messages* messages, const QJsonObject& body) {
        if (!directory || !messages)
            return std::unexpected(RouteError{409, QStringLiteral("not_authenticated")});

        const bool hasServer = body.contains(QStringLiteral("serverId")) || body.contains(QStringLiteral("server"));
        const bool hasChannel = body.contains(QStringLiteral("channelId")) || body.contains(QStringLiteral("channel"));

        if (!hasServer && !hasChannel)
            return {};

        int serverId = directory->selectedServerId();
        if (hasServer) {
            std::optional<int> resolvedServer;
            if (body.contains(QStringLiteral("serverId"))) {
                resolvedServer = exactInt(body.value(QStringLiteral("serverId")));
            } else {
                const QString name = body.value(QStringLiteral("server")).toString();
                if (!name.isEmpty()) {
                    std::optional<int> caseInsensitive;
                    for (const auto sid : directory->serverIds()) {
                        const QString candidate = directory->serverName(sid);
                        if (candidate == name) {
                            resolvedServer = static_cast<int>(sid.value);
                            break;
                        }
                        if (!caseInsensitive && candidate.compare(name, Qt::CaseInsensitive) == 0)
                            caseInsensitive = static_cast<int>(sid.value);
                    }
                    if (!resolvedServer)
                        resolvedServer = caseInsensitive;
                }
            }
            if (!resolvedServer)
                return std::unexpected(RouteError{404, QStringLiteral("server_not_found")});
            serverId = *resolvedServer;
        }
        if (serverId < 0 || serverId != directory->selectedServerId())
            return std::unexpected(RouteError{409, QStringLiteral("server_not_selected")});

        if (!hasChannel)
            return {};

        const auto channelId = resolveTextChannelId(directory, body);
        if (!channelId)
            return std::unexpected(RouteError{404, QStringLiteral("channel_not_found")});

        messages->openChannel(serverId, *channelId);
        if (messages->place() != Messages::Place::Channel ||
            messages->core().open_server() != handlers::ServerId{serverId} ||
            messages->core().open_channel() != handlers::ChannelId{*channelId}) {
            return std::unexpected(RouteError{409, QStringLiteral("channel_not_open")});
        }
        return {};
    }

    const handlers::Message* findMessage(Messages* messages, qint64 messageId) {
        if (!messages)
            return nullptr;
        const auto& list = messages->core().messages();
        const auto it = std::ranges::find_if(list, [messageId](const handlers::Message& message) {
            return message.id.value == messageId;
        });
        return it == list.end() ? nullptr : &*it;
    }

    std::optional<int> findCaptureRow(CaptureTargets* targets, const QString& source) {
        if (!targets || targets->count() <= 0)
            return std::nullopt;

        using Kind = driscord::media::DesktopCaptureKind;
        const QString spec = source.isEmpty() ? QStringLiteral("screen:0") : source;

        if (spec.startsWith(QLatin1StringView("target:"))) {
            bool ok = false;
            const int row = spec.mid(7).toInt(&ok);
            if (ok && row >= 0 && row < targets->count())
                return row;
            return std::nullopt;
        }

        if (spec.startsWith(QLatin1StringView("screen:"))) {
            bool ok = false;
            const int index = spec.mid(7).toInt(&ok);
            if (!ok || index < 0)
                return std::nullopt;

            int screenSeen = 0;
            std::optional<int> portalRow;
            for (int row = 0; row < targets->count(); ++row) {
                const auto selection = targets->selection(row);
                if (!selection)
                    continue;
                if (selection->kind == Kind::Screen) {
                    if (screenSeen == index)
                        return row;
                    ++screenSeen;
                } else if (selection->kind == Kind::Portal && !portalRow) {
                    portalRow = row;
                }
            }
            return index == 0 ? portalRow : std::nullopt;
        }

        if (spec.startsWith(QLatin1StringView("window:"))) {
            const QString substr = spec.mid(7);
            if (substr.isEmpty())
                return std::nullopt;
            for (int row = 0; row < targets->count(); ++row) {
                const auto selection = targets->selection(row);
                if (!selection || selection->kind != Kind::Window)
                    continue;
                const QString title = targets->data(targets->index(row), CaptureTargets::NameRole).toString();
                if (title.contains(substr, Qt::CaseInsensitive))
                    return row;
            }
            return std::nullopt;
        }

        for (int row = 0; row < targets->count(); ++row) {
            const QString title = targets->data(targets->index(row), CaptureTargets::NameRole).toString();
            if (title.contains(spec, Qt::CaseInsensitive))
                return row;
        }
        return std::nullopt;
    }

    int findAudioRow(CaptureTargets* audioTargets, bool enabled) {
        if (!audioTargets)
            return enabled ? 0 : 1;

        const auto desired = enabled ? driscord::media::ShareAudio::Source : driscord::media::ShareAudio::Off;
        for (int row = 0; row < audioTargets->count(); ++row) {
            if (audioTargets->audio(row).first == desired)
                return row;
        }
        return enabled ? 0 : 1;
    }

    std::optional<int> findAudioRowById(CaptureTargets* audioTargets, const QString& audioTargetId) {
        if (!audioTargets || audioTargets->count() <= 0 || audioTargetId.isEmpty())
            return std::nullopt;

        const QString normalized = audioTargetId.trimmed();
        const QString lower = normalized.toLower();
        if (lower == QLatin1StringView("source")) {
            for (int row = 0; row < audioTargets->count(); ++row) {
                if (audioTargets->audio(row).first == driscord::media::ShareAudio::Source)
                    return row;
            }
            return std::nullopt;
        }
        if (lower == QLatin1StringView("off") || lower == QLatin1StringView("none")) {
            for (int row = 0; row < audioTargets->count(); ++row) {
                if (audioTargets->audio(row).first == driscord::media::ShareAudio::Off)
                    return row;
            }
            return std::nullopt;
        }
        if (lower == QLatin1StringView("everything") || lower == QLatin1StringView("all")) {
            for (int row = 0; row < audioTargets->count(); ++row) {
                const auto [mode, target] = audioTargets->audio(row);
                if (mode == driscord::media::ShareAudio::Target && target.scope == AudioCaptureScope::Everything)
                    return row;
            }
            return std::nullopt;
        }
        if (normalized.startsWith(QLatin1StringView("name:"), Qt::CaseInsensitive)) {
            const QString substr = normalized.mid(5);
            if (substr.isEmpty())
                return std::nullopt;
            for (int row = 0; row < audioTargets->count(); ++row) {
                if (audioTargets->audio(row).first != driscord::media::ShareAudio::Target)
                    continue;
                const QString name = audioTargets->data(audioTargets->index(row), CaptureTargets::NameRole).toString();
                if (name.contains(substr, Qt::CaseInsensitive))
                    return row;
            }
            return std::nullopt;
        }
        for (int row = 0; row < audioTargets->count(); ++row) {
            const auto [mode, target] = audioTargets->audio(row);
            if (mode == driscord::media::ShareAudio::Target && QString::fromStdString(target.id) == normalized)
                return row;
        }
        return std::nullopt;
    }

    QString captureKindName(driscord::media::DesktopCaptureKind kind) {
        switch (kind) {
            case driscord::media::DesktopCaptureKind::Screen:
                return QStringLiteral("screen");
            case driscord::media::DesktopCaptureKind::Window:
                return QStringLiteral("window");
            case driscord::media::DesktopCaptureKind::Portal:
                return QStringLiteral("portal");
        }
        return QStringLiteral("unknown");
    }

    QString shareAudioModeName(driscord::media::ShareAudio mode) {
        switch (mode) {
            case driscord::media::ShareAudio::Source:
                return QStringLiteral("source");
            case driscord::media::ShareAudio::Off:
                return QStringLiteral("off");
            case driscord::media::ShareAudio::Target:
                return QStringLiteral("target");
        }
        return QStringLiteral("unknown");
    }

    QString audioCaptureScopeName(AudioCaptureScope scope) {
        switch (scope) {
            case AudioCaptureScope::Everything:
                return QStringLiteral("everything");
            case AudioCaptureScope::Device:
                return QStringLiteral("device");
            case AudioCaptureScope::Process:
                return QStringLiteral("process");
            case AudioCaptureScope::Application:
                return QStringLiteral("application");
            case AudioCaptureScope::EchoReference:
                return QStringLiteral("echo_reference");
        }
        return QStringLiteral("unknown");
    }

    std::optional<QString> normalizeCameraEffect(const QString& raw) {
        const QString lower = raw.trimmed().toLower();
        if (lower == QLatin1StringView("off") || lower == QLatin1StringView("none"))
            return QStringLiteral("off");
        if (lower == QLatin1StringView("blur"))
            return QStringLiteral("blur");
        if (lower == QLatin1StringView("image") || lower == QLatin1StringView("background"))
            return QStringLiteral("image");
        return std::nullopt;
    }

    QJsonArray deviceListToJson(const QVariantList& devices, bool includeAvailable) {
        QJsonArray out;
        for (const QVariant& entry : devices) {
            const QVariantMap map = entry.toMap();
            QJsonObject obj;
            obj.insert(QStringLiteral("id"), map.value(QStringLiteral("id")).toString());
            obj.insert(QStringLiteral("name"), map.value(QStringLiteral("name")).toString());
            if (includeAvailable && map.contains(QStringLiteral("available")))
                obj.insert(QStringLiteral("available"), map.value(QStringLiteral("available")).toBool());
            out.append(obj);
        }
        return out;
    }

    QString selectedDeviceIdAt(const QVariantList& devices, int index) {
        if (index < 0 || index >= devices.size())
            return {};
        return devices.at(index).toMap().value(QStringLiteral("id")).toString();
    }

    std::expected<QJsonObject, QString> parseJsonBody(const QByteArray& body) {
        if (body.trimmed().isEmpty())
            return QJsonObject{};

        QJsonParseError error{};
        const QJsonDocument doc = QJsonDocument::fromJson(body, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject())
            return std::unexpected(QStringLiteral("invalid_json"));
        return doc.object();
    }
} // namespace

TestControlServer::TestControlServer(Application* application, QQuickWindow* window, QObject* parent)
    : QObject(parent)
    , m_application(application)
    , m_window(window) {
    connect(&m_server, &QTcpServer::newConnection, this, &TestControlServer::onNewConnection);
}

TestControlServer::~TestControlServer() { stop(); }

std::optional<quint16> TestControlServer::parsePort(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    bool ok = false;
    const uint value = trimmed.toUInt(&ok);
    if (!ok || value == 0 || value > std::numeric_limits<quint16>::max())
        return std::nullopt;
    return static_cast<quint16>(value);
}

std::expected<quint16, QString> TestControlServer::start(quint16 port, const QString& token) {
    stop();
    m_token = token.toUtf8();

    if (!m_server.listen(QHostAddress::LocalHost, port)) {
        const QString err = m_server.errorString();
        m_token.clear();
        return std::unexpected(err);
    }

    LOG_INFO() << "[test-control] listening on 127.0.0.1:" << m_server.serverPort()
               << " auth=" << (m_token.isEmpty() ? "none" : "bearer");
    return m_server.serverPort();
}

void TestControlServer::stop() {
    ++m_generation;
    emit stopped();

    if (m_server.isListening())
        m_server.close();

    const auto sockets = m_connections.keys();
    m_connections.clear();
    for (QTcpSocket* socket : sockets) {
        if (!socket)
            continue;
        socket->disconnect(this);
        socket->close();
        socket->deleteLater();
    }
    m_token.clear();
}

void TestControlServer::setWindow(QQuickWindow* window) {
    m_window = window;
    if (m_uiMonitor && m_window)
        m_uiMonitor->watchWindow(m_window);
}

void TestControlServer::setUiMonitor(UiResponsivenessMonitor* monitor) {
    m_uiMonitor = monitor;
    if (m_uiMonitor && m_window)
        m_uiMonitor->watchWindow(m_window);
}

void TestControlServer::setCaptureRefreshRunnerForTest(std::function<void()> runner) {
    m_captureRefreshRunner = std::move(runner);
}

bool TestControlServer::isListening() const { return m_server.isListening(); }

quint16 TestControlServer::serverPort() const { return m_server.serverPort(); }

QHostAddress TestControlServer::serverAddress() const { return m_server.serverAddress(); }

int TestControlServer::pendingAsyncCount() const { return m_pendingAsync; }

void TestControlServer::onNewConnection() {
    while (QTcpSocket* socket = m_server.nextPendingConnection()) {
        m_connections.insert(socket, Connection{});
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onSocketReadyRead(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { onSocketDisconnected(socket); });
    }
}

void TestControlServer::onSocketDisconnected(QTcpSocket* socket) {
    m_connections.remove(socket);
    socket->deleteLater();
}

void TestControlServer::onSocketReadyRead(QTcpSocket* socket) {
    auto it = m_connections.find(socket);
    if (it == m_connections.end() || it->handled)
        return;

    Connection& conn = it.value();
    conn.buffer.append(socket->readAll());

    if (!conn.headersParsed) {
        const qsizetype end = conn.buffer.indexOf("\r\n\r\n");
        if (end < 0) {
            if (conn.buffer.size() > kMaxHeaderBytes) {
                conn.handled = true;
                sendError(socket, 413, QStringLiteral("headers_too_large"));
            }
            return;
        }
        if (end > kMaxHeaderBytes) {
            conn.handled = true;
            sendError(socket, 413, QStringLiteral("headers_too_large"));
            return;
        }
        conn.headerEnd = end;
        conn.headersParsed = true;

        const QByteArray headerBlock = conn.buffer.left(end);
        const QList<QByteArray> lines = headerBlock.split('\n');
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const QByteArray line = lines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon <= 0)
                continue;
            const QByteArray key = line.left(colon).trimmed().toLower();
            const QByteArray value = line.mid(colon + 1).trimmed();
            if (key == "content-length") {
                bool ok = false;
                const qint64 length = value.toLongLong(&ok);
                if (!ok || length < 0 || length > kMaxBodyBytes) {
                    conn.handled = true;
                    sendError(socket, length > kMaxBodyBytes ? 413 : 400, QStringLiteral("invalid_content_length"));
                    return;
                }
                conn.contentLength = static_cast<qsizetype>(length);
            }
        }
    }

    const qsizetype bodyStart = conn.headerEnd + 4;
    if (conn.buffer.size() - bodyStart < conn.contentLength)
        return;

    conn.handled = true;

    const QByteArray headerBlock = conn.buffer.left(conn.headerEnd);
    const QList<QByteArray> lines = headerBlock.split('\n');
    if (lines.isEmpty()) {
        sendError(socket, 400, QStringLiteral("malformed_request"));
        return;
    }

    const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) {
        sendError(socket, 400, QStringLiteral("malformed_request_line"));
        return;
    }

    HttpRequest request;
    request.method = requestLine.at(0).toUpper();
    const QUrl target = QUrl::fromEncoded(requestLine.at(1));
    request.path = target.path();
    const QUrlQuery query(target);
    for (const auto& pair : query.queryItems(QUrl::FullyDecoded)) request.query.insert(pair.first, pair.second);

    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        request.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
    }
    request.body = conn.buffer.mid(bodyStart, conn.contentLength);

    dispatch(socket, request);
}

bool TestControlServer::authorize(const HttpRequest& request) const {
    if (m_token.isEmpty())
        return true;

    const QByteArray header = request.headers.value(QByteArrayLiteral("authorization"));
    constexpr QByteArrayView prefix("Bearer ");
    if (!header.startsWith(prefix))
        return false;

    const QByteArray presented = header.mid(prefix.size());
    return constantTimeEquals(presented, m_token);
}

QQuickWindow* TestControlServer::targetWindow() const {
    if (m_window)
        return m_window.data();
    return qobject_cast<QQuickWindow*>(QGuiApplication::focusWindow());
}

AudioEngine* TestControlServer::audioEngine() const {
    if (!m_application)
        return nullptr;
#ifndef Q_OS_WASM
    if (auto* engine = m_application->findChild<CallEngine*>())
        return engine->audio();
#endif
    return m_application->findChild<AudioEngine*>();
}

void TestControlServer::dispatch(QTcpSocket* socket, const HttpRequest& request) {
    if (!authorize(request)) {
        sendError(socket, 401, QStringLiteral("unauthorized"));
        return;
    }

    const bool isGet = request.method == "GET";
    const bool isPost = request.method == "POST";

    if (request.path == QLatin1StringView("/health")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleHealth(socket);
    }
    if (request.path == QLatin1StringView("/state")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleState(socket);
    }
    if (request.path == QLatin1StringView("/ui/tree")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleUiTree(socket, request);
    }
    if (request.path == QLatin1StringView("/ui/screenshot")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleUiScreenshot(socket);
    }
    if (request.path == QLatin1StringView("/stats/media")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleStatsMedia(socket);
    }
    if (request.path == QLatin1StringView("/stats/ui")) {
        if (!isGet)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleStatsUi(socket);
    }
    if (request.path == QLatin1StringView("/stats/ui/reset")) {
        if (!isPost)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));
        return handleStatsUiReset(socket);
    }

    if (request.path == QLatin1StringView("/ui/click") || request.path == QLatin1StringView("/ui/type") ||
        request.path.startsWith(QLatin1StringView("/action/"))) {
        if (!isPost)
            return sendError(socket, 405, QStringLiteral("method_not_allowed"));

        const auto parsed = parseJsonBody(request.body);
        if (!parsed)
            return sendError(socket, 400, parsed.error());
        const QJsonObject& body = *parsed;

        if (request.path == QLatin1StringView("/ui/click"))
            return handleUiClick(socket, body);
        if (request.path == QLatin1StringView("/ui/type"))
            return handleUiType(socket, body);
        if (request.path == QLatin1StringView("/action/login"))
            return handleLogin(socket, body);
        if (request.path == QLatin1StringView("/action/logout"))
            return handleLogout(socket);
        if (request.path == QLatin1StringView("/action/select-server"))
            return handleSelectServer(socket, body);
        if (request.path == QLatin1StringView("/action/create-server"))
            return handleCreateServer(socket, body);
        if (request.path == QLatin1StringView("/action/join-voice"))
            return handleJoinVoice(socket, body);
        if (request.path == QLatin1StringView("/action/leave-voice"))
            return handleLeaveVoice(socket);
        if (request.path == QLatin1StringView("/action/set-voice"))
            return handleSetVoice(socket, body);
        if (request.path == QLatin1StringView("/action/play-soundboard"))
            return handlePlaySoundboard(socket, body);
        if (request.path == QLatin1StringView("/action/start-stream"))
            return handleStartStream(socket, body);
        if (request.path == QLatin1StringView("/action/stop-stream"))
            return handleStopStream(socket);
        if (request.path == QLatin1StringView("/action/watch-stream"))
            return handleWatchStream(socket, body);
        if (request.path == QLatin1StringView("/action/set-camera"))
            return handleSetCamera(socket, body);
        if (request.path == QLatin1StringView("/action/send-message"))
            return handleSendMessage(socket, body);
        if (request.path == QLatin1StringView("/action/edit-message"))
            return handleEditMessage(socket, body);
        if (request.path == QLatin1StringView("/action/delete-message"))
            return handleDeleteMessage(socket, body);
        if (request.path == QLatin1StringView("/action/create-invite"))
            return handleCreateInvite(socket, body);
        if (request.path == QLatin1StringView("/action/join-invite"))
            return handleJoinInvite(socket, body);
        if (request.path == QLatin1StringView("/action/open-space"))
            return handleOpenSpace(socket, body);
        if (request.path == QLatin1StringView("/action/space-move"))
            return handleSpaceMove(socket, body);
        if (request.path == QLatin1StringView("/action/open-activity"))
            return handleOpenActivity(socket, body);
        if (request.path == QLatin1StringView("/action/set-appearance"))
            return handleSetAppearance(socket, body);
    }

    sendError(socket, 404, QStringLiteral("not_found"));
}

void TestControlServer::handleHealth(QTcpSocket* socket) const {
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("version"), QString::fromLatin1(driscord::kVersion));
    payload.insert(QStringLiteral("apiUrl"), m_application ? m_application->apiBaseUrl() : QString{});
    payload.insert(QStringLiteral("pid"), static_cast<qint64>(QCoreApplication::applicationPid()));
    sendJson(socket, 200, payload);
}

void TestControlServer::handleState(QTcpSocket* socket) const {
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);

    AuthManager* auth = m_application ? m_application->auth() : nullptr;
    Session* session = m_application ? m_application->session() : nullptr;
    LocalMedia* media = m_application ? m_application->media() : nullptr;
    Directory* directory = session ? session->directory() : nullptr;
    Call* call = session ? session->call() : nullptr;

    payload.insert(QStringLiteral("screen"),
                   m_application ? screenName(m_application->screen()) : QStringLiteral("Unknown"));
    payload.insert(QStringLiteral("authenticated"), auth != nullptr && auth->loggedIn());
    payload.insert(QStringLiteral("authPending"), auth != nullptr && auth->authPending());
    payload.insert(QStringLiteral("username"),
                   session && session->profile() ? session->profile()->username()
                                                 : (auth ? auth->username() : QString{}));
    payload.insert(QStringLiteral("userId"),
                   session && session->profile() ? session->profile()->id() : (auth ? auth->userId() : 0));

    payload.insert(QStringLiteral("serverId"), directory ? directory->selectedServerId() : -1);
    payload.insert(QStringLiteral("serverName"), directory ? directory->selectedServerName() : QString{});
    payload.insert(QStringLiteral("channelId"), directory ? directory->selectedChannelId() : -1);
    payload.insert(QStringLiteral("channelName"), directory ? directory->selectedChannelName() : QString{});

    QJsonArray servers;
    QJsonArray textChannels;
    QJsonArray voiceChannels;
    if (directory) {
        for (const auto sid : directory->serverIds()) {
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), static_cast<int>(sid.value));
            entry.insert(QStringLiteral("name"), directory->serverName(sid));
            servers.append(entry);
        }
        for (const auto& ch : directory->textChannels()) {
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), static_cast<int>(ch.id.value));
            entry.insert(QStringLiteral("name"), ch.name);
            textChannels.append(entry);
        }
        for (const auto& ch : directory->voiceChannels()) {
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), ch.id);
            entry.insert(QStringLiteral("name"), ch.name);
            voiceChannels.append(entry);
        }
    }
    payload.insert(QStringLiteral("servers"), servers);
    payload.insert(QStringLiteral("textChannels"), textChannels);
    payload.insert(QStringLiteral("voiceChannels"), voiceChannels);

    const bool inVoice = call != nullptr && !call->ended();
    payload.insert(QStringLiteral("inVoice"), inVoice);
    payload.insert(QStringLiteral("callState"), call ? callStateName(call->state()) : QStringLiteral("Idle"));
    payload.insert(QStringLiteral("callServerId"), call ? call->qmlServerId() : -1);
    payload.insert(QStringLiteral("callChannelId"), call ? call->qmlChannelId() : -1);
    payload.insert(QStringLiteral("callServerName"), call ? call->serverName() : QString{});
    payload.insert(QStringLiteral("callChannelName"), call ? call->channelName() : QString{});

    payload.insert(QStringLiteral("streaming"), media != nullptr && media->sharing());
    payload.insert(QStringLiteral("sharingSource"), media ? media->sharingSource() : QString{});
    payload.insert(QStringLiteral("cameraEnabled"), media != nullptr && media->cameraOn());

    if (media) {
        payload.insert(QStringLiteral("cameraDevices"), deviceListToJson(media->cameraDevices(), false));
        payload.insert(QStringLiteral("selectedCamera"), media->cameraDevice());
        payload.insert(QStringLiteral("cameraEffect"), media->cameraBackgroundMode());
        payload.insert(QStringLiteral("cameraEffectLoading"), media->cameraBackgroundLoading());
        payload.insert(QStringLiteral("cameraEffectError"), media->cameraBackgroundError());

        // Read only already-populated capture/audio targets; never trigger refresh/portal pickers from /state.
        QJsonArray captureTargetsArr;
        if (CaptureTargets* capTargets = media->captureTargets()) {
            for (int row = 0; row < capTargets->count(); ++row) {
                const QModelIndex idx = capTargets->index(row);
                QJsonObject entry;
                entry.insert(QStringLiteral("row"), row);
                entry.insert(QStringLiteral("id"), capTargets->data(idx, CaptureTargets::TargetIdRole).toString());
                entry.insert(QStringLiteral("name"), capTargets->data(idx, CaptureTargets::NameRole).toString());
                entry.insert(QStringLiteral("portal"), capTargets->data(idx, CaptureTargets::PortalRole).toBool());
                if (const auto sel = capTargets->selection(row))
                    entry.insert(QStringLiteral("kind"), captureKindName(sel->kind));
                captureTargetsArr.append(entry);
            }
        }
        payload.insert(QStringLiteral("captureTargets"), captureTargetsArr);

        QJsonArray audioTargetsArr;
        if (CaptureTargets* audTargets = media->audioTargets()) {
            for (int row = 0; row < audTargets->count(); ++row) {
                const QModelIndex idx = audTargets->index(row);
                const auto [shareMode, target] = audTargets->audio(row);
                QJsonObject entry;
                entry.insert(QStringLiteral("row"), row);
                entry.insert(QStringLiteral("id"), audTargets->data(idx, CaptureTargets::TargetIdRole).toString());
                entry.insert(QStringLiteral("name"), audTargets->data(idx, CaptureTargets::NameRole).toString());
                entry.insert(QStringLiteral("shareAudio"), shareAudioModeName(shareMode));
                if (shareMode == driscord::media::ShareAudio::Target)
                    entry.insert(QStringLiteral("scope"), audioCaptureScopeName(target.scope));
                audioTargetsArr.append(entry);
            }
        }
        payload.insert(QStringLiteral("audioTargets"), audioTargetsArr);
    }

    if (AudioEngine* audio = audioEngine()) {
        const VoiceMode::Value mode = audio->voice();
        const QVariantList inputs = audio->inputDevices();
        const QVariantList outputs = audio->outputDevices();
        payload.insert(QStringLiteral("voiceMode"), voiceModeName(mode));
        payload.insert(QStringLiteral("muted"), mode == VoiceMode::Muted || mode == VoiceMode::Deafened);
        payload.insert(QStringLiteral("deafened"), mode == VoiceMode::Deafened);
        payload.insert(QStringLiteral("noiseSuppression"), audio->noiseSuppression());
        payload.insert(QStringLiteral("echoCancellation"), audio->echoCancellation());
        payload.insert(QStringLiteral("autoGainControl"), audio->autoGainControl());
        payload.insert(QStringLiteral("audioInputDevices"), deviceListToJson(inputs, true));
        payload.insert(QStringLiteral("audioOutputDevices"), deviceListToJson(outputs, true));
        payload.insert(QStringLiteral("selectedAudioInput"), selectedDeviceIdAt(inputs, audio->inputDeviceIndex()));
        payload.insert(QStringLiteral("selectedAudioOutput"), selectedDeviceIdAt(outputs, audio->outputDeviceIndex()));
    }

    if (AppearanceSettings* appearance = m_application ? m_application->appearance() : nullptr) {
        const QVariantMap values = appearance->values();
        payload.insert(QStringLiteral("palette"), appearance->palette());
        payload.insert(QStringLiteral("paletteBase"), appearance->paletteBase());
        payload.insert(QStringLiteral("theme"), values.value(QStringLiteral("mode")).toString());
        payload.insert(QStringLiteral("reducedMotion"), values.value(QStringLiteral("reducedMotion")).toBool());
    }
    if (m_application)
        payload.insert(QStringLiteral("uiScale"), m_application->uiScale());

    if (directory) {
        QJsonArray spaceChannels;
        for (const auto& entry : directory->spaceChannels()) {
            const QVariantMap map = entry.toMap();
            QJsonObject item;
            item.insert(QStringLiteral("id"), map.value(QStringLiteral("id")).toInt());
            item.insert(QStringLiteral("name"), map.value(QStringLiteral("name")).toString());
            item.insert(QStringLiteral("selected"), map.value(QStringLiteral("selected")).toBool());
            spaceChannels.append(item);
        }
        payload.insert(QStringLiteral("spaceChannels"), spaceChannels);
        payload.insert(QStringLiteral("createdInviteCode"), directory->createdInviteCode());
        payload.insert(QStringLiteral("inviteBusy"), directory->inviteBusy());
    }

    SpacesScene* spaceScene = session ? session->spaceScene() : nullptr;
    const bool spaceReady = isSpaceReadyForMove(spaceScene);
    payload.insert(QStringLiteral("inSpace"), spaceScene != nullptr && spaceScene->live());
    payload.insert(QStringLiteral("spaceReady"), spaceReady);
    payload.insert(QStringLiteral("spaceServerId"), spaceScene ? spaceScene->serverId() : 0);
    payload.insert(QStringLiteral("spaceChannelId"), spaceScene ? spaceScene->channelId() : 0);

    Activities* activities = session ? session->activities() : nullptr;
    payload.insert(QStringLiteral("activityView"),
                   activities ? activityViewName(activities->view()) : QStringLiteral("Call"));
    payload.insert(QStringLiteral("activityAppId"),
                   activities && activities->currentSession() ? activities->currentSession()->appId() : QString{});
    payload.insert(QStringLiteral("activityCatalogReady"), activities != nullptr && !activities->apps().isEmpty());
    payload.insert(QStringLiteral("activityPending"), activities != nullptr && activities->pending());

    QJsonArray recentMessages;
    if (Messages* messages = session ? session->messages() : nullptr) {
        const auto& allMessages = messages->core().messages();
        const qsizetype limit =
            std::min<qsizetype>(static_cast<qsizetype>(allMessages.size()), kMaxRecentMessagesInState);
        for (qsizetype i = 0; i < limit; ++i) {
            const auto& msg = allMessages.at(static_cast<std::size_t>(i));
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), static_cast<qint64>(msg.id.value));
            entry.insert(QStringLiteral("authorId"), static_cast<int>(msg.author_id.value));
            entry.insert(QStringLiteral("text"), QString::fromStdString(msg.content));
            entry.insert(QStringLiteral("edited"), msg.edited_at.has_value());
            recentMessages.append(entry);
        }
    }
    payload.insert(QStringLiteral("recentMessages"), recentMessages);

    QJsonArray participantsArray;
    if (call && call->participants()) {
        Participants* model = call->participants();
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex idx = model->index(row);
            const bool camera = idx.data(Participants::CameraRole).toBool();
            const bool streaming = idx.data(Participants::StreamingRole).toBool();
            const QString sinkId = idx.data(Participants::SinkIdRole).toString();
            const QString streamSinkId = idx.data(Participants::StreamSinkIdRole).toString();

            QJsonArray videoTracks;
            if (camera || !sinkId.isEmpty()) {
                QJsonObject track;
                track.insert(QStringLiteral("kind"), QStringLiteral("camera"));
                track.insert(QStringLiteral("sinkId"), sinkId);
                track.insert(QStringLiteral("paused"), idx.data(Participants::CameraPausedRole).toBool());
                videoTracks.append(track);
            }
            if (streaming || !streamSinkId.isEmpty()) {
                QJsonObject track;
                track.insert(QStringLiteral("kind"), QStringLiteral("screen"));
                track.insert(QStringLiteral("sinkId"), streamSinkId);
                track.insert(QStringLiteral("paused"), idx.data(Participants::ScreenPausedRole).toBool());
                videoTracks.append(track);
            }

            QJsonObject participant;
            participant.insert(QStringLiteral("key"), idx.data(Participants::KeyRole).toString());
            participant.insert(QStringLiteral("userId"), idx.data(Participants::UserIdRole).toInt());
            participant.insert(QStringLiteral("label"), idx.data(Participants::LabelRole).toString());
            participant.insert(QStringLiteral("isYou"), idx.data(Participants::IsYouRole).toBool());
            participant.insert(QStringLiteral("speaking"), idx.data(Participants::SpeakingRole).toBool());
            participant.insert(QStringLiteral("streaming"), streaming);
            participant.insert(QStringLiteral("camera"), camera);
            participant.insert(QStringLiteral("watching"), idx.data(Participants::WatchingRole).toBool());
            participant.insert(QStringLiteral("videoSinkId"), sinkId);
            participant.insert(QStringLiteral("streamSinkId"), streamSinkId);
            participant.insert(QStringLiteral("videoTracks"), videoTracks);
            participantsArray.append(participant);
        }
    }
    payload.insert(QStringLiteral("participants"), participantsArray);

    sendJson(socket, 200, payload);
}

void TestControlServer::handleUiTree(QTcpSocket* socket, const HttpRequest& request) const {
    QQuickWindow* window = targetWindow();
    if (!window || !window->contentItem())
        return sendError(socket, 503, QStringLiteral("window_unavailable"));

    const bool includeAll =
        request.query.value(QStringLiteral("all")) == QLatin1StringView("1") ||
        request.query.value(QStringLiteral("all")).compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
    int maxDepth = kDefaultUiTreeMaxDepth;
    if (request.query.contains(QStringLiteral("maxDepth"))) {
        bool ok = false;
        const int parsed = request.query.value(QStringLiteral("maxDepth")).toInt(&ok);
        if (ok)
            maxDepth = std::clamp(parsed, 1, kMaxUiTreeDepth);
    }

    QJsonArray items;
    collectUiTree(window->contentItem(), 0, maxDepth, includeAll, items);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("windowWidth"), window->width());
    payload.insert(QStringLiteral("windowHeight"), window->height());
    payload.insert(QStringLiteral("items"), items);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleUiClick(QTcpSocket* socket, const QJsonObject& body) const {
    QQuickWindow* window = targetWindow();
    if (!window || !window->contentItem())
        return sendError(socket, 503, QStringLiteral("window_unavailable"));

    QPointF scenePos;
    QString matchedName;

    const QString objectName = body.value(QStringLiteral("objectName")).toString();
    const QString text = body.value(QStringLiteral("text")).toString();
    if (!objectName.isEmpty() || !text.isEmpty()) {
        QList<QQuickItem*> matches;
        findMatchingItems(window->contentItem(), objectName, text, matches);
        if (matches.isEmpty())
            return sendError(socket, 404, QStringLiteral("item_not_found"));

        const int index =
            std::clamp(body.value(QStringLiteral("index")).toInt(0), 0, static_cast<int>(matches.size()) - 1);
        QQuickItem* item = matches.at(index);
        scenePos = item->mapToScene(QPointF(item->width() * 0.5, item->height() * 0.5));
        matchedName = item->objectName();
    } else if (body.contains(QStringLiteral("x")) && body.contains(QStringLiteral("y"))) {
        scenePos = QPointF(body.value(QStringLiteral("x")).toDouble(), body.value(QStringLiteral("y")).toDouble());
    } else {
        return sendError(socket, 400, QStringLiteral("missing_selector"));
    }

    const QPointF globalPos = window->mapToGlobal(scenePos);

    QMouseEvent move(QEvent::MouseMove, scenePos, scenePos, globalPos, Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QMouseEvent
        press(QEvent::MouseButtonPress, scenePos, scenePos, globalPos, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,
                        scenePos,
                        scenePos,
                        globalPos,
                        Qt::LeftButton,
                        Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(window, &move);
    QCoreApplication::sendEvent(window, &press);
    QCoreApplication::sendEvent(window, &release);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("objectName"), matchedName);
    payload.insert(QStringLiteral("x"), scenePos.x());
    payload.insert(QStringLiteral("y"), scenePos.y());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleUiType(QTcpSocket* socket, const QJsonObject& body) const {
    QQuickWindow* window = targetWindow();
    if (!window || !window->contentItem())
        return sendError(socket, 503, QStringLiteral("window_unavailable"));

    const QString objectName = body.value(QStringLiteral("objectName")).toString();
    const QString text = body.value(QStringLiteral("text")).toString();
    if (objectName.isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_object_name"));

    QList<QQuickItem*> matches;
    findMatchingItems(window->contentItem(), objectName, {}, matches);
    if (matches.isEmpty())
        return sendError(socket, 404, QStringLiteral("item_not_found"));

    const int index = std::clamp(body.value(QStringLiteral("index")).toInt(0), 0, static_cast<int>(matches.size()) - 1);
    QQuickItem* item = matches.at(index);
    QQuickItem* editor = findTextEditor(item);
    QQuickItem* target = editor ? editor : item;

    target->forceActiveFocus(Qt::OtherFocusReason);

    const bool clearFirst = body.value(QStringLiteral("clear")).toBool(false);
    if (clearFirst)
        target->setProperty("text", QString{});

    const QString before = itemText(target);
    for (const QChar ch : text) {
        const QString glyph(ch);
        QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, glyph);
        QKeyEvent release(QEvent::KeyRelease, 0, Qt::NoModifier, glyph);
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
    }

    if (!text.isEmpty() && itemText(target) == before)
        target->setProperty("text", before + text);

    if (body.value(QStringLiteral("submit")).toBool(false)) {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
        QCoreApplication::sendEvent(window, &press);
        QCoreApplication::sendEvent(window, &release);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("objectName"), item->objectName());
    payload.insert(QStringLiteral("length"), itemText(target).size());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleUiScreenshot(QTcpSocket* socket) const {
    QQuickWindow* window = targetWindow();
    if (!window)
        return sendError(socket, 503, QStringLiteral("window_unavailable"));

    QImage image = window->grabWindow();
    if (image.isNull())
        return sendError(socket, 503, QStringLiteral("screenshot_unavailable"));

    if (QQuickItem* root = window->contentItem()) {
        QList<QRectF> sensitiveRects;
        collectPasswordRects(root, {}, false, sensitiveRects);
        if (!sensitiveRects.isEmpty()) {
            if (image.format() != QImage::Format_ARGB32 && image.format() != QImage::Format_ARGB32_Premultiplied &&
                image.format() != QImage::Format_RGB32) {
                image = image.convertToFormat(QImage::Format_ARGB32);
            }

            const qreal origDpr = image.devicePixelRatio();
            const qreal scaleX = window->width() > 0
                                     ? static_cast<qreal>(image.width()) / static_cast<qreal>(window->width())
                                     : (origDpr > 0.0 ? origDpr : 1.0);
            const qreal scaleY = window->height() > 0
                                     ? static_cast<qreal>(image.height()) / static_cast<qreal>(window->height())
                                     : (origDpr > 0.0 ? origDpr : 1.0);

            image.setDevicePixelRatio(1.0);
            QPainter painter(&image);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            for (const QRectF& sceneRect : sensitiveRects) {
                const QRectF pixelRect(sceneRect.x() * scaleX,
                                       sceneRect.y() * scaleY,
                                       sceneRect.width() * scaleX,
                                       sceneRect.height() * scaleY);
                const QRect clamped = pixelRect.toAlignedRect().intersected(image.rect());
                if (!clamped.isEmpty())
                    painter.fillRect(clamped, kScreenshotRedactionColor);
            }
            painter.end();
            image.setDevicePixelRatio(origDpr);
        }
    }

    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
        return sendError(socket, 500, QStringLiteral("screenshot_encode_failed"));

    sendResponse(socket, 200, QByteArrayLiteral("image/png"), png);
}

void TestControlServer::handleStatsMedia(QTcpSocket* socket) const {
    Session* session = m_application ? m_application->session() : nullptr;
    LocalMedia* media = m_application ? m_application->media() : nullptr;
    Call* call = session ? session->call() : nullptr;

    driscord::media::ScreenStreamStats outgoing{};
    QJsonArray remoteStreams;

    if (call && call->participants()) {
        Participants* model = call->participants();
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex idx = model->index(row);
            const QString key = idx.data(Participants::KeyRole).toString();
            const bool isYou = idx.data(Participants::IsYouRole).toBool();
            if (isYou) {
                outgoing = call->screenStats(key);
                continue;
            }

            const bool streaming = idx.data(Participants::StreamingRole).toBool();
            const bool watching = idx.data(Participants::WatchingRole).toBool();
            const auto remote = call->screenStats(key);
            const bool hasVideoStats = remote.video.frames_decoded_per_second.has_value() ||
                                       remote.video.frames_received_per_second.has_value() ||
                                       remote.video.decoded_width > 0 || remote.video.width > 0 ||
                                       remote.measured_kbps > 0;
            if (!streaming && !watching && !hasVideoStats)
                continue;

            const double decodedFps = remote.video.frames_decoded_per_second.value_or(remote.video.fps);
            const uint32_t width = remote.video.decoded_width > 0 ? remote.video.decoded_width : remote.video.width;
            const uint32_t height = remote.video.decoded_height > 0 ? remote.video.decoded_height : remote.video.height;

            QJsonObject entry;
            entry.insert(QStringLiteral("key"), key);
            entry.insert(QStringLiteral("label"), idx.data(Participants::LabelRole).toString());
            entry.insert(QStringLiteral("userId"), idx.data(Participants::UserIdRole).toInt());
            entry.insert(QStringLiteral("watching"), watching);
            entry.insert(QStringLiteral("fps"), decodedFps);
            entry.insert(QStringLiteral("framesDecoded"), remote.video.frames_decoded_per_second.value_or(0.0));
            entry.insert(QStringLiteral("framesReceived"), remote.video.frames_received_per_second.value_or(0.0));
            entry.insert(QStringLiteral("framesDropped"), remote.video.frames_dropped_per_second);
            entry.insert(QStringLiteral("decodeMs"), remote.video.decode_ms.value_or(0.0));
            entry.insert(QStringLiteral("width"), static_cast<int>(width));
            entry.insert(QStringLiteral("height"), static_cast<int>(height));
            entry.insert(QStringLiteral("bitrateKbps"), remote.measured_kbps);
            entry.insert(QStringLiteral("codec"), QString::fromStdString(remote.video.codec));
            entry.insert(QStringLiteral("decoder"), QString::fromStdString(remote.video.decoder));
            entry.insert(QStringLiteral("hardwareDecoder"), remote.video.decoder_hardware);
            entry.insert(QStringLiteral("videoActualDelayMs"), remote.video.delays.actual_ms.value_or(-1.0));
            entry.insert(QStringLiteral("videoTargetDelayMs"), remote.video.delays.target_ms.value_or(-1.0));
            remoteStreams.append(entry);
        }
    }

    const ProcessMemorySnapshot mem = sampleProcessMemory();
    const qint64 rssBytes = mem.residentBytes ? static_cast<qint64>(*mem.residentBytes) : 0;
    const qint64 peakRssBytes = mem.peakResidentBytes ? static_cast<qint64>(*mem.peakResidentBytes) : 0;

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("timestampMs"), QDateTime::currentMSecsSinceEpoch());
    payload.insert(QStringLiteral("inVoice"), call != nullptr && !call->ended());
    payload.insert(QStringLiteral("streaming"), media != nullptr && media->sharing());
    payload.insert(QStringLiteral("cameraEnabled"), media != nullptr && media->cameraOn());

    payload.insert(QStringLiteral("fps"), outgoing.video.fps);
    payload.insert(QStringLiteral("sourceFps"), outgoing.video.source_fps);
    payload.insert(QStringLiteral("framesEncoded"), outgoing.video.frames_encoded_per_second);
    payload.insert(QStringLiteral("framesSent"), outgoing.video.frames_sent_per_second);
    payload.insert(QStringLiteral("framesDropped"), outgoing.video.frames_dropped_per_second);
    payload.insert(QStringLiteral("encodeMs"), outgoing.video.encode_ms);
    payload.insert(QStringLiteral("bitrateKbps"), outgoing.measured_kbps);
    payload.insert(QStringLiteral("targetBitrateKbps"), outgoing.video.target_kbps);
    payload.insert(QStringLiteral("width"), static_cast<int>(outgoing.video.width));
    payload.insert(QStringLiteral("height"), static_cast<int>(outgoing.video.height));
    payload.insert(QStringLiteral("sourceWidth"), static_cast<int>(outgoing.video.source_width));
    payload.insert(QStringLiteral("sourceHeight"), static_cast<int>(outgoing.video.source_height));
    payload.insert(QStringLiteral("codec"), QString::fromStdString(outgoing.video.codec));
    payload.insert(QStringLiteral("encoderImplementation"), QString::fromStdString(outgoing.video.encoder));
    payload.insert(QStringLiteral("hardwareEncoder"), outgoing.video.encoder_hardware);
    payload.insert(QStringLiteral("qualityLimitationReason"), qualityLimitationName(outgoing.video.limitation));
    payload.insert(QStringLiteral("transmitting"), outgoing.video.transmitting);
    payload.insert(QStringLiteral("packetsPerSecond"), outgoing.video.packets_per_second);
    payload.insert(QStringLiteral("packetsLostPerSecond"), outgoing.video.packets_lost_per_second);

    payload.insert(QStringLiteral("rssBytes"), rssBytes);
    payload.insert(QStringLiteral("rssMb"), static_cast<double>(rssBytes) / (1024.0 * 1024.0));
    payload.insert(QStringLiteral("peakRssBytes"), peakRssBytes);
    payload.insert(QStringLiteral("threads"), mem.threads ? static_cast<qint64>(*mem.threads) : 0);
    payload.insert(QStringLiteral("callStats"), call ? QJsonObject::fromVariantMap(call->stats()) : QJsonObject{});
    payload.insert(QStringLiteral("remoteStreams"), remoteStreams);

    sendJson(socket, 200, payload);
}

void TestControlServer::handleStatsUi(QTcpSocket* socket) const {
    if (!m_uiMonitor)
        return sendError(socket, 503, QStringLiteral("ui_monitor_unavailable"));
    sendJson(socket, 200, m_uiMonitor->snapshot());
}

void TestControlServer::handleStatsUiReset(QTcpSocket* socket) const {
    if (!m_uiMonitor)
        return sendError(socket, 503, QStringLiteral("ui_monitor_unavailable"));
    m_uiMonitor->reset();
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleLogin(QTcpSocket* socket, const QJsonObject& body) const {
    if (!m_application || !m_application->auth())
        return sendError(socket, 503, QStringLiteral("application_unavailable"));

    const QString username = body.value(QStringLiteral("username")).toString();
    const QString password = body.value(QStringLiteral("password")).toString();
    if (username.isEmpty() || password.isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_credentials"));

    AuthManager* auth = m_application->auth();
    auth->login(username, password);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("authPending"), auth->authPending());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleLogout(QTcpSocket* socket) const {
    if (!m_application || !m_application->auth())
        return sendError(socket, 503, QStringLiteral("application_unavailable"));

    AuthManager* auth = m_application->auth();
    if (!auth->loggedIn())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    auth->logout();

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("authenticated"), auth->loggedIn());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSelectServer(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    Directory* directory = session->directory();
    const auto serverId = resolveServerId(directory, body);
    if (!serverId)
        return sendError(socket, 404, QStringLiteral("server_not_found"));

    directory->selectServer(*serverId);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("serverId"), *serverId);
    payload.insert(QStringLiteral("serverName"), directory->serverName(handlers::ServerId{*serverId}));
    sendJson(socket, 200, payload);
}

void TestControlServer::handleCreateServer(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    const QString name = body.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_server_name"));

    const QString description = body.value(QStringLiteral("description")).toString();
    session->directory()->createServer(name, description);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("name"), name);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleJoinVoice(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    Directory* directory = session->directory();
    int serverId = directory->selectedServerId();
    if (const auto resolvedServer = resolveServerId(directory, body)) {
        serverId = *resolvedServer;
        if (directory->selectedServerId() != serverId)
            directory->selectServer(serverId);
    }
    if (serverId < 0)
        return sendError(socket, 404, QStringLiteral("server_not_selected"));

    const auto channelId = resolveVoiceChannelId(directory, body);
    if (!channelId)
        return sendError(socket, 404, QStringLiteral("voice_channel_not_found"));

    session->joinVoiceChannel(serverId, *channelId);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("serverId"), serverId);
    payload.insert(QStringLiteral("channelId"), *channelId);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleLeaveVoice(QTcpSocket* socket) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session)
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    session->leaveCall();

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSetVoice(QTcpSocket* socket, const QJsonObject& body) const {
    AudioEngine* audio = audioEngine();
    if (!audio)
        return sendError(socket, 503, QStringLiteral("audio_unavailable"));

    const bool hasVoiceMode = body.contains(QStringLiteral("voiceMode"));
    const bool hasMute = body.contains(QStringLiteral("mute"));
    const bool hasDeafen = body.contains(QStringLiteral("deafen"));
    const bool hasPtt = body.contains(QStringLiteral("pushToTalk"));
    const bool hasPttHeld = body.contains(QStringLiteral("pushToTalkHeld"));
    const bool hasNoise = body.contains(QStringLiteral("noiseSuppression"));
    const bool hasAec = body.contains(QStringLiteral("echoCancellation"));
    const bool hasAgc = body.contains(QStringLiteral("autoGainControl"));
    const bool hasMasterVol = body.contains(QStringLiteral("masterVolume"));
    const bool hasNotifVol = body.contains(QStringLiteral("notificationVolume"));
    const bool hasInputVol = body.contains(QStringLiteral("inputVolume"));
    const bool hasSensitivity = body.contains(QStringLiteral("inputSensitivity"));
    const bool hasRnnoiseThresh = body.contains(QStringLiteral("rnnoiseThreshold"));
    const bool hasInputDevice = body.contains(QStringLiteral("inputDevice"));
    const bool hasOutputDevice = body.contains(QStringLiteral("outputDevice"));

    if (!hasVoiceMode && !hasMute && !hasDeafen && !hasPtt && !hasPttHeld && !hasNoise && !hasAec && !hasAgc &&
        !hasMasterVol && !hasNotifVol && !hasInputVol && !hasSensitivity && !hasRnnoiseThresh && !hasInputDevice &&
        !hasOutputDevice) {
        return sendError(socket, 400, QStringLiteral("missing_voice_parameters"));
    }

    if (hasVoiceMode && (hasMute || hasDeafen))
        return sendError(socket, 400, QStringLiteral("conflicting_voice_mode"));

    std::optional<VoiceMode::Value> voiceMode;
    if (hasVoiceMode) {
        if (!body.value(QStringLiteral("voiceMode")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_voice_mode"));
        voiceMode = parseVoiceMode(body.value(QStringLiteral("voiceMode")).toString());
        if (!voiceMode)
            return sendError(socket, 400, QStringLiteral("invalid_voice_mode"));
    }

    if (hasMute && !body.value(QStringLiteral("mute")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_mute"));
    if (hasDeafen && !body.value(QStringLiteral("deafen")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_deafen"));
    if (hasPtt && !body.value(QStringLiteral("pushToTalk")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_push_to_talk"));
    if (hasPttHeld && !body.value(QStringLiteral("pushToTalkHeld")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_push_to_talk_held"));
    if (hasAec && !body.value(QStringLiteral("echoCancellation")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_echo_cancellation"));
    if (hasAgc && !body.value(QStringLiteral("autoGainControl")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_auto_gain_control"));

    QString noiseMode;
    if (hasNoise) {
        if (!body.value(QStringLiteral("noiseSuppression")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_noise_suppression"));
        noiseMode = body.value(QStringLiteral("noiseSuppression")).toString().trimmed().toLower();
        if (!driscord::media::parse_noise_suppression(noiseMode.toStdString()))
            return sendError(socket, 400, QStringLiteral("invalid_noise_suppression"));
    }

    const auto validateFiniteNumber = [&](const QString& key) -> std::optional<double> {
        const QJsonValue v = body.value(key);
        if (!v.isDouble())
            return std::nullopt;
        const double d = v.toDouble();
        if (!std::isfinite(d))
            return std::nullopt;
        return d;
    };

    std::optional<double> masterVol;
    if (hasMasterVol) {
        masterVol = validateFiniteNumber(QStringLiteral("masterVolume"));
        if (!masterVol || *masterVol < 0.0 || *masterVol > 2.0)
            return sendError(socket, 400, QStringLiteral("invalid_master_volume"));
    }
    std::optional<double> notifVol;
    if (hasNotifVol) {
        notifVol = validateFiniteNumber(QStringLiteral("notificationVolume"));
        if (!notifVol || *notifVol < 0.0 || *notifVol > 1.0)
            return sendError(socket, 400, QStringLiteral("invalid_notification_volume"));
    }
    std::optional<double> inputVol;
    if (hasInputVol) {
        inputVol = validateFiniteNumber(QStringLiteral("inputVolume"));
        if (!inputVol || *inputVol < 0.0 || *inputVol > 2.0)
            return sendError(socket, 400, QStringLiteral("invalid_input_volume"));
    }
    std::optional<double> sensitivity;
    if (hasSensitivity) {
        sensitivity = validateFiniteNumber(QStringLiteral("inputSensitivity"));
        if (!sensitivity)
            return sendError(socket, 400, QStringLiteral("invalid_input_sensitivity"));
    }
    std::optional<double> rnnoiseThresh;
    if (hasRnnoiseThresh) {
        rnnoiseThresh = validateFiniteNumber(QStringLiteral("rnnoiseThreshold"));
        if (!rnnoiseThresh || *rnnoiseThresh < 0.0 || *rnnoiseThresh > 100.0)
            return sendError(socket, 400, QStringLiteral("invalid_rnnoise_threshold"));
    }
    if (hasInputDevice && !body.value(QStringLiteral("inputDevice")).isString())
        return sendError(socket, 400, QStringLiteral("invalid_input_device"));
    if (hasOutputDevice && !body.value(QStringLiteral("outputDevice")).isString())
        return sendError(socket, 400, QStringLiteral("invalid_output_device"));

    if (voiceMode) {
        applyVoiceMode(audio, *voiceMode);
    } else if (hasDeafen) {
        const bool deafen = body.value(QStringLiteral("deafen")).toBool();
        if (deafen) {
            if (hasMute)
                applyVoiceMode(audio,
                               body.value(QStringLiteral("mute")).toBool() ? VoiceMode::Muted : VoiceMode::Active);
            applyVoiceMode(audio, VoiceMode::Deafened);
        } else {
            if (audio->voice() == VoiceMode::Deafened)
                audio->toggleDeafen();
            if (hasMute)
                applyVoiceMode(audio,
                               body.value(QStringLiteral("mute")).toBool() ? VoiceMode::Muted : VoiceMode::Active);
        }
    } else if (hasMute) {
        applyVoiceMode(audio, body.value(QStringLiteral("mute")).toBool() ? VoiceMode::Muted : VoiceMode::Active);
    }

    if (hasPtt || hasPttHeld) {
        const bool enabled = hasPtt ? body.value(QStringLiteral("pushToTalk")).toBool() : true;
        const bool held = hasPttHeld ? body.value(QStringLiteral("pushToTalkHeld")).toBool() : false;
        audio->setPushToTalk(enabled, held);
    }

    if (hasNoise)
        audio->setNoiseSuppression(noiseMode);
    if (hasAec)
        audio->setEchoCancellation(body.value(QStringLiteral("echoCancellation")).toBool());
    if (hasAgc)
        audio->setAutoGainControl(body.value(QStringLiteral("autoGainControl")).toBool());
    if (masterVol)
        audio->setMasterVolume(*masterVol);
    if (notifVol)
        audio->setNotificationVolume(*notifVol);
    if (inputVol)
        audio->setInputVolume(*inputVol);
    if (sensitivity)
        audio->setInputSensitivity(*sensitivity);
    if (rnnoiseThresh)
        audio->setRnnoiseThreshold(*rnnoiseThresh);
    if (hasInputDevice)
        audio->setInputDevice(body.value(QStringLiteral("inputDevice")).toString());
    if (hasOutputDevice)
        audio->setOutputDevice(body.value(QStringLiteral("outputDevice")).toString());

    const VoiceMode::Value currentMode = audio->voice();
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("voiceMode"), voiceModeName(currentMode));
    payload.insert(QStringLiteral("muted"), currentMode == VoiceMode::Muted || currentMode == VoiceMode::Deafened);
    payload.insert(QStringLiteral("deafened"), currentMode == VoiceMode::Deafened);
    payload.insert(QStringLiteral("noiseSuppression"), audio->noiseSuppression());
    payload.insert(QStringLiteral("echoCancellation"), audio->echoCancellation());
    payload.insert(QStringLiteral("autoGainControl"), audio->autoGainControl());
    payload.insert(QStringLiteral("masterVolume"), audio->masterVolume());
    payload.insert(QStringLiteral("notificationVolume"), audio->notificationVolume());
    payload.insert(QStringLiteral("inputVolume"), audio->inputVolume());
    sendJson(socket, 200, payload);
}

void TestControlServer::handlePlaySoundboard(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    Soundboard* soundboard = session ? session->soundboard() : nullptr;
    if (!session || !soundboard)
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    std::optional<double> volume;
    if (body.contains(QStringLiteral("volume"))) {
        const QJsonValue volVal = body.value(QStringLiteral("volume"));
        if (!volVal.isDouble() || !std::isfinite(volVal.toDouble()) || volVal.toDouble() < 0.0 ||
            volVal.toDouble() > 1.0) {
            return sendError(socket, 400, QStringLiteral("invalid_volume"));
        }
        volume = volVal.toDouble();
    }

    const bool stopRequested = body.value(QStringLiteral("stop")).toBool(false);
    const bool hasTarget = body.contains(QStringLiteral("id")) || body.contains(QStringLiteral("soundId")) ||
                           body.contains(QStringLiteral("name"));
    const bool refreshRequested = body.value(QStringLiteral("refresh")).toBool(false) && !hasTarget;

    Call* call = session->call();
    const bool inServerCall = call != nullptr && call->connected() && !call->privateCall();

    if (stopRequested) {
        if (volume)
            soundboard->setVolume(*volume);
        soundboard->stop();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("stopped"), true);
        payload.insert(QStringLiteral("volume"), soundboard->volume());
        return sendJson(socket, 200, payload);
    }

    if (refreshRequested) {
        if (!inServerCall)
            return sendError(socket, 409, QStringLiteral("not_in_voice"));
        if (volume)
            soundboard->setVolume(*volume);
        soundboard->refresh();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("busy"), soundboard->busy());
        payload.insert(QStringLiteral("volume"), soundboard->volume());
        return sendJson(socket, 200, payload);
    }

    std::optional<int> soundId;
    if (body.contains(QStringLiteral("soundId"))) {
        soundId = exactInt(body.value(QStringLiteral("soundId")));
        if (!soundId || *soundId <= 0)
            return sendError(socket, 400, QStringLiteral("invalid_sound_id"));
    } else if (body.contains(QStringLiteral("id"))) {
        soundId = exactInt(body.value(QStringLiteral("id")));
        if (!soundId || *soundId <= 0)
            return sendError(socket, 400, QStringLiteral("invalid_sound_id"));
    } else if (body.contains(QStringLiteral("name"))) {
        const QString name = body.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            return sendError(socket, 400, QStringLiteral("missing_sound_id"));
        std::optional<int> caseInsensitive;
        for (const auto& entry : soundboard->sounds()) {
            const QVariantMap map = entry.toMap();
            const QString candidate = map.value(QStringLiteral("name")).toString();
            const int id = map.value(QStringLiteral("id")).toInt();
            if (candidate == name) {
                soundId = id;
                break;
            }
            if (!caseInsensitive && candidate.compare(name, Qt::CaseInsensitive) == 0)
                caseInsensitive = id;
        }
        if (!soundId)
            soundId = caseInsensitive;
        if (!soundId)
            return sendError(socket, 404, QStringLiteral("sound_not_found"));
    } else {
        return sendError(socket, 400, QStringLiteral("missing_sound_id"));
    }

    const bool preview = body.value(QStringLiteral("preview")).toBool(false);
    if (preview) {
        if (!inServerCall)
            return sendError(socket, 409, QStringLiteral("not_in_voice"));
        if (volume)
            soundboard->setVolume(*volume);
        soundboard->preview(*soundId);
    } else {
        if (!soundboard->canPlay())
            return sendError(socket, 409, QStringLiteral("cannot_play_soundboard"));
        if (volume)
            soundboard->setVolume(*volume);
        soundboard->play(*soundId);
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("soundId"), *soundId);
    payload.insert(QStringLiteral("preview"), preview);
    payload.insert(QStringLiteral("canPlay"), soundboard->canPlay());
    payload.insert(QStringLiteral("volume"), soundboard->volume());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleStartStream(QTcpSocket* socket, const QJsonObject& body) {
    LocalMedia* media = m_application ? m_application->media() : nullptr;
    if (!media)
        return sendError(socket, 503, QStringLiteral("media_unavailable"));

    const QString source = body.value(QStringLiteral("source")).toString(QStringLiteral("screen:0"));
    const QSize defaultSize = media->screenResolution();
    const int width = body.value(QStringLiteral("width")).toInt(defaultSize.width() > 0 ? defaultSize.width() : 1920);
    const int height =
        body.value(QStringLiteral("height")).toInt(defaultSize.height() > 0 ? defaultSize.height() : 1080);
    const int fps = body.value(QStringLiteral("fps")).toInt(media->screenFps() > 0 ? media->screenFps() : 60);
    const bool audio = body.value(QStringLiteral("audio")).toBool(true);
    const bool refresh = body.value(QStringLiteral("refresh")).toBool(false);
    QString audioTargetId;
    if (body.contains(QStringLiteral("audioTargetId"))) {
        if (!body.value(QStringLiteral("audioTargetId")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_audio_target"));
        audioTargetId = body.value(QStringLiteral("audioTargetId")).toString().trimmed();
        if (audioTargetId.isEmpty())
            return sendError(socket, 400, QStringLiteral("invalid_audio_target"));
    }

    if (width <= 0 || height <= 0 || fps <= 0)
        return sendError(socket, 400, QStringLiteral("invalid_stream_parameters"));

    CaptureTargets* targets = media->captureTargets();
    if (!targets)
        return sendError(socket, 503, QStringLiteral("capture_targets_unavailable"));
    if (!refresh && targets->count() > 0) {
        finishStartStream(socket, source, width, height, fps, audio, audioTargetId);
        return;
    }

    struct PendingRefresh {
        bool done = false;
        QPointer<TestControlServer> server;
        QMetaObject::Connection listedConn;
        QMetaObject::Connection stoppedConn;
        QMetaObject::Connection destroyedConn;
        QPointer<QTimer> timer;

        void cancel() {
            if (done)
                return;
            done = true;
            if (server && server->m_pendingAsync > 0)
                --server->m_pendingAsync;
            if (listedConn)
                QObject::disconnect(listedConn);
            if (stoppedConn)
                QObject::disconnect(stoppedConn);
            if (destroyedConn)
                QObject::disconnect(destroyedConn);
            if (timer) {
                timer->stop();
                timer->deleteLater();
            }
        }
    };

    const quint64 generation = m_generation;
    const QPointer<TestControlServer> self(this);
    const QPointer<QTcpSocket> socketGuard(socket);
    auto pending = std::make_shared<PendingRefresh>();
    pending->server = self;
    ++m_pendingAsync;
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    pending->timer = timer;

    auto complete =
        [self, generation, socketGuard, pending, source, width, height, fps, audio, audioTargetId](bool timedOut) {
            if (pending->done)
                return;
            pending->cancel();
            if (!self || self->m_generation != generation || !socketGuard)
                return;
            if (timedOut) {
                sendError(socketGuard, 504, QStringLiteral("capture_targets_timeout"));
                return;
            }
            self->finishStartStream(socketGuard, source, width, height, fps, audio, audioTargetId);
        };

    pending->listedConn = connect(targets, &CaptureTargets::listed, this, [complete] { complete(false); });
    pending->stoppedConn = connect(this, &TestControlServer::stopped, this, [pending] { pending->cancel(); });
    pending->destroyedConn = connect(socket, &QObject::destroyed, timer, [pending] { pending->cancel(); });
    connect(timer, &QTimer::timeout, this, [complete] { complete(true); });

    timer->start(kCaptureRefreshTimeoutMs);
    if (m_captureRefreshRunner)
        m_captureRefreshRunner();
    else
        media->refreshCaptureTargets(0, 0);
}

void TestControlServer::finishStartStream(QPointer<QTcpSocket> socket,
                                          const QString& source,
                                          int width,
                                          int height,
                                          int fps,
                                          bool audio,
                                          const QString& audioTargetId) const {
    if (!socket)
        return;

    LocalMedia* media = m_application ? m_application->media() : nullptr;
    if (!media)
        return sendError(socket, 503, QStringLiteral("media_unavailable"));

    CaptureTargets* targets = media->captureTargets();
    const auto row = findCaptureRow(targets, source);
    if (!row)
        return sendError(socket, 404, QStringLiteral("capture_source_not_found"), source);

    CaptureTargets* audioTargets = media->audioTargets();
    int audioRow = -1;
    if (!audioTargetId.isEmpty()) {
        const auto resolvedAudio = findAudioRowById(audioTargets, audioTargetId);
        if (!resolvedAudio)
            return sendError(socket, 404, QStringLiteral("audio_target_not_found"), audioTargetId);
        audioRow = *resolvedAudio;
    } else {
        audioRow = findAudioRow(audioTargets, audio);
    }

    const QString targetName = targets->data(targets->index(*row), CaptureTargets::NameRole).toString();
    const QString resolvedAudioId =
        audioTargets ? audioTargets->data(audioTargets->index(audioRow), CaptureTargets::TargetIdRole).toString()
                     : QString{};
    const QString resolvedAudioName =
        audioTargets ? audioTargets->data(audioTargets->index(audioRow), CaptureTargets::NameRole).toString()
                     : QString{};
    const bool effectiveAudio =
        audioTargets ? audioTargets->audio(audioRow).first != driscord::media::ShareAudio::Off : audio;
    media->startSharing(*row, width, height, fps, audioRow);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("targetRow"), *row);
    payload.insert(QStringLiteral("targetName"), targetName);
    payload.insert(QStringLiteral("width"), width);
    payload.insert(QStringLiteral("height"), height);
    payload.insert(QStringLiteral("fps"), fps);
    payload.insert(QStringLiteral("audio"), effectiveAudio);
    payload.insert(QStringLiteral("audioRow"), audioRow);
    payload.insert(QStringLiteral("audioTargetId"), resolvedAudioId);
    payload.insert(QStringLiteral("audioTargetName"), resolvedAudioName);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleStopStream(QTcpSocket* socket) const {
    LocalMedia* media = m_application ? m_application->media() : nullptr;
    if (!media)
        return sendError(socket, 503, QStringLiteral("media_unavailable"));

    media->stopSharing();

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleWatchStream(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    Call* call = session ? session->call() : nullptr;
    if (!call || call->ended())
        return sendError(socket, 409, QStringLiteral("not_in_voice"));

    QString key = body.value(QStringLiteral("key")).toString();
    if (key.isEmpty() && call->participants()) {
        Participants* model = call->participants();
        for (int row = 0; row < model->rowCount(); ++row) {
            const QModelIndex idx = model->index(row);
            if (!idx.data(Participants::IsYouRole).toBool() && idx.data(Participants::StreamingRole).toBool()) {
                key = idx.data(Participants::KeyRole).toString();
                break;
            }
        }
    }
    if (key.isEmpty())
        return sendError(socket, 404, QStringLiteral("stream_not_found"));

    call->joinStream(key);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("key"), key);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSetCamera(QTcpSocket* socket, const QJsonObject& body) const {
    LocalMedia* media = m_application ? m_application->media() : nullptr;
    if (!media)
        return sendError(socket, 503, QStringLiteral("media_unavailable"));

    const bool hasEnabled = body.contains(QStringLiteral("enabled"));
    const bool hasDeviceId = body.contains(QStringLiteral("deviceId"));
    const bool hasEffect = body.contains(QStringLiteral("effect"));
    const bool hasBgImage = body.contains(QStringLiteral("backgroundImage"));
    if (!hasEnabled && !hasDeviceId && !hasEffect && !hasBgImage)
        return sendError(socket, 400, QStringLiteral("missing_enabled"));

    std::optional<bool> enabled;
    if (hasEnabled) {
        if (!body.value(QStringLiteral("enabled")).isBool())
            return sendError(socket, 400, QStringLiteral("invalid_enabled"));
        enabled = body.value(QStringLiteral("enabled")).toBool();
    }

    std::optional<QString> deviceId;
    if (hasDeviceId) {
        if (!body.value(QStringLiteral("deviceId")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_device_id"));
        const QString requested = body.value(QStringLiteral("deviceId")).toString().trimmed();
        if (requested.isEmpty())
            return sendError(socket, 400, QStringLiteral("invalid_device_id"));
        bool found = false;
        for (const QVariant& entry : media->cameraDevices()) {
            const QVariantMap map = entry.toMap();
            if (map.value(QStringLiteral("id")).toString() == requested) {
                found = true;
                break;
            }
        }
        if (!found)
            return sendError(socket, 404, QStringLiteral("camera_device_not_found"), requested);
        deviceId = requested;
    }

    std::optional<QString> effect;
    if (hasEffect) {
        if (!body.value(QStringLiteral("effect")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_camera_effect"));
        effect = normalizeCameraEffect(body.value(QStringLiteral("effect")).toString());
        if (!effect)
            return sendError(socket, 400, QStringLiteral("invalid_camera_effect"));
    }

    std::optional<QUrl> bgImage;
    if (hasBgImage) {
        if (!body.value(QStringLiteral("backgroundImage")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_background_image"));
        const QString rawImg = body.value(QStringLiteral("backgroundImage")).toString().trimmed();
        if (rawImg.isEmpty()) {
            bgImage = QUrl{};
        } else {
            const QUrl parsed(rawImg);
            // Treat Windows drive-letter paths (e.g. "C:/tmp/bg.png") as local files
            // rather than URLs with a single-character scheme.
            const bool isLocalPath = parsed.scheme().size() <= 1 || QDir::isAbsolutePath(rawImg);
            bgImage = isLocalPath ? QUrl::fromLocalFile(rawImg) : parsed;
        }
    }

    if (deviceId)
        media->setCameraDevice(*deviceId);
    if (bgImage)
        media->setCameraBackgroundImage(*bgImage);
    if (effect)
        media->setCameraBackgroundMode(*effect);
    if (enabled) {
        if (*enabled)
            media->startCamera();
        else
            media->stopCamera();
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("enabled"), enabled.value_or(media->cameraOn()));
    payload.insert(QStringLiteral("cameraOn"), media->cameraOn());
    payload.insert(QStringLiteral("deviceId"), deviceId.value_or(media->cameraDevice()));
    payload.insert(QStringLiteral("effect"), media->cameraBackgroundMode());
    payload.insert(QStringLiteral("effectLoading"), media->cameraBackgroundLoading());
    payload.insert(QStringLiteral("effectError"), media->cameraBackgroundError());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSendMessage(QTcpSocket* socket, const QJsonObject& body) {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->messages() || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    const QString text = body.value(QStringLiteral("text")).toString();
    if (text.isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_text"));

    Directory* directory = session->directory();
    Messages* messages = session->messages();

    const auto opened = ensureMessageChannelOpen(directory, messages, body);
    if (!opened)
        return sendError(socket, opened.error().status, opened.error().code);

    if (messages->place() == Messages::Place::None)
        return sendError(socket, 409, QStringLiteral("channel_not_selected"));

    if (!messages->core().live() || messages->core().restored())
        return sendError(socket, 409, QStringLiteral("channel_not_ready"));

    if (!messages->canSend(text))
        return sendError(socket, 409, QStringLiteral("cannot_send_message"));

    QSet<qint64> priorIds;
    for (const auto& existing : messages->core().messages()) {
        if (existing.id.value > 0)
            priorIds.insert(static_cast<qint64>(existing.id.value));
    }

    const int targetChannelId = messages->channelId();
    const int selfUserId =
        session->profile() ? session->profile()->id() : (m_application->auth() ? m_application->auth()->userId() : 0);
    const std::string expectedContent(driscord::api::trimmed(text.toStdString()));

    struct PendingSend {
        bool done = false;
        QPointer<TestControlServer> server;
        QPointer<QTimer> timer;
        QMetaObject::Connection sentConn;
        QMetaObject::Connection failedConn;
        QMetaObject::Connection placeConn;
        QMetaObject::Connection stoppedConn;
        QMetaObject::Connection socketDestroyedConn;
        QMetaObject::Connection messagesDestroyedConn;

        void cancel() {
            if (done)
                return;
            done = true;
            if (server && server->m_pendingAsync > 0)
                --server->m_pendingAsync;
            if (sentConn)
                QObject::disconnect(sentConn);
            if (failedConn)
                QObject::disconnect(failedConn);
            if (placeConn)
                QObject::disconnect(placeConn);
            if (stoppedConn)
                QObject::disconnect(stoppedConn);
            if (socketDestroyedConn)
                QObject::disconnect(socketDestroyedConn);
            if (messagesDestroyedConn)
                QObject::disconnect(messagesDestroyedConn);
            if (timer) {
                timer->stop();
                timer->deleteLater();
            }
        }
    };

    enum class SendOutcome
    {
        Sent,
        Failed,
        ChannelChanged,
        TimedOut,
    };

    const quint64 generation = m_generation;
    const QPointer<TestControlServer> self(this);
    const QPointer<QTcpSocket> socketGuard(socket);
    const QPointer<Messages> messagesGuard(messages);
    auto pending = std::make_shared<PendingSend>();
    pending->server = self;
    ++m_pendingAsync;
    auto* timer = new QTimer(this);
    timer->setSingleShot(true);
    pending->timer = timer;

    auto finish = [self,
                   generation,
                   socketGuard,
                   messagesGuard,
                   pending,
                   priorIds = std::move(priorIds),
                   targetChannelId,
                   selfUserId,
                   expectedContent](SendOutcome outcome) {
        if (pending->done)
            return;
        pending->cancel();
        if (!self || self->m_generation != generation || !socketGuard)
            return;
        switch (outcome) {
            case SendOutcome::Failed:
                sendError(socketGuard, 502, QStringLiteral("send_failed"));
                return;
            case SendOutcome::ChannelChanged:
                sendError(socketGuard, 409, QStringLiteral("channel_changed"));
                return;
            case SendOutcome::TimedOut:
                sendError(socketGuard, 504, QStringLiteral("send_timeout"));
                return;
            case SendOutcome::Sent: {
                qint64 createdId = 0;
                if (messagesGuard) {
                    for (const auto& msg : messagesGuard->core().messages()) {
                        const qint64 id = static_cast<qint64>(msg.id.value);
                        if (id <= 0 || priorIds.contains(id))
                            continue;
                        if (selfUserId > 0 && static_cast<int>(msg.author_id.value) != selfUserId)
                            continue;
                        if (msg.content != expectedContent)
                            continue;
                        createdId = std::max(createdId, id);
                    }
                }
                if (createdId <= 0) {
                    sendError(socketGuard, 502, QStringLiteral("send_unconfirmed"));
                    return;
                }
                QJsonObject payload;
                payload.insert(QStringLiteral("ok"), true);
                payload.insert(QStringLiteral("channelId"), targetChannelId);
                payload.insert(QStringLiteral("messageId"), createdId);
                payload.insert(QStringLiteral("delivered"), true);
                sendJson(socketGuard, 200, payload);
                return;
            }
        }
        LOG_ERROR() << "[test-control] unknown send outcome" << static_cast<int>(outcome);
    };

    pending->sentConn = connect(messages, &Messages::sent, this, [finish] { finish(SendOutcome::Sent); });
    pending->failedConn = connect(messages, &Messages::sendFailed, this, [finish] { finish(SendOutcome::Failed); });
    pending->placeConn =
        connect(messages, &Messages::placeChanged, this, [finish] { finish(SendOutcome::ChannelChanged); });
    pending->stoppedConn = connect(this, &TestControlServer::stopped, this, [pending] { pending->cancel(); });
    pending->socketDestroyedConn = connect(socket, &QObject::destroyed, timer, [pending] { pending->cancel(); });
    pending->messagesDestroyedConn =
        connect(messages, &QObject::destroyed, this, [finish] { finish(SendOutcome::Failed); });
    connect(timer, &QTimer::timeout, this, [finish] { finish(SendOutcome::TimedOut); });

    timer->start(kMessageSendTimeoutMs);
    messages->send(text);
    if (!pending->done && messages->sending() != Messages::Sending::Sending) {
        pending->cancel();
        sendError(socket, 409, QStringLiteral("cannot_send_message"));
    }
}

void TestControlServer::handleEditMessage(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->messages() || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    const auto messageId = body.contains(QStringLiteral("messageId"))
                               ? exactInt64(body.value(QStringLiteral("messageId")))
                               : exactInt64(body.value(QStringLiteral("id")));
    if (!messageId || *messageId <= 0)
        return sendError(socket, 400, QStringLiteral("missing_message_id"));

    const QString text = body.value(QStringLiteral("text")).toString();
    if (text.trimmed().isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_text"));

    Directory* directory = session->directory();
    Messages* messages = session->messages();

    const auto opened = ensureMessageChannelOpen(directory, messages, body);
    if (!opened)
        return sendError(socket, opened.error().status, opened.error().code);

    if (messages->place() == Messages::Place::None)
        return sendError(socket, 409, QStringLiteral("channel_not_selected"));

    if (!messages->core().live() || messages->core().restored())
        return sendError(socket, 409, QStringLiteral("channel_not_ready"));

    const handlers::Message* target = findMessage(messages, *messageId);
    if (!target)
        return sendError(socket, 404, QStringLiteral("message_not_found"));

    if (!messages->core().can_edit(*target))
        return sendError(socket, 403, QStringLiteral("cannot_edit_message"));

    const std::string utf8 = text.toStdString();
    const std::string_view trimmed = driscord::api::trimmed(utf8);
    if (trimmed.empty() || messages->remaining(text) < 0)
        return sendError(socket, 400, QStringLiteral("invalid_message_text"));

    if (trimmed == target->content)
        return sendError(socket, 409, QStringLiteral("message_unchanged"));

    messages->edit(*messageId, text);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("messageId"), *messageId);
    payload.insert(QStringLiteral("channelId"), messages->channelId());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleDeleteMessage(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->messages() || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    const auto messageId = body.contains(QStringLiteral("messageId"))
                               ? exactInt64(body.value(QStringLiteral("messageId")))
                               : exactInt64(body.value(QStringLiteral("id")));
    if (!messageId || *messageId <= 0)
        return sendError(socket, 400, QStringLiteral("missing_message_id"));

    Directory* directory = session->directory();
    Messages* messages = session->messages();

    const auto opened = ensureMessageChannelOpen(directory, messages, body);
    if (!opened)
        return sendError(socket, opened.error().status, opened.error().code);

    if (messages->place() == Messages::Place::None)
        return sendError(socket, 409, QStringLiteral("channel_not_selected"));

    if (!messages->core().live() || messages->core().restored())
        return sendError(socket, 409, QStringLiteral("channel_not_ready"));

    if (!findMessage(messages, *messageId))
        return sendError(socket, 404, QStringLiteral("message_not_found"));

    messages->remove(*messageId);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("messageId"), *messageId);
    payload.insert(QStringLiteral("channelId"), messages->channelId());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleCreateInvite(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    Directory* directory = session->directory();
    if (session->restoring() || directory->core().restored())
        return sendError(socket, 409, QStringLiteral("session_restoring"));

    if (body.contains(QStringLiteral("id")) || body.contains(QStringLiteral("serverId")) ||
        body.contains(QStringLiteral("name")) || body.contains(QStringLiteral("server"))) {
        const auto resolved = resolveServerId(directory, body);
        if (!resolved)
            return sendError(socket, 404, QStringLiteral("server_not_found"));
        if (directory->selectedServerId() != *resolved)
            directory->selectServer(*resolved);
    }

    if (directory->selectedServerId() < 0)
        return sendError(socket, 409, QStringLiteral("server_not_selected"));

    if (!directory->canCreateSelectedInvite())
        return sendError(socket, 403, QStringLiteral("cannot_create_invite"));

    if (directory->inviteBusy() || directory->ownInviteLoading())
        return sendError(socket, 409, QStringLiteral("invite_busy"));

    const bool configured = body.contains(QStringLiteral("lifetime")) || body.contains(QStringLiteral("maxUses")) ||
                            body.contains(QStringLiteral("targetChannelId")) ||
                            body.contains(QStringLiteral("greeting")) ||
                            body.contains(QStringLiteral("appearanceAccent"));

    if (configured) {
        const QString lifetime = body.contains(QStringLiteral("lifetime"))
                                     ? body.value(QStringLiteral("lifetime")).toString()
                                     : QStringLiteral("7d");
        QString maxUses;
        if (body.contains(QStringLiteral("maxUses"))) {
            const QJsonValue maxVal = body.value(QStringLiteral("maxUses"));
            if (maxVal.isString()) {
                maxUses = maxVal.toString();
            } else if (const auto parsed = exactInt(maxVal); parsed && *parsed >= 0) {
                maxUses = *parsed > 0 ? QString::number(*parsed) : QString{};
            } else {
                return sendError(socket, 400, QStringLiteral("invalid_invite_options"));
            }
        }

        int targetChannelId = 0;
        if (body.contains(QStringLiteral("targetChannelId"))) {
            const auto parsed = exactInt(body.value(QStringLiteral("targetChannelId")));
            if (!parsed || *parsed < 0)
                return sendError(socket, 400, QStringLiteral("invalid_invite_options"));
            targetChannelId = *parsed;
        }

        if (!directory->canCreateInvite(lifetime, maxUses, targetChannelId))
            return sendError(socket, 400, QStringLiteral("invalid_invite_options"));

        const QString greeting = body.value(QStringLiteral("greeting")).toString();
        const QString accent = body.value(QStringLiteral("appearanceAccent")).toString();
        directory->createConfiguredInvite(lifetime, maxUses, targetChannelId, greeting, accent);
    } else {
        directory->createInvite();
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("serverId"), directory->selectedServerId());
    payload.insert(QStringLiteral("pending"), directory->inviteBusy());
    payload.insert(QStringLiteral("createdCode"), directory->createdInviteCode());
    sendJson(socket, 200, payload);
}

void TestControlServer::handleJoinInvite(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    Directory* directory = session->directory();
    if (session->restoring() || directory->core().restored())
        return sendError(socket, 409, QStringLiteral("session_restoring"));

    const QString code = body.value(QStringLiteral("code")).toString().trimmed();
    if (code.isEmpty())
        return sendError(socket, 400, QStringLiteral("missing_invite_code"));

    if (!directory->canAcceptInvite(code))
        return sendError(socket, 400, QStringLiteral("invalid_invite_code"));

    directory->acceptInvite(code);

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("code"), code);
    sendJson(socket, 200, payload);
}

void TestControlServer::handleOpenSpace(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    if (!session || !session->directory())
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    Directory* directory = session->directory();
    if (!directory->spacesEnabled())
        return sendError(socket, 503, QStringLiteral("spaces_disabled"));

    if (session->restoring() || directory->core().restored())
        return sendError(socket, 409, QStringLiteral("session_restoring"));

    int serverId = directory->selectedServerId();
    if (body.contains(QStringLiteral("id")) || body.contains(QStringLiteral("serverId")) ||
        body.contains(QStringLiteral("name")) || body.contains(QStringLiteral("server"))) {
        const auto resolvedServer = resolveServerId(directory, body);
        if (!resolvedServer)
            return sendError(socket, 404, QStringLiteral("server_not_found"));
        serverId = *resolvedServer;
        if (directory->selectedServerId() != serverId)
            directory->selectServer(serverId);
    }
    if (serverId < 0)
        return sendError(socket, 409, QStringLiteral("server_not_selected"));

    const auto channelId = resolveSpaceChannelId(directory, body);
    if (!channelId)
        return sendError(socket, 404, QStringLiteral("space_channel_not_found"));

    if (body.contains(QStringLiteral("roomId"))) {
        const auto roomId = exactInt(body.value(QStringLiteral("roomId")));
        if (!roomId || *roomId <= 0)
            return sendError(socket, 400, QStringLiteral("invalid_room_id"));
        int floor = 0;
        if (body.contains(QStringLiteral("floor"))) {
            const auto parsedFloor = exactInt(body.value(QStringLiteral("floor")));
            if (!parsedFloor || *parsedFloor < -driscord::spaces::kMaxFloor ||
                *parsedFloor > driscord::spaces::kMaxFloor) {
                return sendError(socket, 400, QStringLiteral("invalid_floor"));
            }
            floor = *parsedFloor;
        }
        session->joinSpaceRoom(serverId, *channelId, *roomId, floor);
    } else {
        session->joinSpace(serverId, *channelId);
    }

    SpacesScene* scene = session->spaceScene();
    if (!scene || !scene->live() || scene->serverId() != serverId || scene->channelId() != *channelId)
        return sendError(socket, 409, QStringLiteral("space_open_rejected"));

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("serverId"), serverId);
    payload.insert(QStringLiteral("channelId"), *channelId);
    payload.insert(QStringLiteral("ready"), isSpaceReadyForMove(scene));
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSpaceMove(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    SpacesScene* scene = session ? session->spaceScene() : nullptr;
    if (!session || !scene)
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    if (!scene->live())
        return sendError(socket, 409, QStringLiteral("space_not_open"));

    if (body.value(QStringLiteral("stop")).toBool(false)) {
        scene->stopMovement();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("stopped"), true);
        return sendJson(socket, 200, payload);
    }

    if (!isSpaceReadyForMove(scene))
        return sendError(socket, 409, QStringLiteral("space_not_ready"));
    const driscord::spaces::Scene* layout = scene->editor()->savedLayout();

    if (body.value(QStringLiteral("returnToSpawn")).toBool(false)) {
        scene->returnToSpawn();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("returnToSpawn"), true);
        return sendJson(socket, 200, payload);
    }

    if (body.contains(QStringLiteral("roomId"))) {
        const auto roomId = exactInt(body.value(QStringLiteral("roomId")));
        if (!roomId || *roomId <= 0)
            return sendError(socket, 400, QStringLiteral("invalid_room_id"));
        const auto* room = layout->room(*roomId);
        if (!room)
            return sendError(socket, 404, QStringLiteral("space_room_not_found"));
        if (!room->voice)
            return sendError(socket, 409, QStringLiteral("room_not_voice"));
        std::vector<driscord::spaces::Cell> occupied;
        for (const auto& value : scene->members()) {
            const auto member = value.toMap();
            if (!member.value(QStringLiteral("isYou")).toBool()) {
                occupied.push_back({member.value(QStringLiteral("cellX")).toInt(),
                                    member.value(QStringLiteral("cellY")).toInt(),
                                    member.value(QStringLiteral("floor")).toInt()});
            }
        }
        if (!layout->nearest_room_cell(*roomId, occupied))
            return sendError(socket, 409, QStringLiteral("room_full"));

        const bool joinVoice = body.value(QStringLiteral("joinVoice")).toBool(false);
        scene->moveToRoom(*roomId, joinVoice);
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("roomId"), *roomId);
        payload.insert(QStringLiteral("joinVoice"), joinVoice);
        return sendJson(socket, 200, payload);
    }

    if (body.contains(QStringLiteral("x")) && body.contains(QStringLiteral("y"))) {
        const auto x = exactInt(body.value(QStringLiteral("x")));
        const auto y = exactInt(body.value(QStringLiteral("y")));
        if (!x || !y)
            return sendError(socket, 400, QStringLiteral("invalid_coordinates"));

        int floor = 0;
        if (body.contains(QStringLiteral("floor"))) {
            const auto parsedFloor = exactInt(body.value(QStringLiteral("floor")));
            if (!parsedFloor || *parsedFloor < -driscord::spaces::kMaxFloor ||
                *parsedFloor > driscord::spaces::kMaxFloor) {
                return sendError(socket, 400, QStringLiteral("invalid_floor"));
            }
            floor = *parsedFloor;
        }

        int voiceRoom = 0;
        if (body.contains(QStringLiteral("voiceRoom"))) {
            const auto parsedRoom = exactInt(body.value(QStringLiteral("voiceRoom")));
            if (!parsedRoom || *parsedRoom < 0)
                return sendError(socket, 400, QStringLiteral("invalid_voice_room"));
            voiceRoom = *parsedRoom;
        }

        emit scene->moveRequested(*x, *y, floor, voiceRoom);

        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("x"), *x);
        payload.insert(QStringLiteral("y"), *y);
        payload.insert(QStringLiteral("floor"), floor);
        payload.insert(QStringLiteral("voiceRoom"), voiceRoom);
        return sendJson(socket, 200, payload);
    }

    sendError(socket, 400, QStringLiteral("missing_move_target"));
}

void TestControlServer::handleOpenActivity(QTcpSocket* socket, const QJsonObject& body) const {
    Session* session = m_application ? m_application->session() : nullptr;
    Activities* activities = session ? session->activities() : nullptr;
    if (!session || !activities)
        return sendError(socket, 409, QStringLiteral("not_authenticated"));

    if (!activities->supported())
        return sendError(socket, 503, QStringLiteral("activities_unsupported"));

    if (body.value(QStringLiteral("minimize")).toBool(false)) {
        activities->minimize();
        QJsonObject payload;
        payload.insert(QStringLiteral("ok"), true);
        payload.insert(QStringLiteral("view"), activityViewName(activities->view()));
        return sendJson(socket, 200, payload);
    }

    if (!activities->available())
        return sendError(socket, 409, QStringLiteral("activity_unavailable"));

    if (body.value(QStringLiteral("picker")).toBool(false)) {
        activities->showPicker();
    } else if (body.contains(QStringLiteral("appId"))) {
        if (!body.value(QStringLiteral("appId")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_app_id"));
        const QString appId = body.value(QStringLiteral("appId")).toString().trimmed();
        if (appId.isEmpty())
            return sendError(socket, 400, QStringLiteral("invalid_app_id"));

        activities->choose(appId);
        if (!activities->currentSession() || activities->currentSession()->appId() != appId) {
            if (activities->apps().isEmpty()) {
                if (!activities->pending())
                    activities->showPicker();
                return sendError(socket, 409, QStringLiteral("activity_catalog_not_ready"));
            }
            return sendError(socket, 404, QStringLiteral("activity_not_found"));
        }
    } else {
        activities->open();
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("view"), activityViewName(activities->view()));
    payload.insert(QStringLiteral("appId"),
                   activities->currentSession() ? activities->currentSession()->appId() : QString{});
    sendJson(socket, 200, payload);
}

void TestControlServer::handleSetAppearance(QTcpSocket* socket, const QJsonObject& body) const {
    if (!m_application || !m_application->appearance())
        return sendError(socket, 503, QStringLiteral("application_unavailable"));

    const bool hasTheme = body.contains(QStringLiteral("theme"));
    const bool hasMode = body.contains(QStringLiteral("mode"));
    const bool hasAccent = body.contains(QStringLiteral("accent"));
    const bool hasUiScale = body.contains(QStringLiteral("uiScale"));
    const bool hasReducedMotion = body.contains(QStringLiteral("reducedMotion"));
    const bool hasCompactLayout = body.contains(QStringLiteral("compactLayout"));
    const bool hasSimpleAppearance = body.contains(QStringLiteral("simpleAppearance"));
    const bool hasChatTextScale = body.contains(QStringLiteral("chatTextScale"));
    const bool hasBrightness = body.contains(QStringLiteral("brightness"));
    const bool hasBlur = body.contains(QStringLiteral("blur"));

    if (!hasTheme && !hasMode && !hasAccent && !hasUiScale && !hasReducedMotion && !hasCompactLayout &&
        !hasSimpleAppearance && !hasChatTextScale && !hasBrightness && !hasBlur) {
        return sendError(socket, 400, QStringLiteral("missing_appearance_parameters"));
    }

    std::optional<QString> mode;
    if (hasTheme || hasMode) {
        if (hasTheme && !body.value(QStringLiteral("theme")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_theme"));
        if (hasMode && !body.value(QStringLiteral("mode")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_theme"));

        const QString themeStr = hasTheme ? body.value(QStringLiteral("theme")).toString().trimmed() : QString{};
        const QString modeStr = hasMode ? body.value(QStringLiteral("mode")).toString().trimmed() : QString{};
        if (hasTheme && hasMode && themeStr != modeStr)
            return sendError(socket, 400, QStringLiteral("conflicting_theme"));

        const QString chosen = hasTheme ? themeStr : modeStr;
        if (!validThemeId(chosen))
            return sendError(socket, 400, QStringLiteral("invalid_theme"));
        mode = chosen;
    }

    std::optional<QString> accent;
    if (hasAccent) {
        if (!body.value(QStringLiteral("accent")).isString())
            return sendError(socket, 400, QStringLiteral("invalid_accent"));
        const QString accentStr = body.value(QStringLiteral("accent")).toString().trimmed();
        if (!validAccent(accentStr))
            return sendError(socket, 400, QStringLiteral("invalid_accent"));
        accent = accentStr.toLower();
    }

    const auto validateRange = [&](const QString& key, double minVal, double maxVal) -> std::optional<double> {
        const QJsonValue val = body.value(key);
        if (!val.isDouble())
            return std::nullopt;
        const double d = val.toDouble();
        if (!std::isfinite(d) || d < minVal || d > maxVal)
            return std::nullopt;
        return d;
    };

    std::optional<double> uiScale;
    if (hasUiScale) {
        uiScale = validateRange(QStringLiteral("uiScale"), 0.8, 1.5);
        if (!uiScale)
            return sendError(socket, 400, QStringLiteral("invalid_ui_scale"));
    }

    std::optional<double> chatTextScale;
    if (hasChatTextScale) {
        chatTextScale = validateRange(QStringLiteral("chatTextScale"), 0.8, 1.5);
        if (!chatTextScale)
            return sendError(socket, 400, QStringLiteral("invalid_chat_text_scale"));
    }

    std::optional<double> brightness;
    if (hasBrightness) {
        brightness = validateRange(QStringLiteral("brightness"), 0.3, 1.0);
        if (!brightness)
            return sendError(socket, 400, QStringLiteral("invalid_brightness"));
    }

    std::optional<double> blur;
    if (hasBlur) {
        blur = validateRange(QStringLiteral("blur"), 0.0, 1.0);
        if (!blur)
            return sendError(socket, 400, QStringLiteral("invalid_blur"));
    }

    if (hasReducedMotion && !body.value(QStringLiteral("reducedMotion")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_reduced_motion"));
    if (hasCompactLayout && !body.value(QStringLiteral("compactLayout")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_compact_layout"));
    if (hasSimpleAppearance && !body.value(QStringLiteral("simpleAppearance")).isBool())
        return sendError(socket, 400, QStringLiteral("invalid_simple_appearance"));

    AppearanceSettings* appearance = m_application->appearance();
    QVariantMap values = appearance->values();
    if (mode)
        values.insert(QStringLiteral("mode"), *mode);
    if (accent)
        values.insert(QStringLiteral("accent"), *accent);
    if (hasReducedMotion)
        values.insert(QStringLiteral("reducedMotion"), body.value(QStringLiteral("reducedMotion")).toBool());
    if (hasCompactLayout)
        values.insert(QStringLiteral("compactLayout"), body.value(QStringLiteral("compactLayout")).toBool());
    if (hasSimpleAppearance)
        values.insert(QStringLiteral("simpleAppearance"), body.value(QStringLiteral("simpleAppearance")).toBool());
    if (chatTextScale)
        values.insert(QStringLiteral("chatTextScale"), *chatTextScale);
    if (brightness)
        values.insert(QStringLiteral("brightness"), *brightness);
    if (blur)
        values.insert(QStringLiteral("blur"), *blur);

    appearance->apply(values);
    if (uiScale)
        m_application->setUiScale(*uiScale);

    const QVariantMap updated = appearance->values();
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), true);
    payload.insert(QStringLiteral("mode"), updated.value(QStringLiteral("mode")).toString());
    payload.insert(QStringLiteral("palette"), appearance->palette());
    payload.insert(QStringLiteral("paletteBase"), appearance->paletteBase());
    payload.insert(QStringLiteral("accent"), updated.value(QStringLiteral("accent")).toString());
    payload.insert(QStringLiteral("uiScale"), m_application->uiScale());
    payload.insert(QStringLiteral("reducedMotion"), updated.value(QStringLiteral("reducedMotion")).toBool());
    payload.insert(QStringLiteral("compactLayout"), updated.value(QStringLiteral("compactLayout")).toBool());
    payload.insert(QStringLiteral("simpleAppearance"), updated.value(QStringLiteral("simpleAppearance")).toBool());
    payload.insert(QStringLiteral("chatTextScale"), updated.value(QStringLiteral("chatTextScale")).toDouble());
    sendJson(socket, 200, payload);
}

void TestControlServer::sendJson(QTcpSocket* socket, int statusCode, const QJsonObject& payload) {
    const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    sendResponse(socket, statusCode, QByteArrayLiteral("application/json; charset=utf-8"), bytes);
}

void TestControlServer::sendError(QTcpSocket* socket, int statusCode, const QString& code, const QString& detail) {
    QJsonObject payload;
    payload.insert(QStringLiteral("ok"), false);
    payload.insert(QStringLiteral("error"), code);
    if (!detail.isEmpty())
        payload.insert(QStringLiteral("detail"), detail);
    sendJson(socket, statusCode, payload);
}

void TestControlServer::sendResponse(QTcpSocket* socket,
                                     int statusCode,
                                     const QByteArray& contentType,
                                     const QByteArray& body) {
    if (!socket)
        return;

    QByteArray response;
    response.reserve(160 + body.size());
    response.append("HTTP/1.1 ");
    response.append(QByteArray::number(statusCode));
    response.append(' ');
    response.append(reasonPhrase(statusCode));
    response.append("\r\nContent-Type: ");
    response.append(contentType);
    response.append("\r\nContent-Length: ");
    response.append(QByteArray::number(body.size()));
    response.append("\r\nConnection: close\r\n\r\n");
    response.append(body);

    socket->write(response);
    socket->flush();
    socket->disconnectFromHost();
}
