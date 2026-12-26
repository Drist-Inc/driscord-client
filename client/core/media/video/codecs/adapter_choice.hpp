#pragma once

#include <hwvideo/adapter_choice.hpp>

namespace driscord::media::detail {

    using ::hwvideo::AdapterCandidate;
    using ::hwvideo::AdapterChoice;
    using ::hwvideo::choose_adapter;
    using ::hwvideo::HardwareBackend;
    using ::hwvideo::kNvidiaVendor;

} // namespace driscord::media::detail
