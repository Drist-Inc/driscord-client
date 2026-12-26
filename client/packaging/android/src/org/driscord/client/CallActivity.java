package org.driscord.client;

import android.Manifest;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Display;
import android.view.WindowManager;
import org.qtproject.qt.android.bindings.QtActivity;

public final class CallActivity extends QtActivity {
    private static final int NOTIFICATION_PERMISSION = 0xD15C;
    private static boolean notificationPermissionRequested;
    public static volatile float preferredRefreshRate;
    private boolean resumed;

    @Override
    public void onCreate(Bundle state) {
        requestRefreshRate();
        super.onCreate(state);
        CallService.openCall(getIntent());
    }

    @SuppressWarnings("deprecation")
    private void requestRefreshRate() {
        Display display = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? getDisplay() : getWindowManager().getDefaultDisplay();
        if (display == null)
            return;

        // Request a rate at the current resolution and leave mode selection to Android.
        Display.Mode current = display.getMode();
        float preferred = 0;
        for (Display.Mode mode : display.getSupportedModes()) {
            float rate = mode.getRefreshRate();
            if (mode.getPhysicalWidth() == current.getPhysicalWidth()
                    && mode.getPhysicalHeight() == current.getPhysicalHeight()
                    && rate > 60.5f && rate <= 120.5f)
                preferred = Math.max(preferred, rate);
        }
        preferredRefreshRate = preferred;
        if (preferred > 0) {
            WindowManager.LayoutParams params = getWindow().getAttributes();
            params.preferredRefreshRate = preferred;
            getWindow().setAttributes(params);
        }
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        CallService.openCall(intent);
    }

    @Override
    public void onResume() {
        super.onResume();
        resumed = true;
        CallService.activityResumed(this);
    }

    @Override
    public void onPause() {
        resumed = false;
        super.onPause();
    }

    @SuppressWarnings("deprecation")
    void requestNotificationPermission() {
        if (resumed && Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                && !notificationPermissionRequested
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            notificationPermissionRequested = true;
            requestPermissions(new String[] { Manifest.permission.POST_NOTIFICATIONS }, NOTIFICATION_PERMISSION);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == NOTIFICATION_PERMISSION) {
            boolean granted = grantResults.length > 0 && grantResults[0] == PackageManager.PERMISSION_GRANTED;
            Log.i("DriscordCall", "event=notification_permission granted=" + granted);
            CallService.permissionResult(this);
        }
    }
}
