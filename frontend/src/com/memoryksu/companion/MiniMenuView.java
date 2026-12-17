package com.memoryksu.companion;

import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;

/** Views and callbacks are confined to the main thread. Window ownership stays in the service. */
final class MiniMenuView {
    interface Actions {
        void onSelect(String name);
        void onToggle(String name, boolean start);
        void onClose();
        void onExpandedChanged();
        void onDrag(int dx, int dy);
        void onDismissMessage();
        void onReview(String id, String revision, int capabilities, String[] packages, boolean approve);
    }

    private static final int BG = 0xff101715, SURFACE = 0xff192321, CARD = 0xff202d29;
    private static final int FG = 0xffeef6f3, MUTED = 0xffa9b8b2, ACCENT = 0xff8ee6cb;
    private static final int ERROR = 0xffff9c91;
    private final Context context;
    private final Actions actions;
    final LinearLayout root;
    final Button bubble;
    private final BoundedScrollView panel;
    private final BoundedScrollView message;
    private final TextView messageText;
    private final TextView status;
    private final TextView actionError;
    private final TextView consoleTitle;
    private final TextView consoleText;
    private final TextView consoleState;
    private final ScrollView consoleScroll;
    private final LinearLayout scripts;
    private final LinearLayout reviews;
    private String reviewKey = "";
    private final ArrayList<View> reviewControls = new ArrayList<>();
    private boolean expanded;
    private String selected = "";
    private String rowsKey = "";
    private String consoleValue = "";
    private int viewportWidth;
    private int viewportHeight;

    MiniMenuView(Context context, Actions actions) {
        this.context = context;
        this.actions = actions;
        root = new LinearLayout(context);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.RIGHT);
        root.setLayoutDirection(View.LAYOUT_DIRECTION_LTR);

        message = new BoundedScrollView(context);
        message.setBackground(shape(SURFACE, dp(14), ACCENT));
        LinearLayout messageContent = new LinearLayout(context);
        messageContent.setOrientation(LinearLayout.VERTICAL);
        messageContent.setPadding(dp(10), 0, dp(10), dp(10));
        Button dismiss = button("Script output · dismiss", ACCENT);
        dismiss.setOnClickListener(view -> actions.onDismissMessage());
        messageContent.addView(dismiss, matchWrap());
        messageText = text("", 13, FG);
        messageText.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        messageContent.addView(messageText, matchWrap());
        message.addView(messageContent);
        message.setVisibility(View.GONE);
        root.addView(message, matchWrap());

