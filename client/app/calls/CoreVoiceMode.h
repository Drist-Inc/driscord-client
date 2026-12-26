#pragma once
#include "api/gen/schemas.hpp"
#include "calls/VoiceMode.h"
#include "media/types.hpp"
#include <QDebug>

namespace VoiceMode {

    Value fromCore(handlers::VoiceMode voice);

}
