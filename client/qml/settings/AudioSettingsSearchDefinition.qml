pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Audio audio
    required property App.Activities activities
    property bool inCall: false
    readonly property alias inputDevice: inputDeviceEntry
    readonly property alias outputDevice: outputDeviceEntry
    readonly property alias inputVolume: inputVolumeEntry
    readonly property alias masterVolume: masterVolumeEntry
    readonly property alias notificationVolume: notificationVolumeEntry
    readonly property alias micTest: micTestEntry
    readonly property alias noise: noiseEntry
    readonly property alias rnnoise: rnnoiseEntry
    readonly property alias sensitivity: sensitivityEntry
    readonly property alias echo: echoEntry
    readonly property alias agc: agcEntry
    readonly property alias autoListen: autoListenEntry
    sectionId: "audio"
    translationContext: "AudioSettingsPage"
    titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Voice Settings")

    App.SettingsSearchEntry {
        id: inputDeviceEntry
        key: "user.audio.input-device"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Input device")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "microphone mic input device")
    }

    App.SettingsSearchEntry {
        id: outputDeviceEntry
        key: "user.audio.output-device"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Speaker")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "speaker headphones output device")
    }

    App.SettingsSearchEntry {
        id: inputVolumeEntry
        key: "user.audio.mic-volume"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Microphone volume")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "microphone mic loudness volume gain")
    }

    App.SettingsSearchEntry {
        id: masterVolumeEntry
        key: "user.audio.master-volume"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Speaker volume")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "speaker master headphones volume loudness")
    }

    App.SettingsSearchEntry {
        id: notificationVolumeEntry
        key: "user.audio.notification-volume"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Notification volume")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "notification sound volume")
    }

    App.SettingsSearchEntry {
        id: micTestEntry
        key: "user.audio.mic-test"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Mic Test")
        hintSource: definition.audio.microphoneTest === App.MicrophoneTest.Failed ? QT_TRANSLATE_NOOP("AudioSettingsPage", "Could not open your microphone or speaker") : QT_TRANSLATE_NOOP("AudioSettingsPage", "Hear yourself with a short delay. Voice chat is muted while you test.")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "microphone test listen")
        availability: definition.audio.microphoneTest !== App.MicrophoneTest.Starting ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("AudioSettingsPage", QT_TRANSLATE_NOOP("AudioSettingsPage", "Starting microphone test…"))
    }

    App.SettingsSearchEntry {
        id: noiseEntry
        key: "user.audio.noise-suppression"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Noise suppression")
        hintSource: definition.audio.noiseSuppression === "rnnoise" ? QT_TRANSLATE_NOOP("AudioSettingsPage", "A neural network removes background noise, keyboard and fans included") : definition.audio.noiseSuppression === "webrtc" ? QT_TRANSLATE_NOOP("AudioSettingsPage", "Filters steady background noise out of your voice") : QT_TRANSLATE_NOOP("AudioSettingsPage", "Your microphone is sent as it is")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "noise suppression RNNoise background")
    }

    App.SettingsSearchEntry {
        id: rnnoiseEntry
        key: "user.audio.rnnoise-threshold"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "RNNoise speech threshold")
        hintSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Lower values let more sounds through, including laughter")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "RNNoise speech threshold sensitivity")
        included: definition.audio.noiseSuppression === "rnnoise"
    }

    App.SettingsSearchEntry {
        id: sensitivityEntry
        key: "user.audio.input-sensitivity"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Input sensitivity")
        hintSource: !definition.inCall && definition.audio.microphoneTest !== App.MicrophoneTest.On ? QT_TRANSLATE_NOOP("AudioSettingsPage", "Run the mic test or join a voice channel to see your level") : definition.audio.inputSensitivityAutomatic ? QT_TRANSLATE_NOOP("AudioSettingsPage", "With noise suppression on, speech opens the microphone by itself") : QT_TRANSLATE_NOOP("AudioSettingsPage", "Sound below the handle is not sent")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "microphone input sensitivity threshold")
    }

    App.SettingsSearchEntry {
        id: echoEntry
        key: "user.audio.echo-cancellation"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Echo cancellation")
        hintSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Keeps what your speakers play out of your microphone")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "echo cancellation speaker microphone")
    }

    App.SettingsSearchEntry {
        id: agcEntry
        key: "user.audio.auto-gain-control"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Automatic gain control")
        hintSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Evens out how loud you sound")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "AGC automatic gain control loudness")
    }

    App.SettingsSearchEntry {
        id: autoListenEntry
        key: "user.audio.activity-auto-listen"
        translationContext: "AudioSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Listen to activity audio automatically")
        hintSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "Listen when you join a voice chat or Space room. You can still open an activity or turn its speaker on manually.")
        aliasesSource: QT_TRANSLATE_NOOP("AudioSettingsPage", "activity audio auto listen")
        included: definition.activities.supported
    }
}