        panel = new BoundedScrollView(context);
        panel.setVisibility(View.GONE);
        panel.setBackground(shape(SURFACE, dp(18), 0xff33463f));
        LinearLayout content = new LinearLayout(context);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(12), dp(8), dp(12), dp(12));
        panel.addView(content);
        LinearLayout heading = new LinearLayout(context);
        heading.setGravity(Gravity.CENTER_VERTICAL);
        TextView brand = text("MemoryKSU", 17, FG);
        brand.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        heading.addView(brand, new LinearLayout.LayoutParams(0, dp(48), 1f));
        Button collapse = button("×", MUTED);
        collapse.setContentDescription("Collapse floating menu");
        collapse.setOnClickListener(view -> setExpanded(false));
        heading.addView(collapse, new LinearLayout.LayoutParams(dp(48), dp(48)));
        content.addView(heading, matchWrap());
        status = text("Checking daemon…", 12, MUTED);
        content.addView(status, matchWrap());
        actionError = text("", 13, ERROR);
        actionError.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        actionError.setVisibility(View.GONE);
        content.addView(actionError, matchWrap());
        reviews = new LinearLayout(context);
        reviews.setOrientation(LinearLayout.VERTICAL);
        content.addView(reviews, matchWrap());
        scripts = new LinearLayout(context);
        scripts.setOrientation(LinearLayout.VERTICAL);
        content.addView(scripts, matchWrap());
        consoleTitle = text("Console", 15, ACCENT);
        consoleTitle.setPadding(0, dp(12), 0, dp(5));
        content.addView(consoleTitle, matchWrap());
        consoleState = text("Waiting for daemon.", 12, MUTED);
        content.addView(consoleState, matchWrap());
        consoleText = text("No output yet.", 12, FG);
        consoleText.setTypeface(Typeface.MONOSPACE);
        consoleText.setPadding(dp(8), dp(8), dp(8), dp(8));
        consoleScroll = new ScrollView(context);
        consoleScroll.setBackground(shape(BG, dp(9), 0xff2e3d38));
        consoleScroll.addView(consoleText);
        content.addView(consoleScroll, new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, dp(180)));
        Button stop = button("Stop floating button", MUTED);
        stop.setOnClickListener(view -> actions.onClose());
        content.addView(stop, matchWrap());
        LinearLayout.LayoutParams panelParams = matchWrap();
        panelParams.topMargin = dp(6);
        root.addView(panel, panelParams);

        bubble = button("MK", BG);
        bubble.setTextSize(16);
        bubble.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        bubble.setPadding(0, 0, 0, 0);
        bubble.setMinWidth(0);
        bubble.setMinHeight(0);
        bubble.setGravity(Gravity.CENTER);
        bubble.setBackground(shape(ACCENT, dp(30), 0xffb3f2dd));
        bubble.setContentDescription("MemoryKSU floating button. Tap to open script controls; drag to move.");
        bubble.setOnClickListener(view -> setExpanded(!expanded));
        LinearLayout.LayoutParams bubbleParams = new LinearLayout.LayoutParams(dp(56), dp(56));
        bubbleParams.topMargin = dp(6);
        root.addView(bubble, bubbleParams);
        installDragGesture();
    }

    boolean isExpanded() { return expanded; }

    void setExpanded(boolean value) {
        if (expanded == value) return;
        expanded = value;
        panel.setVisibility(value ? View.VISIBLE : View.GONE);
        bubble.setContentDescription(value ? "Collapse MemoryKSU floating menu; drag to move." :
            "MemoryKSU floating button. Tap to open script controls; drag to move.");
        setViewport(viewportWidth, viewportHeight);
        actions.onExpandedChanged();
    }

    void setViewport(int width, int height) {
        viewportWidth = Math.max(1, width);
        viewportHeight = Math.max(1, height);
        int cardWidth = Math.min(dp(330), viewportWidth);
        setWidth(panel, cardWidth);
        setWidth(message, cardWidth);
        int room = Math.max(1, viewportHeight - dp(68));
        int messageRoom = message.getVisibility() == View.VISIBLE ? Math.min(dp(210), room / 2) : 0;
        message.setLimit(Math.max(1, messageRoom));
        panel.setLimit(Math.max(1, room - messageRoom));
    }

    void render(JSONArray items, String selectedName, String connection, String console,
                String runState, String error, String busyName, boolean ready) {
        selected = selectedName;
        status.setText(busyName.isEmpty() ? connection : "Changing " + busyName + "…");
        status.setTextColor(ready ? ACCENT : MUTED);
        actionError.setText(error);
        actionError.setVisibility(error.isEmpty() ? View.GONE : View.VISIBLE);
        consoleTitle.setText(selected.isEmpty() ? "Console" : "Console · " + selected);
        consoleState.setText(runState);
        String nextConsole = console.isEmpty() ? "No output yet." : console;
        if (!consoleValue.equals(nextConsole)) {
            boolean nearBottom = consoleScroll.getScrollY() + consoleScroll.getHeight() >= consoleText.getHeight() - dp(32);
            consoleValue = nextConsole;
            consoleText.setText(nextConsole);
            if (nearBottom) consoleScroll.post(() -> consoleScroll.fullScroll(View.FOCUS_DOWN));
        }

        // Stable polls must not recreate controls, lose scroll position or move accessibility focus.
        String key = items.toString() + "\n" + selected + "\n" + busyName + "\n" + ready;
        if (key.equals(rowsKey)) return;
        rowsKey = key;
        scripts.removeAllViews();
        TextView title = text("Installed scripts", 14, FG);
        title.setPadding(0, dp(12), 0, dp(4));
        scripts.addView(title, matchWrap());
        if (items.length() == 0) {
            scripts.addView(text("No scripts installed. Add scripts and approve grants in the WebUI.", 12, MUTED), matchWrap());
        } else {
            for (int i = 0; i < items.length(); ++i) {
                JSONObject item = items.optJSONObject(i);
                if (item != null) appendScript(item, ready && busyName.isEmpty());
            }
        }
    }

    void renderReviews(JSONArray pending, boolean interactive) {
        JSONObject review = pending.optJSONObject(0);
        String key = review == null ? "" : review.optString("id") + "\n" + review.optString("revision");
        if (key.equals(reviewKey)) {
            for (View control : reviewControls) control.setEnabled(interactive);
            return;
        }
        reviewKey = key;
        reviewControls.clear();
        reviews.removeAllViews();
        if (review == null) return;
        setExpanded(true);
        reviews.addView(text("Pending review · " + pending.length() + " request(s)", 16, ACCENT), matchWrap());
        reviews.addView(text(review.optString("name"), 17, FG), matchWrap());
        reviews.addView(text(review.optString("description"), 13, MUTED), matchWrap());
        reviews.addView(text("Revision: " + review.optString("revision"), 11, MUTED), matchWrap());
        reviews.addView(text("Runtime: " + review.optInt("runtimeSeconds") +
            " seconds. Only an explicitly granted time-unlimited permission removes the cap.", 13, FG), matchWrap());
        reviews.addView(text("Review every request and the complete source below. Unchecked = denied. " +
            "Approval does not enable or run scripts; enable/run separately in WebUI Scripts. " +
            "WebUI may show the same request; a stale revision is rejected.", 13, ACCENT), matchWrap());
        ArrayList<CheckBox> checks = new ArrayList<>();
        ArrayList<Integer> bits = new ArrayList<>();
        ArrayList<String> targets = new ArrayList<>();
        JSONArray packages = review.optJSONArray("targets");
        if (packages == null || packages.length() == 0)
            reviews.addView(text("No target packages requested.", 12, MUTED), matchWrap());
        if (packages != null) for (int i = 0; i < packages.length(); ++i) {
            JSONObject target = packages.optJSONObject(i);
            if (target == null) continue;
            String name = target.optString("package");
            reviews.addView(text(name, 14, FG), matchWrap());
            int requested = target.optInt("requested"), granted = target.optInt("granted");
            for (int bit = 1; bit <= 2; bit <<= 1) if ((requested & bit) != 0) {
                CheckBox check = reviewCheck((bit == 1 ? "Read RAM" : "Write RAM") +
                    " · requested" + ((granted & bit) != 0 ? " · previously granted" : ""), interactive);
                checks.add(check); bits.add(bit); targets.add(name);
            }
            if (requested == 0) reviews.addView(text("No memory permissions requested.", 12, MUTED), matchWrap());
        }
        String[] names = {"logs · Console output", "overlay · Overlay output", "sandbox-io · Own sandbox files",
            "time-unlimited · Unlimited runtime until stopped", "mcp-run · Allow agent-triggered runs"};
        int capabilities = review.optInt("capabilitiesRequested");
        if (capabilities == 0) reviews.addView(text("No capabilities requested.", 12, MUTED), matchWrap());
        for (int i = 0; i < names.length; ++i) if ((capabilities & (1 << i)) != 0) {
            checks.add(reviewCheck(names[i], interactive)); bits.add(1 << i); targets.add("");
        }
        reviewText("Complete manifest", review.optString("manifest"));
        reviewText("Complete source", review.optString("source"));
        reviewText("Update diff (bounded by daemon)", review.optString("diff", "New submission."));
        final String id = review.optString("id"), revision = review.optString("revision");
        Button reject = button("Reject submission", ERROR);
        reject.setOnClickListener(view -> actions.onReview(id, revision, 0, new String[0], false));
        Button approve = button("Approve selected requests", ACCENT);
        approve.setOnClickListener(view -> {
            int mask = 0;
            java.util.LinkedHashMap<String, Integer> grants = new java.util.LinkedHashMap<>();
            if (packages != null) for (int i = 0; i < packages.length(); ++i) {
                JSONObject target = packages.optJSONObject(i);
                if (target != null) grants.put(target.optString("package"), 0);
            }
            for (int i = 0; i < checks.size(); ++i) {
                if (!checks.get(i).isChecked()) continue;
                String name = targets.get(i);
                if (name.isEmpty()) mask |= bits.get(i);
                else grants.put(name, grants.get(name) | bits.get(i));
            }
            String[] arguments = new String[grants.size()];
            int index = 0;
            for (java.util.Map.Entry<String, Integer> entry : grants.entrySet())
                arguments[index++] = entry.getKey() + "=" + entry.getValue();
            actions.onReview(id, revision, mask, arguments, true);
        });
        for (Button control : new Button[]{reject, approve}) {
            control.setEnabled(interactive); reviewControls.add(control); reviews.addView(control, matchWrap());
        }
    }

    private CheckBox reviewCheck(String label, boolean interactive) {
        CheckBox check = new CheckBox(context);
        check.setText(label);
        check.setTextColor(FG);
        check.setButtonTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        check.setMinHeight(dp(48));
        check.setEnabled(interactive);
        reviewControls.add(check);
        reviews.addView(check, matchWrap());
        return check;
    }

    private void reviewText(String label, String value) {
        reviews.addView(text(label, 14, ACCENT), matchWrap());
        TextView source = text(value.isEmpty() ? "(empty)" : value, 12, FG);
        source.setTypeface(Typeface.MONOSPACE);
        source.setTextIsSelectable(true);
        reviews.addView(source, matchWrap());
    }

    void showMessage(String value) {
        messageText.setText(value);
        message.setVisibility(View.VISIBLE);
        message.scrollTo(0, 0);
        setViewport(viewportWidth, viewportHeight);
    }

    void hideMessage() {
        message.setVisibility(View.GONE);
        messageText.setText("");
        setViewport(viewportWidth, viewportHeight);
    }

    private void appendScript(JSONObject script, boolean interactive) {
        String name = script.optString("name", "");
        boolean running = script.optBoolean("running");
        boolean enabled = script.optBoolean("enabled");
        boolean on = running || enabled;
        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(8), dp(6), dp(8), dp(8));
        card.setBackground(shape(CARD, dp(11), selected.equals(name) ? ACCENT : 0xff35463f));
        LinearLayout.LayoutParams cardLayout = matchWrap();
        cardLayout.topMargin = dp(7);
        scripts.addView(card, cardLayout);
        Button label = button(name, selected.equals(name) ? ACCENT : FG);
        label.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        label.setSingleLine(true);
        label.setEllipsize(android.text.TextUtils.TruncateAt.END);
        label.setContentDescription("Select " + name + " console");
        label.setOnClickListener(view -> actions.onSelect(name));
        card.addView(label, matchWrap());
        TextView budget = text(script.optBoolean("unlimited")
            ? "∞ UNLIMITED · GRANTED" : script.optInt("runtimeSeconds", 30) + "s runtime budget",
            13, script.optBoolean("unlimited") ? 0xffffd18c : MUTED);
        budget.setTypeface(Typeface.DEFAULT, script.optBoolean("unlimited") ? Typeface.BOLD : Typeface.NORMAL);
        card.addView(budget, matchWrap());
        Switch toggle = new Switch(context);
        toggle.setText(running ? "Running" : enabled ? "Enabled · idle" : "Disabled");
        toggle.setTextColor(on ? ACCENT : MUTED);
        toggle.setMinHeight(dp(48));
        toggle.setContentDescription((on ? "Stop and disable " : "Enable and run ") + name);
        toggle.setChecked(on);
        toggle.setEnabled(interactive);
        toggle.setOnCheckedChangeListener((button, checked) -> actions.onToggle(name, checked));
        card.addView(toggle, matchWrap());
        if (enabled && !running) {
            Button run = button("Run again", ACCENT);
            run.setEnabled(interactive);
            run.setOnClickListener(view -> actions.onToggle(name, true));
            card.addView(run, matchWrap());
        }
        TextView description = text(script.optString("description", ""), 11, MUTED);
        description.setMaxLines(2);
        description.setEllipsize(android.text.TextUtils.TruncateAt.END);
        card.addView(description, matchWrap());
        JSONArray targets = script.optJSONArray("targets");
        if (targets == null || targets.length() == 0) {
            card.addView(text("Read —   Write — · no memory targets", 11, MUTED), matchWrap());
        } else {
            for (int i = 0; i < targets.length(); ++i) {
                JSONObject target = targets.optJSONObject(i);
                if (target == null) continue;
                int effective = target.optInt("granted") & target.optInt("requested");
                String badge = target.optString("package") + "\nRead " + ((effective & 1) != 0 ? "✓" : "—") +
                    " · Write " + ((effective & 2) != 0 ? "✓" : "—");
                card.addView(text(badge, 11, effective != 0 ? ACCENT : MUTED), matchWrap());
            }
        }
        if ((script.optInt("capabilitiesRequested") & 2) != 0) {
            boolean granted = (script.optInt("capabilitiesGranted") & 2) != 0;
            card.addView(text("Overlay output " + (granted ? "approved" : "denied"), 11,
                granted ? ACCENT : MUTED), matchWrap());
        }
    }

    private void installDragGesture() {
        final float[] down = new float[2];
        final float[] last = new float[2];
        final boolean[] dragging = new boolean[1];
        final int slop = ViewConfiguration.get(context).getScaledTouchSlop();
        bubble.setOnTouchListener((view, event) -> {
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    down[0] = last[0] = event.getRawX();
                    down[1] = last[1] = event.getRawY();
                    dragging[0] = false;
                    bubble.setPressed(true);
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (Math.abs(event.getRawX() - down[0]) + Math.abs(event.getRawY() - down[1]) > slop)
                        dragging[0] = true;
                    if (dragging[0]) {
                        actions.onDrag(Math.round(event.getRawX() - last[0]), Math.round(event.getRawY() - last[1]));
                        last[0] = event.getRawX();
                        last[1] = event.getRawY();
                        bubble.setPressed(false);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                    bubble.setPressed(false);
                    if (!dragging[0]) bubble.performClick(); // Also supports accessibility/keyboard clicks.
                    return true;
                case MotionEvent.ACTION_CANCEL:
                    bubble.setPressed(false);
                    return true;
                default:
                    return false;
            }
        });
    }

    private void setWidth(View view, int width) {
        LinearLayout.LayoutParams params = (LinearLayout.LayoutParams) view.getLayoutParams();
        if (params.width != width) {
            params.width = width;
            view.setLayoutParams(params);
        }
    }

    private Button button(String value, int color) {
        Button view = new Button(context);
        view.setText(value);
        view.setAllCaps(false);
        view.setTextColor(color);
        view.setTextSize(13);
        view.setMinHeight(dp(48));
        view.setBackground(shape(CARD, dp(9), 0xff35463f));
        return view;
    }

    private TextView text(String value, int size, int color) {
        TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(size);
        view.setTextColor(color);
        return view;
    }

    private GradientDrawable shape(int color, int radius, int stroke) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(color);
        drawable.setCornerRadius(radius);
        drawable.setStroke(dp(1), stroke);
        return drawable;
    }

    private int dp(int value) { return Math.round(value * context.getResources().getDisplayMetrics().density); }
    private LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
    }

    private static final class BoundedScrollView extends ScrollView {
        private int limit = 1;
        BoundedScrollView(Context context) { super(context); }
        void setLimit(int value) {
            if (limit == value) return;
            limit = value;
            requestLayout();
        }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int height = View.MeasureSpec.getMode(heightSpec) == View.MeasureSpec.UNSPECIFIED
                ? limit : Math.min(limit, View.MeasureSpec.getSize(heightSpec));
            super.onMeasure(widthSpec, View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.AT_MOST));
        }
    }
}
