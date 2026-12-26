#include "calls/CoreVoiceMode.h"
#include "utils/log.hpp"

namespace VoiceMode {
    Value fromCore(handlers::VoiceMode voice) {
        switch (voice) {
            case handlers::VoiceMode::Active:
            case handlers::VoiceMode::Unknown:
                return Active;
            case handlers::VoiceMode::Muted:
                return Muted;
            case handlers::VoiceMode::Deafened:
                return Deafened;
        }
        LOG_ERROR() << "[voice] unknown voice" << static_cast<int>(voice);
        return Active;
    }
} // namespace VoiceMode
