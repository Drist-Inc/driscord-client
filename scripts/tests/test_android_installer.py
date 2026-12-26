"""Check APK handoff boundaries without starting a real Android installer."""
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
import java.io.File;
public class Context {
  public final android.content.pm.PackageManager packages = new android.content.pm.PackageManager();
  public Intent intent; public final File files;
  public Context(File files) { this.files=files; }
  public File getFilesDir() { return files; }
  public String getPackageName() { return "org.driscord.client"; }
  public android.content.pm.PackageManager getPackageManager() { return packages; }
  public void startActivity(Intent intent) { this.intent=intent; }
}
""",
    "android/content/Intent.java": """
package android.content;
import android.net.Uri;
public class Intent {
  public static final String ACTION_VIEW="view";
  public static final int FLAG_ACTIVITY_NEW_TASK=1, FLAG_GRANT_READ_URI_PERMISSION=2;
  public final String action; public int flags; public Uri uri; public String mime;
  public Intent(String action) { this.action=action; }
  public Intent(String action, Uri uri) { this(action); this.uri=uri; }
  public Intent addFlags(int flags) { this.flags |= flags; return this; }
  public Intent setDataAndType(Uri uri, String mime) { this.uri=uri; this.mime=mime; return this; }
}
""",
    "android/content/pm/PackageInfo.java": """
package android.content.pm;
public class PackageInfo { public String packageName="org.driscord.client"; }
""",
    "android/content/pm/PackageManager.java": """
package android.content.pm;
public class PackageManager {
  public boolean allowed; public PackageInfo info=new PackageInfo();
  public PackageInfo getPackageArchiveInfo(String path, int flags) { return info; }
  public boolean canRequestPackageInstalls() { return allowed; }
}
""",
    "android/net/Uri.java": """
package android.net;
public class Uri {
  public String text;
  public static Uri parse(String text) { Uri u=new Uri(); u.text=text; return u; }
}
""",
    "android/provider/Settings.java": """
package android.provider;
public class Settings { public static final String ACTION_MANAGE_UNKNOWN_APP_SOURCES="permission"; }
""",
    "android/util/Log.java": """
package android.util;
public class Log { public static int w(String tag, String text, Throwable error) { return 0; } }
""",
    "androidx/core/content/FileProvider.java": """
package androidx.core.content;
public class FileProvider {
  public static android.net.Uri getUriForFile(android.content.Context context, String authority, java.io.File file) {
    assert authority.equals("org.driscord.client.updates");
    return android.net.Uri.parse("content://"+authority+"/"+file.getName());
  }
}
""",
    "InstallerTest.java": """
import java.nio.file.*;
import android.content.*;
import org.driscord.client.ApkInstaller;
public class InstallerTest {
  public static void main(String[] args) throws Exception {
    Path root=Path.of(args[0]);
    Context c=new Context(root.toFile());
    Path apk=root.resolve("updates/download/client.apk");
    Files.createDirectories(apk.getParent()); Files.writeString(apk, "apk");
    assert !ApkInstaller.install(c, root.resolve("missing.apk").toString()).isEmpty() && c.intent==null;
    Path outside=root.resolve("other.apk"); Files.writeString(outside, "other");
    assert !ApkInstaller.install(c, outside.toString()).isEmpty() && c.intent==null;
    Path link=apk.getParent().resolve("link.apk"); Files.createSymbolicLink(link, outside);
    assert !ApkInstaller.install(c, link.toString()).isEmpty() && c.intent==null;
    c.packages.info.packageName="other.app";
    assert !ApkInstaller.install(c, apk.toString()).isEmpty() && c.intent==null;
    c.packages.info.packageName=c.getPackageName();
    assert !ApkInstaller.install(c, apk.toString()).isEmpty() && c.intent.action.equals("permission");
    c.packages.allowed=true;
    assert ApkInstaller.install(c, apk.toString()).isEmpty() && c.intent.action.equals("view");
    assert c.intent.uri.text.startsWith("content://");
    assert c.intent.mime.equals("application/vnd.android.package-archive");
    assert (c.intent.flags & Intent.FLAG_GRANT_READ_URI_PERMISSION)!=0;
  }
}
""",
}


class AndroidInstallerTest(unittest.TestCase):
    def test_only_private_driscord_apk_reaches_installer_after_permission(self):
        java_home = os.environ.get("JAVA_HOME", "")
        javac = shutil.which("javac") or str(Path(java_home) / "bin/javac")
        java = shutil.which("java") or str(Path(java_home) / "bin/java")
        if not Path(javac).is_file() or not Path(java).is_file():
            self.skipTest("JDK required for Android installer regression")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name, content in SOURCES.items():
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content)
            source = ROOT / "client/packaging/android/src/org/driscord/client/ApkInstaller.java"
            subprocess.run([javac, "-d", tmp, str(source), *map(str, root.rglob("*.java"))], check=True)
            subprocess.run([java, "-ea", "-cp", tmp, "InstallerTest", tmp], check=True)


if __name__ == "__main__":
    unittest.main()
