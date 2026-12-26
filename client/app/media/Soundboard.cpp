#include "media/Soundboard.h"
#include "api/ApiClient.h"
#include "app/Notices.h"
#include "calls/Call.h"
#include "calls/CallBackend.h"
#include "data/Directory.h"
#include "soundboard.hpp"
#include <QAudioBuffer>
#include <QAudioDecoder>
#include <QAudioFormat>
#include <QCoreApplication>
#include <QFileInfo>
#include <QSettings>
#include <QThreadPool>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#ifdef Q_OS_WASM
#include <QHash>
#include <emscripten.h>
#include <functional>

namespace {
    enum class BrowserSoundResult : int
    {
        Cancelled,
        Decoded,
        InvalidFile,
        TooLong,
        DecodeFailed,
    };
    using BrowserSoundCompletion = std::function<void(BrowserSoundResult, const char*, int)>;
    QHash<unsigned, BrowserSoundCompletion> browserSoundUploads;
    unsigned nextBrowserSoundUpload = 0;

    // clang-format off
    EM_JS(void, openBrowserSoundUpload,
          (unsigned request, int maxBytes, int rate, int maxSamples, int timeout), {
        const input = document.createElement('input');
        input.type = 'file';
        input.accept = 'audio/*,.wav,.mp3,.ogg,.flac,.m4a,.aac';
        input.hidden = true;

        const uploads = Module.driscordSoundboardUploads || (Module.driscordSoundboardUploads = new Map());
        const events = new AbortController();
        let cleanupProbe = () => {};
        let timer = 0;
        const cleanup = () => {
            clearTimeout(timer);
            events.abort();
            input.remove();
            cleanupProbe();
        };
        uploads.set(request, cleanup);
        const finish = (status, pcm = null) => {
            if (!uploads.delete(request)) return;
            cleanup();
            let bytes = 0;
            try {
                if (pcm) {
                    bytes = _malloc(pcm.byteLength);
                    if (bytes) HEAPU8.set(new Uint8Array(pcm), bytes);
                    else status = 4;
                }
                _driscord_web_soundboard_upload_result(request, status, bytes, bytes ? pcm.byteLength : 0);
            } finally {
                if (bytes) _free(bytes);
            }
        };
        const options = { once: true, signal: events.signal };
        input.addEventListener('cancel', () => finish(0), options);
        input.addEventListener('change', async () => {
            const file = input.files[0];
            input.remove();
            if (!file) return finish(0);
            if (!file.size || file.size > maxBytes) return finish(2);
            timer = setTimeout(() => finish(4), timeout);
            try {
                // Check the duration before decoding the whole compressed clip.
                const probe = new Audio();
                const url = URL.createObjectURL(file);
                const duration = await new Promise((resolve, reject) => {
                    cleanupProbe = () => {
                        probe.onloadedmetadata = null;
                        probe.onerror = null;
                        probe.removeAttribute('src');
                        probe.load();
                        URL.revokeObjectURL(url);
                        reject();
                    };
                    probe.onloadedmetadata = () => resolve(probe.duration);
                    probe.onerror = reject;
                    probe.preload = 'metadata';
                    probe.src = url;
                });
                cleanupProbe();
                cleanupProbe = () => {};
                if (!uploads.has(request)) return;
                if (!Number.isFinite(duration) || duration <= 0) return finish(4);
                if (duration > maxSamples / rate) return finish(3);

                const encoded = await file.arrayBuffer();
                if (!uploads.has(request)) return;
                const decoder = new OfflineAudioContext(1, maxSamples, rate);
                const decoded = await decoder.decodeAudioData(encoded);
                if (!uploads.has(request)) return;
                if (decoded.length > maxSamples) return finish(3);
                if (!decoded.length) return finish(4);

                const source = decoder.createBufferSource();
                source.buffer = decoded;
                source.connect(decoder.destination);
                source.start();
                const mono = await decoder.startRendering();
                if (!uploads.has(request)) return;
                const samples = mono.getChannelData(0);
                const pcm = new DataView(new ArrayBuffer(decoded.length * 2));
                for (let i = 0; i < decoded.length; ++i) {
                    const value = Math.max(-1, Math.min(1, samples[i]));
                    const scale = value < 0 ? 32768 : 32767;
                    pcm.setInt16(i * 2, Math.round(value * scale), true);
                }
                finish(1, pcm.buffer);
            } catch {
                finish(4);
            }
        }, options);
        document.body.append(input);
        try {
            if (typeof input.showPicker === 'function')
                input.showPicker();
            else if (navigator.userActivation?.isActive !== false)
                input.click();
            else
                finish(4);
        } catch { finish(4); }
    });

