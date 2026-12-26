package org.driscord.client;

import android.Manifest;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ServiceInfo;
import android.graphics.drawable.Icon;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;

public final class CallService extends Service {
    static final String OPEN_CALL = "org.driscord.client.OPEN_CALL";
    private static final String UPDATE = "org.driscord.client.UPDATE_CALL";
    private static final String CONTROL = "org.driscord.client.CONTROL_CALL";
    private static final String CHANNEL = "driscord_calls";
    private static final String TAG = "DriscordCall";
    private static final int NOTIFICATION_ID = 1;
    private static final int MUTE = 1;
    private static final int DEAFEN = 2;
    private static final int DISCONNECT = 3;
    private static final int OPEN = 4;
    private static final Handler MAIN = new Handler(Looper.getMainLooper());
    // A notification rendering snapshot only. AudioEngine/Session own all call state.
    private static Snapshot current;
    private static int protectedTaskId = -1;
    private AudioManager audio;
    private AudioFocusRequest focus;
    private int previousMode;
    private long servingToken;

    private static final class Snapshot {
        final long token;
        final String server;
        final String channel;
        final int state;
        final boolean muted;
        final boolean deafened;
        final boolean camera;
        final boolean canSpeak;

        Snapshot(long token, String server, String channel, int state,
                boolean muted, boolean deafened, boolean camera, boolean canSpeak) {
            this.token = token;
            this.server = server == null ? "" : server;
            this.channel = channel == null ? "" : channel;
            this.state = state;
            this.muted = muted;
            this.deafened = deafened;
            this.camera = camera;
            this.canSpeak = canSpeak;
        }
    }

    private static native void nativeAction(int action, long token);

    private static void onMain(Runnable operation) {
        if (Looper.myLooper() == Looper.getMainLooper())
            operation.run();
        else
            MAIN.post(operation);
    }

    public static void update(Context context, long token, String server, String channel,
            int state, boolean muted, boolean deafened, boolean camera, boolean canSpeak) {
        Snapshot snapshot = new Snapshot(token, server, channel, state, muted, deafened, camera, canSpeak);
        onMain(() -> {
            current = snapshot;
            protectTask(context, true);
            try {
                context.startForegroundService(new Intent(context, CallService.class)
                        .setAction(UPDATE).putExtra("token", token));
                if (context instanceof CallActivity)
                    ((CallActivity) context).requestNotificationPermission();
            } catch (IllegalStateException | SecurityException error) {
                Log.w(TAG, "event=start_failed");
                dispatch(DISCONNECT, token);
                stop(context);
            }
        });
    }

    public static void stop(Context context) {
        onMain(() -> {
            current = null;
            protectTask(context, false);
            context.stopService(new Intent(context, CallService.class));
            context.getSystemService(NotificationManager.class).cancel(NOTIFICATION_ID);
        });
    }

    public static void background(Context context) {
        onMain(() -> {
            if (current != null && context instanceof Activity)
                ((Activity) context).moveTaskToBack(true);
        });
    }

    static void activityResumed(CallActivity activity) {
        protectTask(activity, current != null);
        if (current != null) {
            activity.requestNotificationPermission();
            permissionResult(activity);
        }
    }

    static void permissionResult(Context context) {
        if (current != null) {
            try {
                context.startService(new Intent(context, CallService.class)
                        .setAction(UPDATE).putExtra("token", current.token));
            } catch (IllegalStateException | SecurityException error) {
                Log.w(TAG, "event=notification_refresh_failed");
            }
        }
    }

    static void openCall(Intent intent) {
        if (intent != null && OPEN_CALL.equals(intent.getAction())) {
            long token = intent.getLongExtra("token", 0);
            intent.setAction(Intent.ACTION_MAIN).setData(null).removeExtra("token");
            dispatch(OPEN, token);
        }
    }

    private static void dispatch(int action, long token) {
        if (current == null || current.token != token)
            return;
        try {
            nativeAction(action, token);
            Log.i(TAG, "event=action code=" + action);
        } catch (UnsatisfiedLinkError error) {
            Log.w(TAG, "event=native_unavailable");
        }
    }

    @SuppressWarnings("deprecation") // RecentTaskInfo.id also supports the minimum API 28.
    private static void protectTask(Context context, boolean protect) {
        int taskId = context instanceof Activity ? ((Activity) context).getTaskId() : protectedTaskId;
        if (taskId < 0)
            return;
        try {
            ActivityManager manager = context.getSystemService(ActivityManager.class);
            for (ActivityManager.AppTask task : manager.getAppTasks()) {
                ActivityManager.RecentTaskInfo info = task.getTaskInfo();
                if (info != null && info.id == taskId) {
                    task.setExcludeFromRecents(protect);
                    protectedTaskId = protect ? taskId : -1;
                    return;
                }
            }
        } catch (IllegalArgumentException | SecurityException error) {
            Log.w(TAG, "event=task_visibility_failed");
        }
    }

