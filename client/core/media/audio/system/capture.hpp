#pragma once

#include <sysaudio/capture.hpp>

using sysaudio::AudioCaptureScope;
using sysaudio::AudioCaptureTarget;
using sysaudio::SystemAudioCapture;
using sysaudio::SystemAudioFramer;

#if defined(__linux__) && !defined(__ANDROID__)
using sysaudio::probe_pulse_server;
using sysaudio::pulse_playout_on_default_sink;
using sysaudio::PulseServerState;
#endif