    EM_JS(void, cancelBrowserSoundUpload, (unsigned request), {
        const uploads = Module.driscordSoundboardUploads;
        const cleanup = uploads?.get(request);
        if (cleanup && uploads.delete(request)) cleanup();
    });
    EM_JS_DEPS(browser_soundboard_runtime, "malloc,free");
    // clang-format on
} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void
driscord_web_soundboard_upload_result(unsigned request, int status, const char* data, int bytes) {
    const auto completion = browserSoundUploads.take(request);
    if (completion)
        completion(static_cast<BrowserSoundResult>(status), data, bytes);
}
#endif

Soundboard::Soundboard(ApiClient* api, CallBackend* calls, Directory* directory, handlers::UserId self, QObject* parent)
    : QObject(parent)
    , m_calls(calls)
    , m_directory(directory)
    , m_self(self)
    , m_service(handlers::RestApi(*api),
                {
                    .changed =
                        [this] {
                            if (m_ended)
                                return;
                            emit soundsChanged();
                            if (m_ended)
                                return;
                            emit busyChanged();
                            if (m_ended)
                                return;
                            emit changed();
                        },
                    .failed =
                        [this](const driscord::api::Failure& failure) {
                            fail(Notices::errorText(failure, tr("Could not update the soundboard")));
                        },
                    .play = [this](const auto& pcm, auto sender) { playPCM(pcm, sender); },
                    .stop = [this] { stopPlayback(); },
                }) {
    const double saved = QSettings().value(QStringLiteral("audio/soundboardVolume"), 1.0).toDouble();
    m_volume = std::isfinite(saved) ? std::clamp(saved, 0.0, 1.0) : 1;
    QSettings preferences;
    preferences.beginGroup(QStringLiteral("audio/soundboard/mutedUsers"));
    for (const auto& key : preferences.childKeys()) {
        bool valid = false;
        const auto user = key.toLongLong(&valid);
        if (valid && user > 0 && preferences.value(key).toBool())
            m_service.set_user_muted(handlers::UserId{user}, true);
    }
    m_decodeTimeout.setSingleShot(true);
    m_decodeTimeout.setInterval(10000);
    connect(&m_decodeTimeout, &QTimer::timeout, this, [this] {
        if (m_ended)
            return;
        fail(tr("Could not decode this audio file."));
        stopDecoder();
    });
    m_volumeSaveTimer.setSingleShot(true);
    m_volumeSaveTimer.setInterval(250);
    connect(&m_volumeSaveTimer, &QTimer::timeout, this, &Soundboard::flushVolumeSave);
    connect(directory, &Directory::rolesChanged, this, &Soundboard::changed);
    connect(directory, &Directory::serversChanged, this, &Soundboard::changed);
}

Soundboard::~Soundboard() { end(); }

void Soundboard::setCall(Call* call) {
    if (m_ended || m_call == call)
        return;
    disconnect(m_callState);
    disconnect(m_permissions);
    disconnect(m_peerSound);
    m_call.clear();
    m_service.leave();
    stopDecoder();
    if (m_ended)
        return;
    m_call = call;
    if (call) {
        m_callState = connect(call, &Call::stateChanged, this, &Soundboard::followCall);
        m_permissions = connect(call, &Call::permissionsChanged, this, &Soundboard::changed);
        m_peerSound = connect(call, &Call::peerSoundChanged, this, [this](const QString& key) {
            if (!m_ended && m_call && key == m_sender && m_call->peerMuted(key))
                m_service.stop();
        });
    }
    followCall();
}

void Soundboard::followCall() {
    if (m_ended)
        return;
    if (m_call && m_call->connected() && !m_call->privateCall())
        m_service.set_call(m_call->serverId(), m_call->channelId());
    else {
        m_service.leave();
        stopDecoder();
    }
    if (!m_ended)
        emit changed();
}

