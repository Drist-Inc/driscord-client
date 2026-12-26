#include "calls/CallBackend.h"
#include <utility>

driscord::call::CallId CallBackend::joinPrivate(handlers::User user) {
    // Server/channel metadata is unused by the room's media connection.
    return join({}, {}, std::move(user));
}

CallBackend::CallBackend(QObject* parent)
    : QObject(parent) {}

void CallBackend::setVideoPreview(uint64_t owner, std::optional<driscord::call::DetachedPreviewTarget> target) {
    if (owner == 0)
        setRoomStreamPreview(std::move(target));
}

void CallBackend::setVideoSurface(driscord::call::CallId, uint64_t, const QString&) {}

void CallBackend::submitActivityVideo(driscord::call::CallId,
                                      const QString&,
                                      const driscord::media::BgraVideoFrameView&) {}
void CallBackend::forgetActivityVideo(driscord::call::CallId, const QString&) {}
void CallBackend::playSoundboard(std::vector<int16_t>, float) {}
void CallBackend::setSoundboardVolume(float) {}
void CallBackend::stopSoundboard() {}
