package org.webrtc.audio;

import android.content.Context;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.os.Build;
import java.util.ArrayList;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.WeakHashMap;

/** Device selection for the same AudioRecord instances owned by WebRTC. */
public final class DriscordAudioRouting {
    private static final Set<Object> records = Collections.newSetFromMap(new WeakHashMap<>());
    private static Method preferInput;
    private static AudioDeviceInfo input;
    private static String output = "default";
    private DriscordAudioRouting() {}

    public static synchronized void registerRecord(Object record) throws ReflectiveOperationException {
        // Keep WebRTC's Java bytecode out of javac's classpath dependencies (its JDK is newer).
        preferInput = record.getClass().getDeclaredMethod("setPreferredDevice", AudioDeviceInfo.class);
        preferInput.setAccessible(true);
        preferInput.invoke(record, input);
        records.add(record);
    }

    private static List<AudioDeviceInfo> devices(AudioManager audio, boolean recording) {
        if (!recording && Build.VERSION.SDK_INT >= 31)
            return audio.getAvailableCommunicationDevices();
        List<AudioDeviceInfo> result = new ArrayList<>();
        for (AudioDeviceInfo device : audio.getDevices(recording ? AudioManager.GET_DEVICES_INPUTS
                                                               : AudioManager.GET_DEVICES_OUTPUTS)) {
            // Before API 31 only speaker/SCO overrides exist; default routes wired/USB audio.
            if (recording || device.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER
                    || device.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO)
                result.add(device);
        }
        return result;
    }

    private static String id(AudioDeviceInfo device) {
        // Android port IDs are transient; type + address survives a reconnect.
        return "android:" + device.getType() + ":" + device.getAddress();
    }

    private static String name(AudioDeviceInfo device) {
        switch (device.getType()) {
            case AudioDeviceInfo.TYPE_BUILTIN_EARPIECE: return "Phone earpiece";
            case AudioDeviceInfo.TYPE_BUILTIN_SPEAKER: return "Speaker";
            case AudioDeviceInfo.TYPE_BUILTIN_MIC: return "Built-in microphone";
            default: return device.getProductName().toString();
        }
    }

    public static String[] list(Context context, boolean recording) {
        List<String> result = new ArrayList<>();
        result.add("default");
        result.add("System default");
        try {
            for (AudioDeviceInfo device : devices(context.getSystemService(AudioManager.class), recording)) {
                if (result.contains(id(device))) continue;
                result.add(id(device));
                result.add(name(device));
            }
        } catch (RuntimeException error) {
            android.util.Log.w("DriscordAudio", "Could not list audio devices", error);
        }
        return result.toArray(new String[0]);
    }

    @SuppressWarnings("deprecation")
    public static synchronized boolean select(Context context, boolean recording, String requested) {
        try {
            AudioManager audio = context.getSystemService(AudioManager.class);
            AudioDeviceInfo selected = null;
            if (!"default".equals(requested)) {
                for (AudioDeviceInfo device : devices(audio, recording)) {
                    if (id(device).equals(requested)) { selected = device; break; }
                }
                if (selected == null) return false;
            }
            if (recording) {
                for (Object record : records) preferInput.invoke(record, selected);
                input = selected;
                return true;
            }
            if (Build.VERSION.SDK_INT >= 31) {
                if (selected == null) audio.clearCommunicationDevice();
                else if (!audio.setCommunicationDevice(selected)) return false;
            } else {
                boolean bluetooth = selected != null && selected.getType() == AudioDeviceInfo.TYPE_BLUETOOTH_SCO;
                if (bluetooth) audio.startBluetoothSco();
                else audio.stopBluetoothSco();
                audio.setBluetoothScoOn(bluetooth);
                audio.setSpeakerphoneOn(selected != null && selected.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER);
            }
            output = requested;
            return true;
        } catch (ReflectiveOperationException | RuntimeException error) {
            android.util.Log.w("DriscordAudio", "Could not switch audio device", error);
            return false;
        }
    }

    public static synchronized void resume(Context context) { select(context, false, output); }

    @SuppressWarnings("deprecation")
    public static synchronized void release(Context context) {
        AudioManager audio = context.getSystemService(AudioManager.class);
        if (Build.VERSION.SDK_INT >= 31) audio.clearCommunicationDevice();
        else {
            audio.stopBluetoothSco();
            audio.setBluetoothScoOn(false);
            audio.setSpeakerphoneOn(false);
        }
    }
}
