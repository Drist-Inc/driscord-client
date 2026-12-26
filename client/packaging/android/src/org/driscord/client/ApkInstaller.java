package org.driscord.client;

import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.net.Uri;
import android.provider.Settings;
import androidx.core.content.FileProvider;
import java.io.File;

public final class ApkInstaller {
    private ApkInstaller() {}

    public static String install(Context context, String path) {
        try {
            File apk = new File(path).getCanonicalFile();
            File directory = new File(context.getFilesDir(), "updates/download").getCanonicalFile();
            if (!apk.isFile() || !apk.getParentFile().equals(directory) || !apk.getName().endsWith(".apk"))
                return "The downloaded update is unavailable. Download it again.";
            PackageInfo info = context.getPackageManager().getPackageArchiveInfo(apk.getPath(), 0);
            if (info == null || !context.getPackageName().equals(info.packageName))
                return "The downloaded APK is not a Driscord update.";
            if (!context.getPackageManager().canRequestPackageInstalls()) {
                context.startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + context.getPackageName())).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                return "Allow updates from Driscord in Android settings, then tap Install update again.";
            }
            Uri uri = FileProvider.getUriForFile(context, context.getPackageName() + ".updates", apk);
            context.startActivity(new Intent(Intent.ACTION_VIEW)
                .setDataAndType(uri, "application/vnd.android.package-archive")
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK));
            return "";
        } catch (Exception error) {
            android.util.Log.w("DriscordUpdate", "Could not launch package installer", error);
            return "Could not open the Android installer. Check permission to install updates and try again.";
        }
    }
}
