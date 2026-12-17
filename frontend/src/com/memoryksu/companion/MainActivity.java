package com.memoryksu.companion;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.graphics.Insets;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

public final class MainActivity extends Activity {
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
        int bg = 0xff101715, surface = 0xff192321, fg = 0xffeef6f3, muted = 0xffa9b8b2, accent = 0xff8ee6cb;
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(22), dp(28), dp(22), dp(24));
        page.setBackgroundColor(bg);

        TextView eyebrow = text("KERNELSU / COMPANION", 12, accent);
        eyebrow.setLetterSpacing(0.15f);
        page.addView(eyebrow, matchWrap());
        TextView title = text("MemoryKSU", 30, fg);
        title.setPadding(0, dp(8), 0, dp(6));
        page.addView(title, matchWrap());
        TextView intro = text("Floating controls for your permission-gated scripts.", 16, muted);
        intro.setPadding(0, 0, 0, dp(18));
        page.addView(intro, matchWrap());

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(18), dp(16), dp(18), dp(18));
        card.setBackground(round(surface, dp(18), 0xff33463f));
        page.addView(card, matchWrap());
        TextView heading = text("Permissions required", 18, fg);
        heading.setPadding(0, 0, 0, dp(14));
        card.addView(heading, matchWrap());
        overlayStatus = text("Overlay access: checking", 15, muted);
        card.addView(overlayStatus, matchWrap());
        overlayButton = makeButton("Allow overlay access", accent, bg);
        overlayButton.setOnClickListener(view -> openOverlaySettings());
        LinearLayout.LayoutParams action = matchWrap(); action.topMargin = dp(8);
        card.addView(overlayButton, action);

        TextView explanation = text("The floating button is drawn above other apps. Android controls this special access; MemoryKSU never grants it silently.", 13, muted);
        explanation.setPadding(0, dp(12), 0, dp(14));
        card.addView(explanation, matchWrap());
        if (Build.VERSION.SDK_INT >= 33) {
            notificationButton = makeButton("Allow notifications (optional)", 0xff263532, fg);
            notificationButton.setOnClickListener(view -> requestPermissions(
                new String[]{Manifest.permission.POST_NOTIFICATIONS}, REQUEST_NOTIFICATIONS));
            action = matchWrap(); action.topMargin = dp(6);
            card.addView(notificationButton, action);
        }
        TextView notificationInfo = text("Notifications are optional. If blocked, script notifications are explicitly shown in the overlay instead. Android still requires a foreground-service notice (visible in Active apps when notifications are denied).", 13, muted);
        notificationInfo.setPadding(0, dp(12), 0, dp(12));
        card.addView(notificationInfo, matchWrap());
        serviceStatus = text(OverlayService.currentState(), 15, muted);
        card.addView(serviceStatus, matchWrap());
        startButton = makeButton("Start floating button", accent, bg);
        startButton.setOnClickListener(view -> startOverlay());
        action = matchWrap(); action.topMargin = dp(10);
        card.addView(startButton, action);
        stopButton = makeButton("Stop floating button", 0xff263532, fg);
        stopButton.setOnClickListener(view ->
            OverlayLifecycle.stop(this, "Overlay service: stopped · automatic recovery disabled"));
        action = matchWrap(); action.topMargin = dp(8);
        card.addView(stopButton, action);
        recoveryStatus = text(OverlayLifecycle.setupState(this), 13, muted);
        recoveryStatus.setPadding(0, dp(14), 0, dp(8));
        card.addView(recoveryStatus, matchWrap());
        TextView recoveryInfo = text("Start remembers only your overlay-enabled choice for Android user0. Android may restore healthy controls after process death or a user-initiated framework restart; boot and app-update recovery are best effort after unlock. Root access and a running module daemon are still required. Stop, failed checks or revoked overlay access disable recovery. Scripts are never started automatically.", 13, muted);
        card.addView(recoveryInfo, matchWrap());
        TextView manualRecovery = text("Android/OEM startup limits or missing broadcasts can leave controls stopped. If that happens, open this app, check overlay access and KernelSU approval, then press Start explicitly. Android force-stop blocks recovery until you interact with this app; on Android 15+ reopening can trigger boot recovery of your saved opt-in. Use Stop floating button to keep controls off.", 13, muted);
        manualRecovery.setPadding(0, dp(10), 0, 0);
        card.addView(manualRecovery, matchWrap());

        TextView boundary = text("MemoryKSU · SAFETY BOUNDARY", 13, accent);
        boundary.setPadding(0, dp(24), 0, dp(8));
        page.addView(boundary, matchWrap());
        TextView detail = text("The app only sends shell-quoted management commands to the module. Target discovery, RAM reads and writes, Lua execution and permission checks remain in memk-sud. Pending agent submissions appear in the floating review panel; explicitly approve a subset or reject. Approval never enables or runs a script. WebUI Settings controls opt-in MCP pairing, with a manual URL and token even when this app is stopped.", 14, muted);
        page.addView(detail, matchWrap());
        TextView root = text("When you start the overlay, KernelSU will ask whether to grant this app root. If denied, the floating controls remain unavailable.", 13, muted);
        root.setPadding(0, dp(14), 0, 0);
        page.addView(root, matchWrap());

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(bg);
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
        overlayStatus.setTextColor(allowed ? 0xff8ee6cb : 0xffe2b77e);
        overlayButton.setText(allowed ? "Manage overlay access" : "Allow overlay access");
        boolean notifications = Build.VERSION.SDK_INT < 33 || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                == android.content.pm.PackageManager.PERMISSION_GRANTED;
        if (notificationButton != null) {
            notificationButton.setText(notifications ? "Notification permission: allowed" : "Allow notifications (optional)");
            notificationButton.setEnabled(!notifications);
        }
        startButton.setEnabled(allowed && primaryUser);
        if (allowed && primaryUser) startButton.setAlpha(1f);
        else startButton.setAlpha(0.48f);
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

    private Button makeButton(String label, int fill, int foreground) {
        Button button = new Button(this);
        button.setAllCaps(false);
        button.setText(label);
        button.setTextColor(foreground);
        button.setBackground(round(fill, dp(12), fill));
        return button;
    }

    private TextView text(String value, int sp, int color) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(sp);
        view.setTextColor(color);
        return view;
    }

    private android.graphics.drawable.GradientDrawable round(int color, int radius, int stroke) {
        android.graphics.drawable.GradientDrawable shape = new android.graphics.drawable.GradientDrawable();
        shape.setColor(color);
        shape.setCornerRadius(radius);
        shape.setStroke(dp(1), stroke);
        return shape;
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }
    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
    }
}
