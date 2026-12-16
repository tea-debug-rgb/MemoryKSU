package com.memoryksu.companion;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.UserManager;
import android.provider.Settings;

/** Only user0's overlay opt-in is durable; no scripts, grants, events or runtime state. */
final class OverlayLifecycle {
    private static final String PREFERENCES = "overlay_lifecycle";
    private static final String ENABLED = "enabled";
    private static boolean persistenceBlocked;
    private static String persistenceError = "";
    private static long generation;

    private OverlayLifecycle() {}

    static boolean isPrimaryUser(Context context) {
        // Unlike an admin/foreground-user check, this restricts lifecycle storage to user0.
        // https://developer.android.com/reference/android/os/UserManager#isSystemUser()
        return context.getSystemService(UserManager.class).isSystemUser();
    }

    private static SharedPreferences preferences(Context context) {
        // Normal credential-encrypted package preferences, never device-protected storage.
        // https://developer.android.com/reference/android/content/Context#getSharedPreferences(java.lang.String,int)
        return context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
    }

    static synchronized boolean enabled(Context context) {
        if (!isPrimaryUser(context) || persistenceBlocked) return false;
        // https://developer.android.com/reference/android/content/SharedPreferences#getBoolean(java.lang.String,boolean)
        try {
            return preferences(context).getBoolean(ENABLED, false);
        } catch (RuntimeException failure) {
            ++generation;
            persistenceBlocked = true;
            if (save(context, false))
                persistenceError = "Could not read overlay recovery preference; recovery was disabled. Use Start explicitly after fixing storage.";
            return false;
        }
    }

    static synchronized long generation() { return generation; }

    static synchronized boolean isCurrent(Context context, long expected) {
        return generation == expected && enabled(context);
    }

    private static boolean save(Context context, boolean value) {
        // All writers share this monitor. commit(), not apply(): do not launch or acknowledge
        // a saved Stop until the single lifecycle boolean has reached persistent storage.
        // https://developer.android.com/reference/android/content/SharedPreferences.Editor#commit()
        try {
            if (preferences(context).edit().putBoolean(ENABLED, value).commit()) {
                persistenceBlocked = false;
                persistenceError = "";
                return true;
            }
        } catch (RuntimeException failure) {
            // Treat a thrown persistence failure exactly like commit() returning false.
        }
        persistenceBlocked = true; // commit failure may still have changed the in-memory map.
        // Remove the opt-in rather than risk leaving an older true value on disk. This is
        // cleanup of the same preference, not an extra persistent recovery mechanism.
        // https://developer.android.com/reference/android/content/Context#deleteSharedPreferences(java.lang.String)
        boolean removed;
        try { removed = context.deleteSharedPreferences(PREFERENCES); }
        catch (RuntimeException failure) { removed = false; }
        persistenceError = removed
            ? "Could not save overlay intent; saved recovery opt-in was removed. Controls are stopped. Use Start explicitly after fixing storage."
            : "Android could not save Stop; force-stop MemoryKSU in Android Settings until storage works. Controls are stopped now, but an older recovery opt-in may remain on disk.";
        return false;
    }

    static synchronized String disable(Context context) {
        ++generation; // Invalidates an in-flight handshake before any later Start can opt in.
        if (isPrimaryUser(context)) save(context, false);
        return persistenceError;
    }

    static synchronized String disableIfCurrent(Context context, long expected) {
        if (generation != expected) return null; // An old service cannot erase a newer user choice.
        return disable(context);
    }

    static synchronized void stop(Context context, String reason) {
        String error = disable(context); // Clear even when no service instance exists.
        context.stopService(new Intent(context, OverlayService.class));
        OverlayService.setState(error.isEmpty() ? reason : "Error · " + error);
    }

    static synchronized void requestStart(Context context, boolean explicit) {
        if (!isPrimaryUser(context)) {
            OverlayService.setState("Unavailable · MemoryKSU supports only Android user0, not secondary users or work profiles.");
            return;
        }
        if (!explicit && !enabled(context)) return;
        if (!Settings.canDrawOverlays(context)) {
            stop(context, "Overlay access is not granted. Restore it in Android Settings, then press Start explicitly.");
            return;
        }
        if (explicit) {
            boolean previous = enabled(context);
            if (!save(context, true)) {
                ++generation;
                context.stopService(new Intent(context, OverlayService.class));
                OverlayService.setState("Error · " + persistenceError);
                return;
            }
            if (!previous) ++generation;
        }
        try {
            // BOOT_COMPLETED and MY_PACKAGE_REPLACED are documented exemptions, not a
            // promise that an OEM will deliver them or permit recovery. Never launch an Activity.
            // https://developer.android.com/develop/background-work/services/fgs/restrictions-bg-start
            if (context.startForegroundService(new Intent(context, OverlayService.class)) == null)
                throw new IllegalStateException("Android could not find the overlay service");
            OverlayService.setState(explicit
                ? "Starting overlay · approve the KernelSU root prompt if shown."
                : "Recovering enabled overlay · checking existing KernelSU root access and daemon.");
        } catch (IllegalStateException | SecurityException failure) {
            stop(context, "Android blocked overlay startup: " + failure.getMessage() +
                ". Open MemoryKSU and press Start explicitly; no automatic retry.");
        }
    }

    static synchronized String setupState(Context context) {
        if (!isPrimaryUser(context)) return "Only Android user0 is supported. Secondary users and work profiles cannot start floating controls.";
        boolean optedIn = enabled(context);
        if (!persistenceError.isEmpty()) return persistenceError;
        return optedIn
            ? "Recovery opt-in: enabled. Android may restore controls; if they are missing, press Start explicitly."
            : "Recovery opt-in: off. Restore overlay access and KernelSU approval if needed, then press Start explicitly.";
    }
}