void Soundboard::end() {
    if (m_ended)
        return;
    m_ended = true;
    flushVolumeSave();
    ++m_playSerial;
    ++m_uploadSerial;
    m_encodingUpload = false;
    disconnect(m_callState);
    disconnect(m_permissions);
    disconnect(m_peerSound);
    m_call.clear();
    m_service.leave();
    stopDecoder();
}
void Soundboard::receive(const handlers::SoundboardPlayedFrame& frame) {
    if (!m_ended)
        m_service.receive(frame);
}
bool Soundboard::busy() const {
#ifdef Q_OS_WASM
    if (m_browserUpload)
        return true;
#endif
    return m_decoder || m_encodingUpload || m_service.busy();
}
bool Soundboard::canPlay() const {
    return m_call && m_call->connected() && !m_call->privateCall() && m_call->canSpeak();
}
bool Soundboard::canManage() const {
    if (!m_call || !m_call->connected() || m_call->privateCall())
        return false;
    const auto& core = m_directory->core();
    return driscord::directory::Rights(m_self, core.document(m_call->serverId()), core.server(m_call->serverId()))
        .has_permission(handlers::Permission::ManageServer);
}
QString Soundboard::error() const { return m_error; }
double Soundboard::volume() const { return m_volume; }
void Soundboard::setVolume(double volume) {
    if (m_ended || !std::isfinite(volume))
        return;
    volume = std::clamp(volume, 0.0, 1.0);
    if (volume == m_volume)
        return;
    m_volume = volume;
    m_volumeDirty = true;
    m_volumeSaveTimer.start();
    if (m_calls)
        m_calls->setSoundboardVolume(static_cast<float>(volume));
    if (volume == 0)
        m_service.stop();
    if (!m_ended)
        emit volumeChanged();
}

void Soundboard::flushVolumeSave() {
    m_volumeSaveTimer.stop();
    if (!std::exchange(m_volumeDirty, false))
        return;
    QSettings().setValue(QStringLiteral("audio/soundboardVolume"), m_volume);
}

QVariantList Soundboard::sounds() const {
    QVariantList result;
    for (const auto& sound : m_service.sounds())
        result.push_back(QVariantMap{
            {QStringLiteral("id"), static_cast<int>(sound.id)},
            {QStringLiteral("name"), QString::fromStdString(sound.name)},
            {QStringLiteral("duration"), sound.samples / static_cast<double>(driscord::soundboard::kSampleRate)},
        });
    return result;
}

void Soundboard::clearError() {
    if (m_error.isEmpty())
        return;
    m_error.clear();
    if (!m_ended)
        emit errorChanged();
}

void Soundboard::fail(const QString& error) {
    if (m_ended)
        return;
    const bool updated = m_error != error;
    m_error = error;
    if (updated)
        emit errorChanged();
    if (!m_ended)
        emit changed();
}
void Soundboard::refresh() {
    if (m_ended)
        return;
#ifdef Q_OS_WASM
    if (m_browserUpload)
        return;
#endif
    clearError();
    m_service.refresh();
}
void Soundboard::play(int id) {
    if (m_ended)
        return;
    clearError();
    if (canPlay())
        m_service.play(id);
}
void Soundboard::preview(int id) {
    if (m_ended)
        return;
    clearError();
    m_service.preview(id);
}
void Soundboard::remove(int id) {
    if (m_ended)
        return;
    clearError();
    if (canManage())
        m_service.remove(id);
}
void Soundboard::stop() { m_service.stop(); }

bool Soundboard::userMuted(int userId) const { return m_service.user_muted(handlers::UserId{userId}); }

void Soundboard::setUserMuted(int userId, bool muted) {
    if (userId <= 0 || userMuted(userId) == muted)
        return;
    m_service.set_user_muted(handlers::UserId{userId}, muted);
    if (muted && m_sender == QStringLiteral("u:%1").arg(userId))
        stopPlayback();
    QSettings preferences;
    const auto key = QStringLiteral("audio/soundboard/mutedUsers/%1").arg(userId);
    if (muted)
        preferences.setValue(key, true);
    else
        preferences.remove(key);
    emit userMutesChanged();
}

