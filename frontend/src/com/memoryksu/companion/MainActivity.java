package com.memoryksu.companion;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

public final class MainActivity extends Activity {
    private CompanionStyle style;
    private static final int REQUEST_NOTIFICATIONS = 17;
    private static volatile MainActivity visibleActivity;

    private TextView overlayStatus;
    private TextView serviceStatus;
    private TextView recoveryStatus;
    private Button overlayButton;
    private Button notificationButton;
    private Button startButton;
    private Button stopButton;
    private final android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        visibleActivity = this;
        Window window = getWindow();
        // Target 36 enforces edge-to-edge; use public platform insets, not opt-out flags.
        // https://developer.android.com/develop/ui/views/layout/edge-to-edge
        window.setDecorFitsSystemWindows(false);
        buildPage(); // setContentView creates the decor before requesting its controller.
        // https://developer.android.com/reference/android/view/Window#getInsetsController()
        WindowInsetsController controller = window.getInsetsController();
        if (controller != null) controller.setSystemBarsAppearance(0,
            WindowInsetsController.APPEARANCE_LIGHT_STATUS_BARS |
            WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS);
    }

    private void buildPage() {
        style = new CompanionStyle(this);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(style.dp(16), style.dp(20), style.dp(16), style.dp(24));
        page.setBackgroundColor(CompanionStyle.BG);

        TextView eyebrow = style.text("KERNELSU / COMPANION", 12, CompanionStyle.ACCENT);
        eyebrow.setLetterSpacing(0.15f);
        page.addView(eyebrow, CompanionStyle.matchWrap());
        TextView title = style.text("MemoryKSU", 24, CompanionStyle.FG);
        title.setPadding(0, style.dp(8), 0, style.dp(6));
        page.addView(title, CompanionStyle.matchWrap());
        TextView intro = style.text("Floating controls for your permission-gated scripts.", 15, CompanionStyle.MUTED);
        intro.setPadding(0, 0, 0, style.dp(16));
        page.addView(intro, CompanionStyle.matchWrap());

        LinearLayout access = style.card();
        page.addView(access, CompanionStyle.matchWrap());
        TextView heading = style.text("Access", 18, CompanionStyle.FG);
        heading.setPadding(0, 0, 0, style.dp(12));
        access.addView(heading, CompanionStyle.matchWrap());
        overlayStatus = style.text("Overlay access: checking", 15, CompanionStyle.MUTED);
        access.addView(overlayStatus, CompanionStyle.matchWrap());
        overlayButton = style.button("Allow overlay access", CompanionStyle.ACCENT, CompanionStyle.ON_ACCENT);
        overlayButton.setOnClickListener(view -> openOverlaySettings());
        LinearLayout.LayoutParams action = CompanionStyle.matchWrap();
        action.topMargin = style.dp(12);
        access.addView(overlayButton, action);
        TextView explanation = style.text("Required to draw floating controls above other apps. Only Android can grant this access.", 13, CompanionStyle.MUTED);
        explanation.setPadding(0, style.dp(12), 0, 0);
        access.addView(explanation, CompanionStyle.matchWrap());
        if (Build.VERSION.SDK_INT >= 33) {
            notificationButton = style.button("Allow notifications (optional)", CompanionStyle.RAISED, CompanionStyle.FG);
            notificationButton.setOnClickListener(view -> requestPermissions(
                new String[]{Manifest.permission.POST_NOTIFICATIONS}, REQUEST_NOTIFICATIONS));
            action = CompanionStyle.matchWrap();
            action.topMargin = style.dp(12);
            access.addView(notificationButton, action);
        }
        TextView notificationInfo = style.text("Notifications are optional; denied script alerts appear in the overlay.", 13, CompanionStyle.MUTED);
        notificationInfo.setPadding(0, style.dp(12), 0, 0);
        access.addView(notificationInfo, CompanionStyle.matchWrap());

        LinearLayout controls = style.card();
        action = CompanionStyle.matchWrap();
        action.topMargin = style.dp(12);
        page.addView(controls, action);
        heading = style.text("Floating controls", 18, CompanionStyle.FG);
        heading.setPadding(0, 0, 0, style.dp(12));
        controls.addView(heading, CompanionStyle.matchWrap());
        serviceStatus = style.text(OverlayService.currentState(), 15, CompanionStyle.MUTED);
        controls.addView(serviceStatus, CompanionStyle.matchWrap());
        TextView approval = style.text("KernelSU root approval is requested when you start the overlay.", 13, CompanionStyle.MUTED);
        approval.setPadding(0, style.dp(12), 0, 0);
        controls.addView(approval, CompanionStyle.matchWrap());
        startButton = style.button("Start floating button", CompanionStyle.ACCENT, CompanionStyle.ON_ACCENT);
        startButton.setOnClickListener(view -> startOverlay());
        action = CompanionStyle.matchWrap();
        action.topMargin = style.dp(12);
        controls.addView(startButton, action);
        stopButton = style.button("Stop floating button", CompanionStyle.RAISED, CompanionStyle.FG);
        stopButton.setOnClickListener(view ->
            OverlayLifecycle.stop(this, "Overlay service: stopped · automatic recovery disabled"));
        action = CompanionStyle.matchWrap();
        action.topMargin = style.dp(12);
        controls.addView(stopButton, action);
        recoveryStatus = style.text(OverlayLifecycle.setupState(this), 13, CompanionStyle.MUTED);
        recoveryStatus.setPadding(0, style.dp(12), 0, 0);
        controls.addView(recoveryStatus, CompanionStyle.matchWrap());

        LinearLayout recovery = style.card();
        action = CompanionStyle.matchWrap();
        action.topMargin = style.dp(12);
        page.addView(recovery, action);
        Button disclosure = style.button("Recovery & safety · Show", CompanionStyle.RAISED, CompanionStyle.FG);
        recovery.addView(disclosure, CompanionStyle.matchWrap());
        TextView details = style.text(
            "The floating button is drawn above other apps. Android controls this special access; MemoryKSU never grants it silently.\n\n"
            + "Notifications are optional. If blocked, script notifications are explicitly shown in the overlay instead. Android still requires a foreground-service notice (visible in Active apps when notifications are denied).\n\n"
            + "Start remembers only your overlay-enabled choice for Android user0. Android may restore healthy controls after process death or a user-initiated framework restart; boot and app-update recovery are best effort after unlock. Root access and a running module daemon are still required. Stop, failed checks or revoked overlay access disable recovery. Scripts are never started automatically.\n\n"
            + "Android/OEM startup limits or missing broadcasts can leave controls stopped. If that happens, open this app, check overlay access and KernelSU approval, then press Start explicitly. Android force-stop blocks recovery until you interact with this app; on Android 15+ reopening can trigger boot recovery of your saved opt-in. Use Stop floating button to keep controls off.\n\n"
            + "MemoryKSU · SAFETY BOUNDARY\n"
            + "The app only sends shell-quoted management commands to the module. Target discovery, RAM reads and writes, Lua execution and permission checks remain in memk-sud. Pending agent submissions appear in the floating review panel; explicitly approve a subset or reject. Approval never enables or runs a script. WebUI Settings controls opt-in MCP pairing, with a manual URL and token even when this app is stopped.\n\n"
            + "When you start the overlay, KernelSU will ask whether to grant this app root. If denied, the floating controls remain unavailable.",
            13, CompanionStyle.MUTED);
        details.setPadding(0, style.dp(12), 0, 0);
        // Keep the explanation in normal page flow only when explicitly disclosed.
        // https://developer.android.com/reference/android/view/View#setVisibility(int)
        details.setVisibility(View.GONE);
        recovery.addView(details, CompanionStyle.matchWrap());
        disclosure.setOnClickListener(view -> {
            boolean show = details.getVisibility() != View.VISIBLE;
            details.setVisibility(show ? View.VISIBLE : View.GONE);
            disclosure.setText(show ? "Recovery & safety · Hide" : "Recovery & safety · Show");
        });

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(CompanionStyle.BG);
        scroll.setOnApplyWindowInsetsListener((view, insets) -> {
            Insets safe = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
            return WindowInsets.CONSUMED;
        });
        scroll.addView(page);
        setContentView(scroll);
        scroll.requestApplyInsets();
    }

    private void openOverlaySettings() {
        // Only Android's real special-access UI can grant overlay access:
        // https://developer.android.com/reference/android/provider/Settings#ACTION_MANAGE_OVERLAY_PERMISSION
        if (Build.VERSION.SDK_INT >= 23) {
            try {
                Intent intent = new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
                startActivity(intent);
            } catch (Exception failure) {
                publishState("Could not open overlay settings: " + failure.getMessage());
            }
        }
    }

    private void startOverlay() {
        // POST_NOTIFICATIONS is not a prerequisite for starting a foreground service:
        // https://developer.android.com/develop/ui/views/notifications/notification-permission
        OverlayLifecycle.requestStart(this, true);
        updateControls();
    }

    @Override public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grants) {
        super.onRequestPermissionsResult(requestCode, permissions, grants);
        if (requestCode == REQUEST_NOTIFICATIONS) {
            if (grants.length > 0 && grants[0] == android.content.pm.PackageManager.PERMISSION_GRANTED) {
                publishState("Notifications allowed.");
            } else {
                publishState("Notifications denied. Floating controls still work; script alerts appear in the overlay.");
            }
            updateControls();
        }
    }

    @Override protected void onResume() {
        super.onResume();
        visibleActivity = this;
        updateControls();
        serviceStatus.setText(OverlayService.currentState());
    }

    @Override protected void onPause() {
        if (visibleActivity == this) visibleActivity = null;
        super.onPause();
    }

    @Override protected void onDestroy() {
        if (visibleActivity == this) visibleActivity = null;
        super.onDestroy();
    }

    private void updateControls() {
        boolean allowed = Settings.canDrawOverlays(this);
        boolean primaryUser = OverlayLifecycle.isPrimaryUser(this);
        if (!allowed && OverlayLifecycle.enabled(this))
            OverlayLifecycle.stop(this, "Overlay access was revoked. Restore access, then press Start explicitly.");
        recoveryStatus.setText(OverlayLifecycle.setupState(this));
        overlayStatus.setText(allowed ? "Overlay access: allowed" : "Overlay access: not granted");
        overlayStatus.setTextColor(allowed ? CompanionStyle.SUCCESS : CompanionStyle.WARNING);
        overlayButton.setText(allowed ? "Manage overlay access" : "Allow overlay access");
        boolean notifications = Build.VERSION.SDK_INT < 33 || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
        if (notificationButton != null) {
            notificationButton.setText(notifications ? "Notification permission: allowed" : "Allow notifications (optional)");
            notificationButton.setEnabled(!notifications);
            notificationButton.setAlpha(notifications ? 0.42f : 1f);
        }
        startButton.setEnabled(allowed && primaryUser);
        if (allowed && primaryUser) startButton.setAlpha(1f);
        else startButton.setAlpha(0.42f);
    }

    static void publishState(String value) {
        MainActivity activity = visibleActivity;
        if (activity == null) return;
        activity.main.post(() -> {
            if (activity.serviceStatus != null) {
                activity.serviceStatus.setText(value);
                activity.updateControls();
            }
        });
    }

}
