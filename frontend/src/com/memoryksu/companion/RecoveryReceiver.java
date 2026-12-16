package com.memoryksu.companion;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Best-effort recovery of a previous user opt-in, never a daemon/script launcher. */
public final class RecoveryReceiver extends BroadcastReceiver {
    @Override public void onReceive(Context context, Intent intent) {
        // Both actions are system-protected. No locked-boot listener: the one boolean is CE data.
        // https://developer.android.com/reference/android/content/Intent#ACTION_BOOT_COMPLETED
        // https://developer.android.com/reference/android/content/Intent#ACTION_MY_PACKAGE_REPLACED
        // https://developer.android.com/reference/android/content/BroadcastReceiver#onReceive(android.content.Context,android.content.Intent)
        if (intent == null) return;
        String action = intent.getAction();
        if (!Intent.ACTION_BOOT_COMPLETED.equals(action) && !Intent.ACTION_MY_PACKAGE_REPLACED.equals(action)) return;
        OverlayLifecycle.requestStart(context, false);
    }
}