void Soundboard::playPCM(const std::string& encoded, handlers::UserId sender) {
    if (m_ended || !m_calls || !m_call || !m_call->connected() || m_call->privateCall() || m_volume <= 0)
        return;
    if (m_service.user_muted(sender))
        return;
    const auto key = sender.value ? QStringLiteral("u:%1").arg(sender.value) : QString{};
    if (!key.isEmpty() && m_call->peerMuted(key))
        return;

    const auto serial = ++m_playSerial;
    const int durationMs = sender.value > 0 ? driscord::soundboard::popup_duration_ms(encoded) : 0;
    const QPointer<Soundboard> self(this);
    const QPointer<Call> call(m_call);
    QThreadPool::globalInstance()->start([self, call, serial, sender, key, durationMs, encoded] {
        std::optional<std::vector<int16_t>> samples;
        const auto decoded = QByteArray::fromBase64Encoding(
            QByteArray::fromRawData(encoded.data(), static_cast<qsizetype>(encoded.size())),
            QByteArray::AbortOnBase64DecodingErrors);
        if (decoded && !decoded.decoded.isEmpty() && decoded.decoded.size() % 2 == 0 &&
            decoded.decoded.size() <= static_cast<qsizetype>(driscord::soundboard::kMaxSamples * 2)) {
            std::vector<int16_t> pcm(static_cast<size_t>(decoded.decoded.size() / 2));
            for (size_t i = 0; i < pcm.size(); ++i)
                pcm[i] = qFromLittleEndian<int16_t>(decoded.decoded.constData() + i * 2);
            samples = std::move(pcm);
        }

        if (auto* app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, call, serial, sender, key, durationMs, samples = std::move(samples)]() mutable {
                    if (!self || self->m_ended || self->m_playSerial != serial || !self->m_calls || !self->m_call ||
                        self->m_call != call || !self->m_call->connected() || self->m_call->privateCall() ||
                        self->m_volume <= 0 || self->m_service.user_muted(sender))
                        return;
                    if (!key.isEmpty() && self->m_call->peerMuted(key))
                        return;
                    if (!samples) {
                        self->fail(tr("Invalid sound data."));
                        return;
                    }
                    self->m_sender = key;
                    self->m_calls->playSoundboard(std::move(*samples), static_cast<float>(self->m_volume));
                    if (sender.value > 0)
                        emit self->playbackStarted(static_cast<int>(sender.value), durationMs);
                },
                Qt::QueuedConnection);
        }
    });
}

void Soundboard::stopPlayback() {
    ++m_playSerial;
    m_sender.clear();
    if (m_calls)
        m_calls->stopSoundboard();
}

void Soundboard::releaseDecoder() {
#ifdef Q_OS_WASM
    if (const auto request = std::exchange(m_browserUpload, 0U)) {
        browserSoundUploads.remove(request);
        cancelBrowserSoundUpload(request);
    }
#endif
    m_decodeTimeout.stop();
    if (auto decoder = std::exchange(m_decoder, nullptr)) {
        disconnect(decoder, nullptr, this, nullptr);
        decoder->stop();
        decoder->deleteLater();
    }
    m_pcm.clear();
}

void Soundboard::stopDecoder() {
    ++m_uploadSerial;
    m_encodingUpload = false;
    releaseDecoder();
    if (!m_ended) {
        emit busyChanged();
        if (!m_ended)
            emit changed();
    }
}

void Soundboard::uploadFromBrowser(const QString& name) {
#ifdef Q_OS_WASM
    if (m_ended || !canManage() || busy())
        return;
    const auto title = name.trimmed();
    if (title.isEmpty() || title.size() > 32) {
        fail(tr("Choose an audio file up to 10 MiB and a name up to 32 characters."));
        return;
    }

    clearError();
    do {
        ++nextBrowserSoundUpload;
    } while (nextBrowserSoundUpload == 0 || browserSoundUploads.contains(nextBrowserSoundUpload));
    m_browserUpload = nextBrowserSoundUpload;
    const auto server = m_call->serverId();
    const auto channel = m_call->channelId();
    browserSoundUploads.insert(m_browserUpload,
                               [this, title, server, channel](BrowserSoundResult result, const char* data, int bytes) {
                                   m_browserUpload = 0;
                                   if (m_ended)
                                       return;
                                   if (result == BrowserSoundResult::Cancelled || !canManage() ||
                                       m_call->serverId() != server || m_call->channelId() != channel) {
                                       emit busyChanged();
                                       if (!m_ended)
                                           emit changed();
                                       return;
                                   }
                                   if (result == BrowserSoundResult::InvalidFile) {
                                       emit busyChanged();
                                       fail(tr("Choose an audio file up to 10 MiB and a name up to 32 characters."));
                                       return;
                                   }
                                   if (result == BrowserSoundResult::TooLong) {
                                       emit busyChanged();
                                       fail(tr("Sounds must be no longer than 20 seconds."));
                                       return;
                                   }
                                   if (result != BrowserSoundResult::Decoded || !data || bytes <= 0 || bytes % 2 != 0 ||
                                       bytes > static_cast<int>(driscord::soundboard::kMaxSamples * 2)) {
                                       emit busyChanged();
                                       fail(tr("Could not decode this audio file."));
                                       return;
                                   }
                                   const QByteArray pcm(data, bytes);
                                   m_service.upload(title.toStdString(), pcm.toBase64().toStdString());
                               });
    openBrowserSoundUpload(m_browserUpload,
                           static_cast<int>(driscord::soundboard::kMaxFileBytes),
                           driscord::soundboard::kSampleRate,
                           static_cast<int>(driscord::soundboard::kMaxSamples),
                           m_decodeTimeout.interval());
    emit busyChanged();
    if (!m_ended)
        emit changed();
#else
    Q_UNUSED(name);
#endif
}

