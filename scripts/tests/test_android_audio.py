"""Run the Android routing adapter against a deterministic platform double."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

SOURCES = {
    "android/content/Context.java": """
package android.content;
public class Context {
  public final android.media.AudioManager audio = new android.media.AudioManager();
  public <T> T getSystemService(Class<T> type) { return type.cast(audio); }
}
""",
    "android/os/Build.java": """
package android.os;
public class Build { public static class VERSION { public static int SDK_INT = 36; } }
""",
    "android/util/Log.java": """
package android.util;
public class Log { public static int w(String tag, String text, Throwable error) { return 0; } }
""",
    "android/media/AudioDeviceInfo.java": """
package android.media;
public class AudioDeviceInfo {
  public static final int TYPE_BUILTIN_EARPIECE=1, TYPE_BUILTIN_SPEAKER=2, TYPE_BUILTIN_MIC=15,
    TYPE_WIRED_HEADSET=3, TYPE_WIRED_HEADPHONES=4, TYPE_USB_HEADSET=22, TYPE_BLUETOOTH_SCO=7;
  public final int type; public final String address;
  public AudioDeviceInfo(int type, String address) { this.type=type; this.address=address; }
  public int getType() { return type; }
  public String getAddress() { return address; }
  public CharSequence getProductName() { return "USB headset"; }
}
""",
    "android/media/AudioManager.java": """
package android.media;
import java.util.List;
public class AudioManager {
  public static final int GET_DEVICES_INPUTS=1, GET_DEVICES_OUTPUTS=2;
  public AudioDeviceInfo[] inputs={}, outputs={};
  public AudioDeviceInfo selected;
  public boolean accept=true, sco, speaker;
  public List<AudioDeviceInfo> getAvailableCommunicationDevices() { return List.of(outputs); }
  public AudioDeviceInfo[] getDevices(int flags) { return flags==1 ? inputs : outputs; }
  public boolean setCommunicationDevice(AudioDeviceInfo device) {
    if (!accept) return false;
    selected=device; return true;
  }
  public void clearCommunicationDevice() { selected=null; }
  public void startBluetoothSco() { sco=true; }
  public void stopBluetoothSco() { sco=false; }
  public void setBluetoothScoOn(boolean value) { sco=value; }
  public void setSpeakerphoneOn(boolean value) { speaker=value; }
}
""",
    "org/webrtc/audio/WebRtcAudioRecord.java": """
package org.webrtc.audio;
class WebRtcAudioRecord {
  android.media.AudioDeviceInfo selected;
  void setPreferredDevice(android.media.AudioDeviceInfo device) { selected=device; }
}
""",
    "org/webrtc/audio/RoutingTest.java": """
package org.webrtc.audio;
import android.content.Context;
import android.media.AudioDeviceInfo;
import android.os.Build;
public class RoutingTest {
  public static void main(String[] args) throws Exception {
    Context c = new Context();
    AudioDeviceInfo mic = new AudioDeviceInfo(15, "bottom");
    AudioDeviceInfo speaker = new AudioDeviceInfo(2, "");
    AudioDeviceInfo headset = new AudioDeviceInfo(7, "headset");
    c.audio.inputs = new AudioDeviceInfo[]{mic};
    c.audio.outputs = new AudioDeviceInfo[]{speaker, headset};
    String[] inputs = DriscordAudioRouting.list(c, true);
    assert inputs.length == 4 && inputs[0].equals("default") && inputs[2].equals("android:15:bottom");
    assert DriscordAudioRouting.list(c, false).length == 6;
    WebRtcAudioRecord first = new WebRtcAudioRecord();
    DriscordAudioRouting.registerRecord(first);
    assert DriscordAudioRouting.select(c, true, "android:15:bottom") && first.selected == mic;
    WebRtcAudioRecord second = new WebRtcAudioRecord();
    DriscordAudioRouting.registerRecord(second);
    assert second.selected == mic;
    assert !DriscordAudioRouting.select(c, true, "android:15:missing");
    assert first.selected == mic;
    assert DriscordAudioRouting.select(c, true, "default");
    assert first.selected == null && second.selected == null;
    assert DriscordAudioRouting.select(c, false, "android:7:headset") && c.audio.selected == headset;
    c.audio.accept = false;
    assert !DriscordAudioRouting.select(c, false, "android:2:") && c.audio.selected == headset;
    c.audio.accept = true;
    DriscordAudioRouting.release(c);
    assert c.audio.selected == null;
    DriscordAudioRouting.resume(c);
    assert c.audio.selected == headset;
    c.audio.outputs = new AudioDeviceInfo[]{speaker};
    assert !DriscordAudioRouting.select(c, false, "android:7:headset");
    assert DriscordAudioRouting.select(c, false, "default") && c.audio.selected == null;
    Build.VERSION.SDK_INT = 28;
    c.audio.outputs = new AudioDeviceInfo[]{speaker, headset};
    assert DriscordAudioRouting.select(c, false, "android:7:headset") && c.audio.sco;
    assert DriscordAudioRouting.select(c, false, "android:2:") && !c.audio.sco && c.audio.speaker;
    DriscordAudioRouting.release(c);
    assert !c.audio.speaker && !c.audio.sco;
  }
}
""",
}


class AndroidAudioTest(unittest.TestCase):
    def test_routes_inputs_outputs_disconnects_and_legacy_android(self):
        java_home = os.environ.get("JAVA_HOME", "")
        javac = shutil.which("javac") or str(Path(java_home) / "bin/javac")
        java = shutil.which("java") or str(Path(java_home) / "bin/java")
        if not Path(javac).is_file() or not Path(java).is_file():
            self.skipTest("JDK required for Android routing regression")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name, content in SOURCES.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content)
            source = ROOT / "client/packaging/android/src/org/webrtc/audio/DriscordAudioRouting.java"
            subprocess.run([javac, "-d", tmp, str(source), *map(str, root.rglob("*.java"))], check=True)
            subprocess.run([java, "-ea", "-cp", tmp, "org.webrtc.audio.RoutingTest"], check=True)


if __name__ == "__main__":
    unittest.main()