    private PendingIntent actionIntent(int action, long token) {
        Intent intent = new Intent(this, CallService.class).setAction(CONTROL)
                .setData(Uri.parse("driscord-call://control/" + token + "/" + action))
                .putExtra("action", action).putExtra("token", token);
        return PendingIntent.getService(this, action, intent,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    private Notification notification(Snapshot snapshot) {
        Intent launch = new Intent(this, CallActivity.class).setAction(OPEN_CALL)
                .setData(Uri.parse("driscord-call://open/" + snapshot.token))
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP | Intent.FLAG_ACTIVITY_CLEAR_TOP)
                .putExtra("token", snapshot.token);
        PendingIntent open = PendingIntent.getActivity(this, OPEN, launch,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        String status = snapshot.state == 0 ? "Connecting..."
                : snapshot.state == 2 ? "Reconnecting..."
                : snapshot.deafened ? "Sound off" : snapshot.muted ? "Microphone muted" : "Voice call in progress";
        Notification.Builder builder = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.ic_btn_speak_now)
                .setContentTitle(snapshot.channel.isEmpty() ? "Voice call" : snapshot.channel)
                .setSubText(snapshot.server)
                .setContentText(status)
                .setCategory(Notification.CATEGORY_CALL)
                .setVisibility(Notification.VISIBILITY_PRIVATE)
                .setContentIntent(open)
                .setOnlyAlertOnce(true)
                .setShowWhen(false)
                .setOngoing(true);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        builder.addAction(new Notification.Action.Builder(
                Icon.createWithResource(this, android.R.drawable.ic_btn_speak_now),
                snapshot.canSpeak ? (snapshot.muted ? "Unmute" : "Mute") : "Microphone unavailable",
                snapshot.canSpeak ? actionIntent(MUTE, snapshot.token) : null).build());
        builder.addAction(new Notification.Action.Builder(
                Icon.createWithResource(this, snapshot.deafened
                        ? android.R.drawable.ic_lock_silent_mode_off : android.R.drawable.ic_lock_silent_mode),
                snapshot.deafened ? "Undeafen" : "Deafen", actionIntent(DEAFEN, snapshot.token)).build());
        builder.addAction(new Notification.Action.Builder(
                Icon.createWithResource(this, android.R.drawable.ic_menu_close_clear_cancel),
                "Disconnect", actionIntent(DISCONNECT, snapshot.token)).build());
        return builder.build();
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        Snapshot snapshot = current;
        if (snapshot == null || intent == null) {
            stopSelf();
            return START_NOT_STICKY;
        }
        if (intent.getLongExtra("token", 0) != snapshot.token)
            return START_NOT_STICKY;
        if (CONTROL.equals(intent.getAction())) {
            int action = intent.getIntExtra("action", 0);
            if (action == MUTE || action == DEAFEN || action == DISCONNECT)
                dispatch(action, snapshot.token);
            return START_NOT_STICKY;
        }
        if (!UPDATE.equals(intent.getAction()))
            return START_NOT_STICKY;
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel(
                CHANNEL, "Voice calls", NotificationManager.IMPORTANCE_LOW));
        try {
            Notification notification = notification(snapshot);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                int types = ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                        && checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED)
                    types |= ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && snapshot.camera
                        && checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED)
                    types |= ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA;
                startForeground(NOTIFICATION_ID, notification, types);
            } else {
                startForeground(NOTIFICATION_ID, notification);
            }
            servingToken = snapshot.token;
            holdAudioFocus();
            Log.i(TAG, "event=notification state=" + snapshot.state
                    + " muted=" + snapshot.muted + " deafened=" + snapshot.deafened);
        } catch (IllegalStateException | SecurityException error) {
            Log.w(TAG, "event=foreground_failed");
            dispatch(DISCONNECT, snapshot.token);
            current = null;
            protectTask(this, false);
            stopSelf();
        }
        return START_NOT_STICKY;
    }

    private void holdAudioFocus() {
        if (focus != null)
            return;
        audio = getSystemService(AudioManager.class);
        previousMode = audio.getMode();
        audio.setMode(AudioManager.MODE_IN_COMMUNICATION);
        org.webrtc.audio.DriscordAudioRouting.resume(this);
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT)
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                        .build())
                .setOnAudioFocusChangeListener(change ->
                        Log.i(TAG, "event=audio_focus change=" + change))
                .build();
        if (audio.requestAudioFocus(focus) != AudioManager.AUDIOFOCUS_REQUEST_GRANTED)
            Log.w(TAG, "event=audio_focus_denied");
    }

    @Override
    public void onTaskRemoved(Intent rootIntent) {
        // The active task is excluded from Recents. If another owner removes
        // it anyway, end the native call rather than leave a stale service.
        if (current != null)
            dispatch(DISCONNECT, current.token);
        stopSelf();
        super.onTaskRemoved(rootIntent);
    }

    @Override
    public void onDestroy() {
        if (current != null && current.token == servingToken) {
            dispatch(DISCONNECT, current.token);
            current = null;
        }
        if (current == null)
            protectTask(this, false);
        if (focus != null) {
            org.webrtc.audio.DriscordAudioRouting.release(this);
            audio.abandonAudioFocusRequest(focus);
            if (audio.getMode() == AudioManager.MODE_IN_COMMUNICATION)
                audio.setMode(previousMode);
        }
        stopForeground(STOP_FOREGROUND_REMOVE);
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