void Soundboard::upload(const QUrl& file, const QString& name) {
    if (m_ended || !canManage() || busy())
        return;
    const QFileInfo info(file.toLocalFile());
    if (!file.isLocalFile() || !info.isFile() || info.size() <= 0 ||
        info.size() > static_cast<qint64>(driscord::soundboard::kMaxFileBytes) || name.trimmed().isEmpty() ||
        name.trimmed().size() > 32) {
        fail(tr("Choose an audio file up to 10 MiB and a name up to 32 characters."));
        return;
    }
    clearError();
    auto* decoder = new QAudioDecoder(this);
    m_decoder = decoder;
    QAudioFormat format;
    format.setSampleRate(driscord::soundboard::kSampleRate);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    decoder->setAudioFormat(format);
    decoder->setSource(file);
    connect(decoder, &QAudioDecoder::bufferReady, this, [this, decoder, format] {
        if (m_decoder != decoder)
            return;
        const auto buffer = decoder->read();
        const auto actual = buffer.format();
        if (!buffer.isValid() || actual.sampleRate() != format.sampleRate() ||
            actual.channelCount() != format.channelCount() || actual.sampleFormat() != format.sampleFormat()) {
            fail(tr("Could not decode this audio file."));
            stopDecoder();
            return;
        }
        if (m_pcm.size() + buffer.byteCount() > static_cast<qsizetype>(driscord::soundboard::kMaxSamples * 2)) {
            fail(tr("Sounds must be no longer than 20 seconds."));
            stopDecoder();
            return;
        }
        m_pcm.append(buffer.constData<char>(), buffer.byteCount());
    });
    connect(decoder, &QAudioDecoder::finished, this, [this, decoder, name] {
        if (m_ended || m_decoder != decoder)
            return;
        QByteArray pcm = std::move(m_pcm);
        releaseDecoder();
        if (m_ended)
            return;
        if (pcm.isEmpty()) {
            emit busyChanged();
            fail(tr("Could not decode this audio file."));
            return;
        }
        if (!canManage() || !m_call) {
            emit busyChanged();
            if (!m_ended)
                emit changed();
            return;
        }

        m_encodingUpload = true;
        const auto serial = ++m_uploadSerial;
        const auto title = name.trimmed().toStdString();
        const auto server = m_call->serverId();
        const auto channel = m_call->channelId();
        const QPointer<Soundboard> self(this);
        QThreadPool::globalInstance()->start([self, serial, title, server, channel, pcm = std::move(pcm)] {
            std::string encoded = pcm.toBase64().toStdString();
            if (auto* app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(
                    app,
                    [self, serial, title, server, channel, encoded = std::move(encoded)]() mutable {
                        if (!self || self->m_ended || self->m_uploadSerial != serial)
                            return;
                        self->m_encodingUpload = false;
                        if (!self->canManage() || !self->m_call || self->m_call->serverId() != server ||
                            self->m_call->channelId() != channel) {
                            emit self->busyChanged();
                            if (!self->m_ended)
                                emit self->changed();
                            return;
                        }
                        self->m_service.upload(title, std::move(encoded));
                        if (!self->m_ended && !self->m_service.busy()) {
                            emit self->busyChanged();
                            if (!self->m_ended)
                                emit self->changed();
                        }
                    },
                    Qt::QueuedConnection);
            }
        });
    });
    connect(decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), this, [this, decoder](auto) {
        if (m_decoder != decoder)
            return;
        fail(tr("Could not decode this audio file."));
        stopDecoder();
    });
    m_decodeTimeout.start();
    decoder->start();
    emit busyChanged();
    if (!m_ended)
        emit changed();
}
