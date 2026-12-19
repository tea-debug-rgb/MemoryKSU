package com.memoryksu.companion;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.PixelFormat;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.Display;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.WindowMetrics;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.IOException;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicLong;

public final class OverlayService extends Service implements MiniMenuView.Actions {
    private static final String CHANNEL_ID = "memoryksu_overlay";
    private static final String EVENTS_CHANNEL = "memoryksu_script_output";
    private static final int NOTIFICATION_ID = 1042;
    private static final int EVENT_NOTIFICATION_BASE = 1100;
    private static final int EVENT_NOTIFICATION_COUNT = 8;
    private static final int MAX_CONSOLE_CHARS = 32768;
    private static final int MAX_EVENTS = 64;
    private static final String ACTION_STOP = "com.memoryksu.companion.STOP_OVERLAY";
    private static final String ACTION_SESSION_READY = "com.memoryksu.companion.OVERLAY_SESSION_READY";
    private static volatile String lastState = "Overlay service: stopped";
    private final Handler main = new Handler(Looper.getMainLooper());
    private RootClient commands;
    private RootClient lease;
    private McpDiscovery discovery;
    private final AtomicBoolean shutdown = new AtomicBoolean();
    private final AtomicLong selectionVersion = new AtomicLong();
    private final AtomicInteger pendingEventCount = new AtomicInteger();
    private ExecutorService worker;
    private ExecutorService leaseWorker;
    private WindowManager windowManager;
    private Context overlayContext;
    private MiniMenuView menu;
    private WindowManager.LayoutParams bubbleLayout;
    private WindowManager.LayoutParams contentLayout;
    private final OverlayGeometry geometry = new OverlayGeometry();
    private volatile boolean stopping;
    private volatile boolean expanded;
    private volatile long lastLeasePoll;
    private volatile String requestedSelection = "";
    private boolean runtimeStopped;
    private boolean foreground;
    private long lifecycleGeneration;
    private volatile boolean terminalError;
    private boolean bubbleAttached;
    private boolean contentAttached;
    private boolean boundsQueued;
    private boolean ready;
    private boolean refreshQueued;
    private int availableWidth;
    private int availableHeight;
    private JSONArray latestScripts = new JSONArray();
    private JSONArray latestReviews = new JSONArray();
    private String selected = "";
    private String consoleText = "";
    private String displayedRunId = "";
    private String consoleState = "Waiting for daemon.";
    private String connection = "Checking KernelSU root and daemon…";
    private String actionError = "";
    private String actionNotice = "";
    private String refreshError = "";
    private String busyName = "";
    private final ArrayDeque<OverlayEvent> events = new ArrayDeque<>();
    private boolean messageActive;
    private int notificationSequence;

    // Console cursor/buffer belong only to the serialized command worker, never the UI thread.
    private String consoleScript = "";
    private long cursor;
    private String runId = "";
    private String lastConsoleError = "";
    private boolean consoleLoaded;
    private boolean consoleReset;
    private boolean consoleTrimmed;
    private long consoleLost;
    private final StringBuilder console = new StringBuilder();

    static String currentState() { return lastState; }

    @Override public void onCreate() {
        super.onCreate();
        // Runtime initialization waits for onStartCommand to validate the saved opt-in.
    }

    private void startRuntime() {
        commands = new RootClient();
        lease = new RootClient();
        try {
            // NSD cleanup callbacks must survive stopRuntime clearing the service's UI queue.
            discovery = new McpDiscovery(this, new Handler(Looper.getMainLooper()));
            if (!Settings.canDrawOverlays(this)) throw new IOException("Overlay access is disabled in Android Settings");
            // A public non-activity window context derived from this app, never another package:
            // https://developer.android.com/reference/android/content/Context#createWindowContext(android.view.Display,int,android.os.Bundle)
            Display display = ((DisplayManager) getSystemService(DISPLAY_SERVICE)).getDisplay(Display.DEFAULT_DISPLAY);
            if (display == null) throw new IOException("Primary display is unavailable");
            overlayContext = getApplicationContext().createWindowContext(display,
                WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY, null);
            windowManager = overlayContext.getSystemService(WindowManager.class);
            menu = new MiniMenuView(overlayContext, this);
            // Public overlay + inset fitting contract:
            // https://developer.android.com/reference/android/view/WindowManager.LayoutParams#TYPE_APPLICATION_OVERLAY
            bubbleLayout = createLayout("MemoryKSU floating button");
            contentLayout = createLayout("MemoryKSU floating controls");
            updateBounds();
            if (stopping) return;
            // Insets are fitted by WindowManager, not applied again as child padding.
            // Neither window is attached until the authenticated session is ready.
            for (View surface : new View[]{menu.bubble, menu.contentRoot}) {
                surface.setOnApplyWindowInsetsListener((view, insets) -> {
                    scheduleBounds();
                    return insets;
                });
                surface.addOnLayoutChangeListener((view, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
                    if (right - left != oldRight - oldLeft || bottom - top != oldBottom - oldTop) scheduleBounds();
                });
            }
            worker = Executors.newSingleThreadExecutor(task -> thread(task, "memoryksu-controls"));
            leaseWorker = Executors.newSingleThreadExecutor(task -> thread(task, "memoryksu-lease"));
            render();
            leaseWorker.execute(this::sessionLoop);
            main.post(watchdog);
            main.post(refreshTick);
        } catch (Exception failure) {
            failClosed("Cannot start floating controls: " + safeMessage(failure));
        }
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        boolean userStop = intent != null && ACTION_STOP.equals(intent.getAction());
        if (worker == null) lifecycleGeneration = OverlayLifecycle.generation();
        String stopError = userStop ? OverlayLifecycle.disable(this) : "";
        try {
            // Honor startForegroundService's deadline even for a stale/disabled/recreated
            // request; no root client, executor or window is initialized just to reject it.
            // https://developer.android.com/reference/android/content/Context#startForegroundService(android.content.Intent)
            if (!foreground) {
                startForegroundNotification();
                foreground = true;
            }
        } catch (RuntimeException failure) {
            failClosed("Android refused foreground startup; open MemoryKSU and press Start explicitly. " +
                safeMessage(failure) + (stopError.isEmpty() ? "" : " " + stopError));
            return START_NOT_STICKY;
        }
        if (userStop || stopping || !OverlayLifecycle.isCurrent(this, lifecycleGeneration)) {
            if (!stopError.isEmpty()) {
                terminalError = true;
                setState("Error · " + stopError);
            }
            stopRuntime();
            stopSelf();
            return START_NOT_STICKY;
        }
        if (!Settings.canDrawOverlays(this)) {
            failClosed("Overlay access is disabled. Restore access, then press Start explicitly.");
            return START_NOT_STICKY;
        }
        if (worker == null) startRuntime(); // Duplicate Start preserves the active lease/clients.
        // Null intents recover only the saved opt-in. The initial handshake is non-sticky;
        // after authentication a single self-start updates this return mode, not the session.
        // https://developer.android.com/reference/android/app/Service#START_STICKY
        return ready && !stopping && OverlayLifecycle.isCurrent(this, lifecycleGeneration)
            ? START_STICKY : START_NOT_STICKY;
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public void onDestroy() {
        stopRuntime();
        super.onDestroy();
    }

    @Override public void onConfigurationChanged(Configuration configuration) {
        super.onConfigurationChanged(configuration);
        scheduleBounds();
    }

    @Override public void onSelect(String name) { selectConsole(name, true); }

    private void selectConsole(String name, boolean refresh) {
        if (stopping || !RootClient.validName(name)) return;
        if (!name.equals(requestedSelection)) {
            requestedSelection = name;
            selectionVersion.incrementAndGet();
            selected = name;
            consoleText = "";
            displayedRunId = "";
            consoleState = "Loading selected script…";
        }
        menu.showConsole(); // Logs also opens Console for the already-selected script.
        render();
        if (refresh) requestRefresh();
    }

    @Override public void onToggle(String name, boolean start) {
        if (stopping || !ready || !busyName.isEmpty() || !RootClient.validName(name)) return;
        busyName = name;
        actionError = ""; // Errors persist across polls, until the next explicit user action.
        actionNotice = "";
        if (start) {
            long before = selectionVersion.get();
            selectConsole(name, false);
            // Reject old polls even on Run again for the current selection.
            if (selectionVersion.get() == before) selectionVersion.incrementAndGet();
            consoleState = "Starting…";
        }
        render();
        worker.execute(() -> {
            try {
                commands.setRunning(name, start);
            } catch (RootClient.RequestException failure) {
                main.post(() -> {
                    if (stopping) return;
                    actionError = name + ": " + safeMessage(failure);
                    setState("Action failed · " + actionError);
                    render();
                });
            } catch (Exception failure) {
                failClosed("Script action interrupted; outcome may be unknown. No retry. " + safeMessage(failure));
            } finally {
                main.post(() -> {
                    if (stopping) return;
                    busyName = "";
                    render();
                    requestRefresh();
                });
            }
        });
    }

    @Override public void onReview(String id, String revision, int capabilities, String[] packages, boolean approve) {
        if (stopping || !ready || !busyName.isEmpty()) return;
        busyName = "review";
        actionError = "";
        actionNotice = "";
        JSONObject currentReview = latestReviews.optJSONObject(0);
        final boolean memoryReview = currentReview != null && id.equals(currentReview.optString("id")) &&
            revision.equals(currentReview.optString("revision")) && "memory".equals(currentReview.optString("kind"));
        render();
        worker.execute(() -> {
            try {
                commands.review(id, revision, capabilities, packages, approve);
                main.post(() -> {
                    if (stopping) return;
                    latestReviews = new JSONArray();
                    actionNotice = approve
                        ? memoryReview ? "Selected memory requests approved. The failed operation was not replayed."
                            : "Selected requests approved. Script stays disabled; enable/run separately in WebUI Scripts."
                        : "Submission rejected.";
                });
            } catch (RootClient.RequestException failure) {
                main.post(() -> {
                    if (stopping) return;
                    actionError = "Review refused · " + safeMessage(failure) + ". Refresh and review the current revision.";
                });
            } catch (Exception failure) {
                failClosed("Review interrupted; outcome may be unknown. No retry. " + safeMessage(failure));
            } finally {
                main.post(() -> {
                    if (stopping) return;
                    busyName = "";
                    render();
                    requestRefresh();
                });
            }
        });
    }

    @Override public void onClose() {
        String error = OverlayLifecycle.disable(this);
        if (!error.isEmpty()) {
            terminalError = true;
            setState("Error · " + error);
        }
        stopRuntime();
        stopSelf();
    }

    @Override public void onExpandedChanged() {
        if (stopping || menu == null) return;
        expanded = menu.isExpanded();
        updateBounds();
        requestRefresh();
        main.removeCallbacks(refreshTick);
        main.post(refreshTick);
    }

    @Override public void onPanelDrag(int dx, int dy) {
        if (stopping || !ready) return;
        geometry.dragPanel(dx, dy);
        updateWindows();
    }

    @Override public void onBubbleDrag(int dx, int dy) {
        if (stopping || !ready) return;
        geometry.dragBubble(dx, dy);
        updateWindows();
    }

    @Override public void onBubbleDragEnd(boolean cancelled) {
        if (stopping || !ready) return;
        geometry.finishBubbleDrag(cancelled);
        updateWindows();
    }

    @Override public void onResize(int dw, int dh) {
        if (stopping || !ready) return;
        geometry.resizePanel(dw, dh);
        updateWindows();
    }

    @Override public void onResetSize() {
        if (stopping || !ready) return;
        geometry.resetPanelSize();
        updateWindows();
    }

    @Override public void onDismissMessage() {
        if (stopping || menu == null) return;
        main.removeCallbacks(nextMessage);
        if (messageActive) pendingEventCount.decrementAndGet();
        messageActive = false;
        menu.hideMessage();
        showNextMessage();
        updateBounds();
    }

    private void sessionLoop() {
        String token = "";
        boolean announced = false;
        try {
            token = lease.openOverlay(); // New session clears the daemon's stale queue.
            while (!stopping) {
                long began = SystemClock.elapsedRealtime();
                JSONArray batch = lease.pollOverlay(token);
                ArrayList<OverlayEvent> incoming = parseEvents(batch);
                lastLeasePoll = SystemClock.elapsedRealtime();
                if (stopping) break;
                // Reserve before posting: the bound includes UI-handler callbacks not yet executed.
                if (pendingEventCount.addAndGet(incoming.size()) > MAX_EVENTS) {
                    pendingEventCount.addAndGet(-incoming.size());
                    throw new IOException("Companion output queue is full (64 messages); output delivery stopped");
                }
                if (!announced || !incoming.isEmpty()) {
                    main.post(() -> {
                        if (stopping) return;
                        if (!OverlayLifecycle.isCurrent(this, lifecycleGeneration)) {
                            stopRuntime();
                            stopSelf();
                            return;
                        }
                        if (!ready) {
                            try {
                                if (!Settings.canDrawOverlays(this))
                                    throw new IOException("Overlay access was revoked during authentication");
                                updateBounds();
                                if (stopping) return;
                                ready = true;
                                updateWindows();
                                if (stopping) return;
                                connection = "Connected · loading scripts…";
                                setState("Overlay active · KernelSU root approved");
                                // Already a foreground service: one lifecycle-only delivery
                                // enables sticky recovery after health has been established.
                                // https://developer.android.com/reference/android/content/Context#startService(android.content.Intent)
                                startService(new Intent(this, OverlayService.class).setAction(ACTION_SESSION_READY));
                                requestRefresh();
                                render();
                            } catch (Exception failure) {
                                failClosed("Cannot restore authenticated floating controls: " + safeMessage(failure));
                                return;
                            }
                        }
                        receiveEvents(incoming);
                    });
                    announced = true;
                }
                long delay = (expanded ? 2000 : 4000) - (SystemClock.elapsedRealtime() - began);
                if (delay > 0) Thread.sleep(delay);
            }
        } catch (Exception failure) {
            if (!stopping) failClosed("KernelSU root, daemon or overlay session unavailable: " + safeMessage(failure));
        } finally {
            lease.cancel();
            // Always on the lease worker, including when stop interrupts an in-flight su command.
            // Best effort only: unknown tokens and process death are bounded by the 15-second lease.
            Thread.interrupted();
            if (!token.isEmpty()) {
                RootClient closer = new RootClient();
                try { closer.closeOverlay(token); }
                catch (Exception ignored) { /* Daemon down/root revoked: lease expires without replay. */ }
                finally { closer.cancel(); }
            }
        }
    }

    private final Runnable watchdog = new Runnable() {
        @Override public void run() {
            if (stopping) return;
            if (!OverlayLifecycle.isCurrent(OverlayService.this, lifecycleGeneration)) {
                stopRuntime();
                stopSelf();
                return;
            }
            if (!Settings.canDrawOverlays(OverlayService.this)) {
                failClosed("Overlay access was revoked in Android Settings.");
                return;
            }
            if (ready && SystemClock.elapsedRealtime() - lastLeasePoll > 7000) {
                failClosed("Overlay session heartbeat stopped; floating controls were hidden.");
                return;
            }
            if (!stopping) main.postDelayed(this, 1000);
        }
    };

    private final Runnable refreshTick = new Runnable() {
        @Override public void run() {
            if (stopping) return;
            requestRefresh();
            main.postDelayed(this, expanded ? 2000 : 4000);
        }
    };

    private void requestRefresh() {
        if (stopping || !ready || !busyName.isEmpty() || refreshQueued || worker == null || worker.isShutdown()) return;
        refreshQueued = true;
        final long version = selectionVersion.get();
        final String requested = requestedSelection;
        worker.execute(() -> {
            try {
                JSONArray scripts = commands.listScripts();
                JSONArray reviews = commands.reviews();
                JSONObject mcp = commands.mcpStatus();
                String next = chooseScript(scripts, requested);
                if (version != selectionVersion.get() || stopping) return;
                if (!next.equals(consoleScript)) {
                    consoleScript = next;
                    cursor = 0;
                    runId = "";
                    consoleLoaded = false;
                    consoleReset = false;
                    consoleTrimmed = false;
                    consoleLost = 0;
                    lastConsoleError = "";
                    console.setLength(0);
                }
                String runState = "No scripts installed.";
                if (!next.isEmpty()) runState = appendConsole(commands.console(next, cursor, runId));
                final String text = console.toString();
                final String displayRun = runId; // Snapshot worker-owned identity with its output.
                final String state = runState;
                main.post(() -> {
                    if (stopping || version != selectionVersion.get()) return;
                    latestScripts = scripts;
                    latestReviews = reviews;
                    discovery.update(mcp);
                    selected = requestedSelection = next;
                    consoleText = text;
                    displayedRunId = displayRun;
                    consoleState = state;
                    refreshError = "";
                    connection = "Connected · " + scripts.length() + " script(s)";
                    setState(actionError.isEmpty() ? connection + " · KernelSU root approved" : "Action failed · " + actionError);
                    render();
                });
            } catch (RootClient.RequestException failure) {
                // Script removal/replacement can race the read-only list/console pair.
                // Lease polling independently detects daemon/root failure; never retry mutations.
                main.post(() -> {
                    if (stopping || version != selectionVersion.get()) return;
                    refreshError = "Refresh refused · " + safeMessage(failure);
                    consoleState = "Refresh failed · last successful output, if any.";
                    render();
                });
            } catch (Exception failure) {
                failClosed("KernelSU root or daemon unavailable: " + safeMessage(failure));
            } finally {
                main.post(() -> {
                    refreshQueued = false;
                    if (!stopping && version != selectionVersion.get()) requestRefresh();
                });
            }
        });
    }

    private String chooseScript(JSONArray scripts, String requested) throws Exception {
        String first = "", running = "";
        boolean found = false;
        for (int i = 0; i < scripts.length(); ++i) {
            JSONObject item = scripts.getJSONObject(i);
            String name = item.getString("name");
            if (!RootClient.validName(name)) throw new IOException("Daemon returned an invalid script id");
            if (first.isEmpty()) first = name;
            if (item.getBoolean("running") && running.isEmpty()) running = name;
            if (name.equals(requested)) found = true;
        }
        return found ? requested : running.isEmpty() ? first : running;
    }

    private String appendConsole(JSONObject response) throws Exception {
        String currentRun = response.getString("runId");
        long nextCursor = response.getLong("cursor");
        long lost = response.getLong("lost");
        JSONArray lines = response.getJSONArray("lines");
        if (nextCursor < 0 || lost < 0 || lines.length() > 256)
            throw new IOException("Daemon returned an invalid console cursor");
        if (response.getBoolean("reset") || !currentRun.equals(runId)) {
            console.setLength(0);
            consoleReset = consoleLoaded;
            consoleTrimmed = false;
            consoleLost = 0;
            if (consoleReset) append("[Console reset · run changed]\n");
            cursor = 0;
            lastConsoleError = "";
            runId = currentRun;
        }
        if (lost > 0) {
            consoleLost += Math.min(lost, Long.MAX_VALUE - consoleLost);
            append("[Lost " + lost + " earlier console line(s)]\n");
        }
        for (int i = 0; i < lines.length(); ++i) {
            JSONObject line = lines.getJSONObject(i);
            long sequence = line.getLong("seq");
            String text = line.getString("text");
            if (sequence > cursor) {
                append(text);
                append("\n");
                cursor = sequence;
            }
        }
        String error = response.getString("error");
        if (!error.isEmpty() && !error.equals(lastConsoleError)) append("ERROR: " + error + "\n");
        lastConsoleError = error;
        cursor = nextCursor;
        consoleLoaded = true;
        String state = !error.isEmpty() ? "Error · " + bounded(error, 4096) :
            response.getBoolean("running") ? "Running · live output" :
            currentRun.isEmpty() ? "Not run yet." : "Stopped · last run output";
        if (consoleReset) state += " · run reset";
        if (consoleLost > 0) state += " · " + consoleLost + " earlier line(s) lost";
        if (consoleTrimmed) state += " · UI tail limited to 32 Ki characters";
        return state;
    }

    private void append(String text) {
        if (text.length() >= MAX_CONSOLE_CHARS) {
            consoleTrimmed = true;
            console.setLength(0);
            int start = text.length() - MAX_CONSOLE_CHARS;
            if (Character.isLowSurrogate(text.charAt(start))) ++start;
            console.append(text, start, text.length());
            return;
        }
        int excess = console.length() + text.length() - MAX_CONSOLE_CHARS;
        if (excess > 0) {
            consoleTrimmed = true;
            int newline = console.indexOf("\n", excess);
            int cut = newline >= 0 ? newline + 1 : excess;
            if (cut < console.length() && Character.isLowSurrogate(console.charAt(cut))) ++cut;
            console.delete(0, cut);
        }
        console.append(text);
    }

    private void render() {
        if (!stopping && menu != null) {
            menu.renderReviews(latestReviews, ready && busyName.isEmpty());
            menu.render(latestScripts, selected, connection +
                (actionNotice.isEmpty() ? "" : " · " + actionNotice) +
                (discovery == null ? "" : "\n" + discovery.description()), consoleText, displayedRunId, consoleState,
                actionError.isEmpty() ? refreshError : refreshError.isEmpty() ? actionError : actionError + "\n" + refreshError,
                busyName, ready);
        }
    }

    private static ArrayList<OverlayEvent> parseEvents(JSONArray batch) throws Exception {
        if (batch.length() > MAX_EVENTS) throw new IOException("Daemon overlay batch exceeded 64 events");
        ArrayList<OverlayEvent> result = new ArrayList<>(batch.length());
        for (int i = 0; i < batch.length(); ++i) {
            JSONObject value = batch.getJSONObject(i);
            String script = value.getString("script"), kind = value.getString("kind");
            String title = value.getString("title"), body = value.getString("body");
            if (!RootClient.validName(script) || !(kind.equals("toast") || kind.equals("notify")) ||
                    !validText(title, 256) || !validText(body, 2048) || (kind.equals("toast") && !title.isEmpty()))
                throw new IOException("Daemon returned invalid overlay output");
            result.add(new OverlayEvent(script, kind, title, body));
        }
        return result;
    }

    private static boolean validText(String value, int maxBytes) {
        int bytes = 0;
        for (int i = 0; i < value.length(); ++i) {
            char c = value.charAt(i);
            if (c == 0) return false;
            if (Character.isHighSurrogate(c)) {
                if (++i >= value.length() || !Character.isLowSurrogate(value.charAt(i))) return false;
                bytes += 4;
            } else if (Character.isLowSurrogate(c)) return false;
            else bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
            if (bytes > maxBytes) return false;
        }
        return true;
    }

    private void receiveEvents(ArrayList<OverlayEvent> incoming) {
        events.addAll(incoming);
        if (!messageActive) showNextMessage();
    }

    private final Runnable nextMessage = () -> onDismissMessage();

    private void showNextMessage() {
        if (stopping || menu == null || messageActive || events.isEmpty()) return;
        OverlayEvent event = events.removeFirst();
        String heading = event.kind.equals("notify") ? "Notification" : "Toast";
        if (event.kind.equals("notify") && !postScriptNotification(event))
            heading = "Notification blocked by Android · shown here";
        String output = heading + " · " + event.script + "\n" +
            (event.title.isEmpty() ? "" : event.title + "\n") +
            (event.body.isEmpty() ? "(empty message)" : event.body);
        // Visible even with the controls collapsed. Unlike background text Toasts, this output
        // is not subject to Android's two-line/rate limits:
        // https://developer.android.com/guide/topics/ui/notifiers/toasts
        messageActive = true;
        menu.showMessage(output);
        updateBounds();
        main.postDelayed(nextMessage, 6000);
    }

    private boolean postScriptNotification(OverlayEvent event) {
        NotificationManager manager = getSystemService(NotificationManager.class);
        NotificationChannel channel = manager.getNotificationChannel(EVENTS_CHANNEL);
        if (!manager.areNotificationsEnabled() || channel == null ||
                channel.getImportance() == NotificationManager.IMPORTANCE_NONE) return false;
        try {
            Notification notification = new Notification.Builder(this, EVENTS_CHANNEL)
                .setSmallIcon(android.R.drawable.ic_dialog_info)
                .setContentTitle(event.script + (event.title.isEmpty() ? "" : " · " + event.title))
                .setContentText(event.body)
                .setSubText("MemoryKSU script: " + event.script)
                .setStyle(new Notification.BigTextStyle().bigText(event.body))
                .setContentIntent(openActivity())
                .setAutoCancel(true)
                .setTimeoutAfter(60000)
                .build();
            manager.notify(EVENT_NOTIFICATION_BASE + notificationSequence, notification);
            notificationSequence = (notificationSequence + 1) % EVENT_NOTIFICATION_COUNT;
            return true;
        } catch (SecurityException denied) {
            return false; // Permission can change between the public permission check and notify().
        }
    }

    private WindowManager.LayoutParams createLayout(String title) {
        WindowManager.LayoutParams value = new WindowManager.LayoutParams(1, 1,
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL,
            PixelFormat.TRANSLUCENT);
        value.gravity = Gravity.TOP | Gravity.LEFT;
        value.setTitle(title);
        value.setFitInsetsTypes(safeInsetTypes());
        value.setFitInsetsIgnoringVisibility(true);
        value.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_NEVER;
        return value;
    }

    private final Runnable boundsUpdate = () -> {
        boundsQueued = false;
        updateBounds();
    };

    private void scheduleBounds() {
        if (stopping || menu == null || boundsQueued) return;
        boundsQueued = true;
        main.post(boundsUpdate);
    }

    private void updateBounds() {
        if (stopping || menu == null || windowManager == null) return;
        try {
            // Subtract exactly the insets fitted by both windows, once. Coordinates below
            // are relative to that fitted frame; there is no duplicate child inset padding.
            // https://developer.android.com/reference/android/view/WindowManager#getCurrentWindowMetrics()
            WindowMetrics metrics = windowManager.getCurrentWindowMetrics();
            Insets safe = metrics.getWindowInsets().getInsetsIgnoringVisibility(safeInsetTypes());
            availableWidth = Math.max(1, metrics.getBounds().width() - safe.left - safe.right);
            availableHeight = Math.max(1, metrics.getBounds().height() - safe.top - safe.bottom);
            geometry.setViewport(availableWidth, availableHeight, overlayContext.getResources().getDisplayMetrics().density);
            int messageHeight = messageActive && !expanded
                ? menu.messageHeight(Math.min(dp(320), availableWidth)) : 0;
            geometry.setContent(expanded, messageActive, messageHeight);
            updateWindows();
        } catch (RuntimeException failure) {
            failClosed("Android overlay geometry/window unavailable: " + safeMessage(failure));
        }
    }

    private void updateWindows() {
        if (stopping || !ready || menu == null) return;
        try {
            boolean changed = applyRect(bubbleLayout, geometry.bubble);
            if (!bubbleAttached) {
                windowManager.addView(menu.bubble, bubbleLayout);
                bubbleAttached = true;
            } else if (changed) windowManager.updateViewLayout(menu.bubble, bubbleLayout);
            if (geometry.contentVisible) {
                menu.setContentSize(geometry.content.width, geometry.content.height);
                changed = applyRect(contentLayout, geometry.content);
                if (!contentAttached) {
                    windowManager.addView(menu.contentRoot, contentLayout);
                    contentAttached = true;
                } else if (changed) windowManager.updateViewLayout(menu.contentRoot, contentLayout);
            } else if (contentAttached) {
                windowManager.removeView(menu.contentRoot);
                contentAttached = false;
            }
        } catch (RuntimeException failure) {
            failClosed("Android removed/refused an overlay window: " + safeMessage(failure));
        }
    }

    private static boolean applyRect(WindowManager.LayoutParams layout, OverlayGeometry.Rect rect) {
        if (layout.x == rect.left && layout.y == rect.top && layout.width == rect.width && layout.height == rect.height)
            return false;
        layout.x = rect.left; layout.y = rect.top; layout.width = rect.width; layout.height = rect.height;
        return true;
    }

    private static int safeInsetTypes() {
        return WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.systemGestures();
    }

    private void failClosed(String message) {
        if (!shutdown.compareAndSet(false, true)) return;
        stopping = true; // Immediately rejects queued work and stale callbacks on every thread.
        terminalError = true;
        String persistenceFailure = OverlayLifecycle.disableIfCurrent(this, lifecycleGeneration);
        if (persistenceFailure != null) {
            lastState = "Error · " + message + " Recovery disabled; open MemoryKSU and press Start explicitly." +
                (persistenceFailure.isEmpty() ? "" : " " + persistenceFailure);
            MainActivity.publishState(lastState);
        }
        if (commands != null) commands.cancel();
        if (lease != null) lease.cancel();
        main.post(() -> {
            stopRuntime();
            stopSelf();
        });
    }

    private void stopRuntime() {
        if (runtimeStopped) {
            // A queued startForegroundService can arrive while a prior stop is awaiting
            // destruction. Its brief promotion must be removed even after runtime cleanup.
            stopForeground(STOP_FOREGROUND_REMOVE);
            foreground = false;
            return;
        }
        runtimeStopped = true;
        stopping = true;
        shutdown.set(true);
        ready = false;
        main.removeCallbacksAndMessages(null);
        if (discovery != null) discovery.close();
        if (commands != null) commands.cancel();
        if (lease != null) lease.cancel();
        if (worker != null) worker.shutdownNow();
        if (leaseWorker != null) leaseWorker.shutdownNow();
        events.clear();
        pendingEventCount.set(0);
        // Window add/update/remove and every View change are exclusively on the main thread.
        if (menu != null && windowManager != null) {
            // Attempt both independently, including a partially attached pair after add failure.
            if (contentAttached || menu.contentRoot.getParent() != null) {
                try { windowManager.removeView(menu.contentRoot); }
                catch (RuntimeException ignored) { /* App-op revocation may already have removed it. */ }
            }
            if (bubbleAttached || menu.bubble.getParent() != null) {
                try { windowManager.removeView(menu.bubble); }
                catch (RuntimeException ignored) { /* Continue teardown even if the other remove failed. */ }
            }
            contentAttached = bubbleAttached = false;
        }
        menu = null;
        NotificationManager manager = getSystemService(NotificationManager.class);
        for (int i = 0; i < EVENT_NOTIFICATION_COUNT; ++i) manager.cancel(EVENT_NOTIFICATION_BASE + i);
        stopForeground(STOP_FOREGROUND_REMOVE);
        foreground = false;
        // Android teardown is not a user Stop; preserve the saved opt-in on OS destruction.
        if (!terminalError) setState(OverlayLifecycle.enabled(this)
            ? "Overlay service stopped by Android · recovery remains enabled; press Start if controls do not return"
            : "Overlay service: stopped · automatic recovery disabled");
    }

    private void startForegroundNotification() {
        // User-enabled controls are specialUse, with their concrete subtype in the manifest.
        // Recovery uses only Android's documented lifecycle/exemptions, never a permission grant.
        // https://developer.android.com/develop/background-work/services/fgs/service-types#special-use
        // https://developer.android.com/develop/ui/views/notifications/channels
        NotificationManager manager = getSystemService(NotificationManager.class);
        for (int i = 0; i < EVENT_NOTIFICATION_COUNT; ++i) manager.cancel(EVENT_NOTIFICATION_BASE + i);
        NotificationChannel controls = new NotificationChannel(CHANNEL_ID, "Floating script controls",
            NotificationManager.IMPORTANCE_LOW);
        controls.setDescription("Active while your user-enabled floating controls are starting, running or recovering.");
        manager.createNotificationChannel(controls);
        NotificationChannel output = new NotificationChannel(EVENTS_CHANNEL, "Script notifications",
            NotificationManager.IMPORTANCE_DEFAULT);
        output.setDescription("Script-attributed notifications; also visibly shown in the overlay.");
        manager.createNotificationChannel(output);
        Intent stop = new Intent(this, OverlayService.class).setAction(ACTION_STOP);
        PendingIntent stopPending = PendingIntent.getService(this, 1, stop,
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        Notification notification = new Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_dialog_info)
            .setContentTitle("MemoryKSU floating controls")
            .setContentText("User-enabled controls. Stop hides the overlay, closes its session and disables recovery.")
            .setContentIntent(openActivity())
            .setCategory(Notification.CATEGORY_SERVICE)
            .setOngoing(true)
            .addAction(android.R.drawable.ic_menu_close_clear_cancel, "Stop", stopPending)
            .build();
        if (Build.VERSION.SDK_INT >= 34)
            startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(NOTIFICATION_ID, notification);
    }

    private PendingIntent openActivity() {
        Intent open = new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        return PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    static void setState(String value) {
        lastState = value;
        MainActivity.publishState(value);
    }

    private static Thread thread(Runnable task, String name) {
        Thread thread = new Thread(task, name);
        thread.setDaemon(true);
        return thread;
    }

    private int dp(int value) {
        Context context = overlayContext == null ? this : overlayContext;
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    private static String bounded(String value, int max) {
        if (value.length() <= max) return value;
        int end = Character.isHighSurrogate(value.charAt(max - 1)) ? max - 1 : max;
        return value.substring(0, end) + "…";
    }

    private static String safeMessage(Exception error) {
        String message = error.getMessage();
        return bounded(message == null || message.trim().isEmpty() ? error.getClass().getSimpleName() : message, 240);
    }

    private static final class OverlayEvent {
        final String script, kind, title, body;
        OverlayEvent(String script, String kind, String title, String body) {
            this.script = script;
            this.kind = kind;
            this.title = title;
            this.body = body;
        }
    }
}
