package com.memoryksu.companion;

import android.content.Context;
import android.graphics.Typeface;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.AdapterView;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.Switch;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.HashSet;
import static com.memoryksu.companion.CompanionStyle.*;

/** Main-thread views only. The service owns both tightly bounded overlay windows. */
final class MiniMenuView {
    enum Tab { SCRIPTS, CONSOLE, REVIEWS }
    interface Actions {
        void onSelect(String name);
        void onToggle(String name, boolean start);
        void onClose();
        void onExpandedChanged();
        void onPanelDrag(int dx, int dy);
        void onBubbleDrag(int dx, int dy);
        void onBubbleDragEnd(boolean cancelled);
        void onResize(int dw, int dh);
        void onResetSize();
        void onDismissMessage();
        void onReview(String id, String revision, int capabilities, String[] packages, boolean approve);
    }

    private final Context context;
    private final CompanionStyle style;
    private final Actions actions;
    final FrameLayout contentRoot;
    final Button bubble;
    private final LinearLayout panel, scripts, reviews, reviewFooter, messageSlot;
    private final FrameLayout tabs;
    private final View[] bodies = new View[3];
    private final Button[] navigation = new Button[3];
    private final LimitedScrollView message, statusScroll;
    private final TextView messageText, status, statusDetail, actionError, consoleText, consoleState;
    private final ConsoleScrollView consoleScroll;
    private final ScrollView scriptsScroll, reviewScroll;
    private final Spinner selector;
    private final ArrayList<String> ids = new ArrayList<>();
    private final ArrayAdapter<String> selectorAdapter;
    private final LinkedHashMap<String, ScriptRow> rows = new LinkedHashMap<>();
    private final ArrayList<View> reviewControls = new ArrayList<>();
    private final TextView emptyScripts;
    private Button reject, approve;
    private boolean expanded, messageVisible, consoleLatest, statusOpen;
    private Tab tab = Tab.SCRIPTS;
    private String selected = "", consoleRun = "", consoleValue = "", reviewKey = "", idsKey = "";
    private int pendingCount;
    private long consoleGeneration;

    MiniMenuView(Context context, Actions actions) {
        this.context = context;
        this.actions = actions;
        style = new CompanionStyle(context);
        contentRoot = new FrameLayout(context);
        contentRoot.setLayoutDirection(View.LAYOUT_DIRECTION_LTR);
        panel = column();
        panel.setPadding(style.dp(12), style.dp(8), style.dp(12), style.dp(8));
        panel.setBackground(style.round(SURFACE, 16, BORDER));
        contentRoot.addView(panel, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout header = new LinearLayout(context);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView heading = style.text("MemoryKSU", 16, FG);
        heading.setGravity(Gravity.CENTER_VERTICAL);
        heading.setMinHeight(style.dp(48));
        heading.setContentDescription("MemoryKSU. Drag to move panel.");
        heading.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        header.addView(heading, new LinearLayout.LayoutParams(0, -2, 1));
        installGesture(heading, 0);
        Button stop = secondary("Stop overlay", ERROR);
        stop.setTextSize(12);
        stop.setPadding(style.dp(4), 0, style.dp(4), 0);
        stop.setOnClickListener(v -> actions.onClose());
        Button collapse = secondary("Collapse", MUTED);
        collapse.setTextSize(12);
        collapse.setPadding(style.dp(4), 0, style.dp(4), 0);
        collapse.setOnClickListener(v -> setExpanded(false));
        header.addView(stop, new LinearLayout.LayoutParams(style.dp(68), -2));
        header.addView(collapse, new LinearLayout.LayoutParams(style.dp(64), -2));
        panel.addView(header, matchWrap());
        LinearLayout connectionRow = new LinearLayout(context);
        connectionRow.setGravity(Gravity.CENTER_VERTICAL);
        status = style.text("Checking daemon…", 12, MUTED);
        status.setSingleLine(true);
        status.setEllipsize(android.text.TextUtils.TruncateAt.END);
        connectionRow.addView(status, new LinearLayout.LayoutParams(0, -2, 1));
        Button statusToggle = secondary("Status", MUTED);
        connectionRow.addView(statusToggle, new LinearLayout.LayoutParams(-2, -2));
        panel.addView(connectionRow, matchWrap());
        statusDetail = style.text("", 12, MUTED);
        statusScroll = new LimitedScrollView(context);
        statusScroll.setLimit(style.dp(80));
        LinearLayout connectionDetail = column();
        statusDetail.setVisibility(View.GONE);
        connectionDetail.addView(statusDetail, matchWrap());
        actionError = style.text("", 13, ERROR);
        actionError.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        actionError.setVisibility(View.GONE);
        connectionDetail.addView(actionError, matchWrap());
        statusScroll.addView(connectionDetail);
        statusScroll.setVisibility(View.GONE);
        statusToggle.setOnClickListener(v -> {
            statusOpen = !statusOpen;
            statusDetail.setVisibility(statusOpen ? View.VISIBLE : View.GONE);
            statusScroll.setVisibility(statusOpen || actionError.getVisibility() == View.VISIBLE ? View.VISIBLE : View.GONE);
            statusToggle.setText(statusOpen ? "Hide status" : "Status");
        });

        message = new LimitedScrollView(context);
        message.setBackground(style.round(RAISED, 16, BORDER));
        LinearLayout messageContent = column();
        messageContent.setPadding(style.dp(12), 0, style.dp(12), style.dp(12));
        Button dismiss = secondary("Script output · dismiss", ACCENT);
        dismiss.setOnClickListener(v -> actions.onDismissMessage());
        messageContent.addView(dismiss, matchWrap());
        messageText = style.text("", 13, FG);
        messageText.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        messageContent.addView(messageText, matchWrap());
        message.addView(messageContent);
        messageSlot = column();
        // The banner occupies at most one quarter of the available tab body, never chrome.
        LinearLayout body = new LinearLayout(context) {
            @Override protected void onMeasure(int ws, int hs) {
                int height = View.MeasureSpec.getSize(hs);
                // Review decisions have priority over verbose status and transient output.
                int room = tab == Tab.REVIEWS ? Math.max(0, height - style.dp(96)) : height;
                int cap = Math.min(height / 4, room / 2);
                message.setLimit(cap);
                statusScroll.setLimit(Math.min(style.dp(80), cap));
                super.onMeasure(ws, hs);
            }
        };
        body.setOrientation(LinearLayout.VERTICAL);
        body.addView(statusScroll, matchWrap());
        body.addView(messageSlot, matchWrap());
        tabs = new FrameLayout(context);
        body.addView(tabs, new LinearLayout.LayoutParams(-1, 0, 1));
        panel.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));

        scripts = column();
        scriptsScroll = scroll(scripts);
        bodies[0] = scriptsScroll;
        emptyScripts = style.text("No scripts installed. Add scripts and approve grants in the WebUI.", 13, MUTED);
        scripts.addView(emptyScripts, matchWrap());

        LinearLayout console = column();
        LinearLayout scriptChoice = new LinearLayout(context);
        scriptChoice.setGravity(Gravity.CENTER_VERTICAL);
        TextView scriptLabel = style.text("Script", 13, MUTED);
        scriptChoice.addView(scriptLabel, new LinearLayout.LayoutParams(-2, -2));
        // Public Spinner/ArrayAdapter; no custom popup or hidden window API.
        // https://developer.android.com/reference/android/widget/Spinner
        selector = new Spinner(context, Spinner.MODE_DROPDOWN);
        selector.setContentDescription("Script console selector");
        selector.setMinimumHeight(style.dp(48));
        selectorAdapter = new ArrayAdapter<String>(context, android.R.layout.simple_spinner_item, ids) {
            @Override public View getView(int p, View old, ViewGroup parent) {
                TextView text = (TextView) super.getView(p, old, parent);
                text.setTextColor(FG); text.setTextSize(15); return text;
            }
            @Override public View getDropDownView(int p, View old, ViewGroup parent) {
                TextView text = (TextView) super.getDropDownView(p, old, parent);
                text.setTextColor(FG); text.setBackgroundColor(RAISED);
                text.setMinHeight(style.dp(48)); return text;
            }
        };
        selectorAdapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        selector.setAdapter(selectorAdapter);
        selector.setOnItemSelectedListener(new AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(AdapterView<?> p, View v, int position, long id) {
                if (position >= 0 && position < ids.size() && !ids.get(position).equals(selected))
                    actions.onSelect(ids.get(position));
            }
            @Override public void onNothingSelected(AdapterView<?> p) { }
        });
        scriptChoice.addView(selector, new LinearLayout.LayoutParams(0, -2, 1));
        console.addView(scriptChoice, matchWrap());
        LinearLayout consoleBar = new LinearLayout(context);
        consoleBar.setGravity(Gravity.CENTER_VERTICAL);
        consoleState = style.text("Waiting for daemon.", 12, MUTED);
        LimitedScrollView stateScroll = new LimitedScrollView(context);
        stateScroll.setLimit(style.dp(48));
        stateScroll.addView(consoleState);
        consoleBar.addView(stateScroll, new LinearLayout.LayoutParams(0, -2, 1));
        Button latest = secondary("Latest", ACCENT);
        latest.setOnClickListener(v -> { consoleLatest = true; scrollConsoleLatest(); });
        consoleBar.addView(latest, new LinearLayout.LayoutParams(-2, -2));
        console.addView(consoleBar, matchWrap());
        consoleText = style.text("No output yet.", 12, FG);
        consoleText.setTypeface(Typeface.MONOSPACE);
        consoleText.setTextIsSelectable(true);
        consoleText.setPadding(style.dp(8), style.dp(8), style.dp(8), style.dp(8));
        consoleScroll = new ConsoleScrollView(context);
        consoleScroll.addView(consoleText);
        consoleScroll.setBackground(style.round(BG, 10, BORDER));
        console.addView(consoleScroll, new LinearLayout.LayoutParams(-1, 0, 1));
        bodies[1] = console;

        LinearLayout reviewBody = column();
        reviews = column();
        reviewScroll = scroll(reviews);
        reviewBody.addView(reviewScroll, new LinearLayout.LayoutParams(-1, 0, 1));
        reviewFooter = new LinearLayout(context);
        reviewBody.addView(reviewFooter, matchWrap());
        bodies[2] = reviewBody;
        for (View view : bodies) tabs.addView(view, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout nav = new LinearLayout(context);
        for (Tab value : Tab.values()) {
            Button control = secondary("", MUTED);
            navigation[value.ordinal()] = control;
            control.setPadding(0, 0, 0, 0);
            control.setTextSize(13);
            control.setOnClickListener(v -> selectTab(value));
            nav.addView(control, weighted());
        }
        Button grip = secondary("↘", MUTED);
        grip.setContentDescription("Resize panel. Tap to reset size.");
        grip.setOnClickListener(v -> actions.onResetSize());
        installGesture(grip, 2);
        installResizeAccessibility(grip);
        nav.addView(grip, new LinearLayout.LayoutParams(style.dp(48), -2));
        panel.addView(nav, matchWrap());
        bubble = style.button("MK", ACCENT, ON_ACCENT);
        bubble.setTextSize(16);
        bubble.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        bubble.setPadding(0, 0, 0, 0);
        bubble.setMinWidth(0); bubble.setMinHeight(0);
        bubble.setBackground(style.round(ACCENT, 30, ACCENT));
        bubble.setContentDescription("MemoryKSU floating button. Tap to open; drag to dock or move.");
        bubble.setOnClickListener(v -> setExpanded(!expanded));
        installGesture(bubble, 1);
        panel.setVisibility(View.GONE);
        selectTab(Tab.SCRIPTS);
    }

    boolean isExpanded() { return expanded; }
    void showConsole() { selectTab(Tab.CONSOLE); }
    void setExpanded(boolean value) {
        if (expanded == value) return;
        expanded = value;
        panel.setVisibility(value ? View.VISIBLE : View.GONE);
        placeMessage();
        if (value && tab == Tab.CONSOLE) scrollConsoleLatest();
        actions.onExpandedChanged();
    }
    private void selectTab(Tab value) {
        boolean changed = tab != value;
        tab = value;
        if (changed) panel.requestLayout();
        for (int i = 0; i < bodies.length; ++i) {
            bodies[i].setVisibility(i == value.ordinal() ? View.VISIBLE : View.GONE);
            Button control = navigation[i];
            control.setSelected(i == value.ordinal());
            control.setTextColor(i == value.ordinal() ? ACCENT : MUTED);
            control.setBackground(style.round(i == value.ordinal() ? RAISED : SURFACE, 10, SURFACE));
            String label = i == 0 ? "Scripts" : i == 1 ? "Console" : "Reviews" + (pendingCount > 0 ? " (" + pendingCount + ")" : "");
            control.setText(label);
            control.setContentDescription(label + (i == value.ordinal() ? ", selected" : ""));
        }
        if (value == Tab.CONSOLE) scrollConsoleLatest();
    }

    void render(JSONArray items, String selectedName, String connection, String console,
                String consoleRunId, String runState, String error, String busyName, boolean ready) {
        boolean identityChanged = !selectedName.equals(selected) || !consoleRunId.equals(consoleRun);
        selected = selectedName;
        consoleRun = consoleRunId;
        String summary = busyName.isEmpty() ? connection.split("\n", 2)[0] : "Changing " + busyName + "…";
        status.setText(error.isEmpty() ? summary : "Action / refresh error · see below");
        status.setTextColor(error.isEmpty() ? ready ? SUCCESS : MUTED : ERROR);
        statusDetail.setText(connection);
        actionError.setText(error);
        actionError.setVisibility(error.isEmpty() ? View.GONE : View.VISIBLE);
        statusScroll.setVisibility(statusOpen || !error.isEmpty() ? View.VISIBLE : View.GONE);
        consoleState.setText(runState);
        consoleState.setTextColor(runState.startsWith("Error ·") || runState.startsWith("Refresh failed") ? ERROR : MUTED);
        String next = console.isEmpty() ? "No output yet." : console;
        if (identityChanged || !consoleValue.equals(next)) {
            boolean bottom = consoleScroll.getScrollY() + consoleScroll.getHeight() >= consoleText.getHeight() - style.dp(32);
            consoleLatest = identityChanged || consoleLatest || bottom;
            ++consoleGeneration;
            consoleValue = next;
            consoleText.setText(next);
            scrollConsoleLatest();
        }
        StringBuilder key = new StringBuilder();
        for (int i = 0; i < items.length(); ++i) {
            JSONObject item = items.optJSONObject(i);
            if (item != null) key.append(item.optString("name")).append('\n');
        }
        if (!idsKey.equals(key.toString())) {
            idsKey = key.toString();
            ids.clear();
            for (int i = 0; i < items.length(); ++i) {
                JSONObject item = items.optJSONObject(i);
                if (item != null) ids.add(item.optString("name"));
            }
            selectorAdapter.notifyDataSetChanged();
        }
        int index = ids.indexOf(selected);
        if (index >= 0 && selector.getSelectedItemPosition() != index) selector.setSelection(index);
        enabled(selector, !ids.isEmpty() && ready);
        HashSet<String> retained = new HashSet<>();
        int rowIndex = 1;
        for (int i = 0; i < items.length(); ++i) {
            JSONObject item = items.optJSONObject(i);
            if (item == null) continue;
            String id = item.optString("name");
            retained.add(id);
            ScriptRow row = rows.get(id);
            if (row == null) {
                row = new ScriptRow(id); rows.put(id, row);
                LinearLayout.LayoutParams spacing = matchWrap();
                spacing.topMargin = style.dp(12);
                scripts.addView(row.card, rowIndex, spacing);
            }
            else if (scripts.indexOfChild(row.card) != rowIndex) { scripts.removeView(row.card); scripts.addView(row.card, rowIndex); }
            row.update(item, ready && busyName.isEmpty());
            ++rowIndex;
        }
        java.util.Iterator<java.util.Map.Entry<String, ScriptRow>> iterator = rows.entrySet().iterator();
        while (iterator.hasNext()) {
            java.util.Map.Entry<String, ScriptRow> entry = iterator.next();
            if (!retained.contains(entry.getKey())) { scripts.removeView(entry.getValue().card); iterator.remove(); }
        }
        emptyScripts.setVisibility(retained.isEmpty() ? View.VISIBLE : View.GONE);
    }

    private void scrollConsoleLatest() {
        if (!consoleLatest || !expanded || tab != Tab.CONSOLE) return;
        final long generation = consoleGeneration;
        final String id = selected, run = consoleRun;
        consoleScroll.post(() -> {
            if (generation != consoleGeneration || !id.equals(selected) || !run.equals(consoleRun) ||
                    !expanded || tab != Tab.CONSOLE || !consoleLatest) return;
            consoleScroll.requestLatest(id, run, generation);
        });
    }

    void renderReviews(JSONArray pending, boolean interactive) {
        if (pendingCount != pending.length()) { pendingCount = pending.length(); selectTab(tab); }
        JSONObject review = pending.optJSONObject(0);
        String key = review == null ? "" : review.optString("id") + "\n" + review.optString("revision");
        if (key.equals(reviewKey) && reviews.getChildCount() != 0) {
            for (View control : reviewControls) enabled(control, interactive);
            return;
        }
        // Invalidate captured controls before replacing a resolved/revised request.
        for (View control : reviewControls) enabled(control, false);
        reviewKey = key;
        reviewControls.clear(); reviews.removeAllViews(); reviewFooter.removeAllViews();
        reject = approve = null;
        reviewScroll.scrollTo(0, 0);
        if (review == null) { reviews.addView(style.text("No pending reviews", 15, MUTED), matchWrap()); return; }
        selectTab(Tab.REVIEWS);
        setExpanded(true);
        boolean memory = "memory".equals(review.optString("kind"));
        reviews.addView(style.text(memory ? "Memory access review" : "Script review", 16, ACCENT), matchWrap());
        reviews.addView(style.text(review.optString("name"), 17, FG), matchWrap());
        reviews.addView(style.text(review.optString("description"), 15, MUTED), matchWrap());
        reviews.addView(style.text("Revision: " + review.optString("revision"), 12, MUTED), matchWrap());
        reviews.addView(style.text("Runtime: " + review.optInt("runtimeSeconds") + " seconds. Only granted time-unlimited removes this cap.", 13, FG), matchWrap());
        reviews.addView(style.text("Unchecked requests are denied. Approval does not enable or run scripts.", 13, WARNING), matchWrap());
        reviews.addView(style.text(memory ? "Approval never replays the failed memory operation." :
            "Enable/run separately in WebUI Scripts. WebUI can resolve this request too; stale revisions are refused.", 13, MUTED), matchWrap());
        ArrayList<CheckBox> checks = new ArrayList<>();
        ArrayList<Integer> bits = new ArrayList<>();
        ArrayList<String> targets = new ArrayList<>();
        JSONArray packages = review.optJSONArray("targets");
        if (packages == null || packages.length() == 0) reviews.addView(style.text("No target packages requested.", 13, MUTED), matchWrap());
        if (packages != null) for (int i = 0; i < packages.length(); ++i) {
            JSONObject target = packages.optJSONObject(i);
            if (target == null) continue;
            String name = target.optString("package");
            reviews.addView(style.text(name, 15, FG), matchWrap());
            int requested = target.optInt("requested"), granted = target.optInt("granted");
            for (int bit = 1; bit <= 2; bit <<= 1) if ((requested & bit) != 0) {
                checks.add(reviewCheck((bit == 1 ? "Read RAM" : "Write RAM") + " · requested" +
                    ((granted & bit) != 0 ? " · previously granted" : ""), interactive, bit == 2));
                bits.add(bit); targets.add(name);
            }
            if (requested == 0) reviews.addView(style.text("No memory permissions requested.", 13, MUTED), matchWrap());
        }
        String[] names = {"logs · Console output", "overlay · Overlay output", "sandbox-io · Own sandbox files",
            "time-unlimited · Unlimited until stopped", "mcp-run · Agent-triggered runs"};
        int capabilities = review.optInt("capabilitiesRequested");
        if (capabilities == 0) reviews.addView(style.text("No capabilities requested.", 13, MUTED), matchWrap());
        for (int i = 0; i < names.length; ++i) if ((capabilities & (1 << i)) != 0) {
            checks.add(reviewCheck(names[i] + ((review.optInt("capabilitiesGranted") & (1 << i)) != 0
                ? " · previously granted" : ""), interactive, i == 3));
            bits.add(1 << i); targets.add("");
        }
        reviewText("Complete manifest", review.optString("manifest"));
        reviewText("Complete source", review.optString("source"));
        reviewText("Update diff (bounded by daemon)", review.optString("diff").isEmpty()
            ? "New submission; no update diff." : review.optString("diff"));
        final String id = review.optString("id"), revision = review.optString("revision");
        reject = secondary("Reject", ERROR);
        reject.setOnClickListener(v -> { if (key.equals(reviewKey)) actions.onReview(id, revision, 0, new String[0], false); });
        approve = style.button("Approve selected", ACCENT, ON_ACCENT);
        approve.setOnClickListener(v -> {
            if (!key.equals(reviewKey)) return;
            int mask = 0;
            LinkedHashMap<String, Integer> grants = new LinkedHashMap<>();
            if (packages != null) for (int i = 0; i < packages.length(); ++i) {
                JSONObject target = packages.optJSONObject(i);
                if (target != null) grants.put(target.optString("package"), 0);
            }
            for (int i = 0; i < checks.size(); ++i) if (checks.get(i).isChecked()) {
                String name = targets.get(i);
                if (name.isEmpty()) mask |= bits.get(i); else grants.put(name, grants.get(name) | bits.get(i));
            }
            String[] arguments = new String[grants.size()]; int i = 0;
            for (java.util.Map.Entry<String, Integer> entry : grants.entrySet()) arguments[i++] = entry.getKey() + "=" + entry.getValue();
            actions.onReview(id, revision, mask, arguments, true);
        });
        for (Button button : new Button[]{reject, approve}) { reviewControls.add(button); enabled(button, interactive); }
        reviewFooter.addView(reject); reviewFooter.addView(approve);
        arrangeDecisions(contentRoot.getWidth());
    }

    private CheckBox reviewCheck(String label, boolean interactive, boolean warning) {
        CheckBox check = new CheckBox(context);
        check.setText(label); check.setTextColor(warning ? WARNING : FG); check.setTextSize(15);
        check.setButtonTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        check.setMinHeight(style.dp(48)); check.setChecked(false);
        enabled(check, interactive); reviewControls.add(check); reviews.addView(check, matchWrap()); return check;
    }
    private void reviewText(String label, String value) {
        LinearLayout flow = column();
        disclosure(reviews, label, flow);
        // Complete literal selectable text; attaches to the single review scroll only on expansion.
        TextView source = style.text(value.isEmpty() ? "(empty)" : value, 12, FG);
        source.setTypeface(Typeface.MONOSPACE); source.setTextIsSelectable(true);
        flow.addView(source, matchWrap());
    }
    private void disclosure(LinearLayout parent, String label, LinearLayout flow) {
        Button button = secondary(label + " ▸", MUTED);
        parent.addView(button, matchWrap());
        button.setOnClickListener(v -> {
            boolean open = flow.getParent() != null;
            if (open) parent.removeView(flow); else parent.addView(flow, parent.indexOfChild(button) + 1, matchWrap());
            button.setText(label + (open ? " ▸" : " ▾"));
        });
    }
    private void arrangeDecisions(int width) {
        if (reject == null) return;
        float needed = Math.max(style.dp(48), reject.getPaint().measureText("Reject") + style.dp(32)) +
            Math.max(style.dp(48), approve.getPaint().measureText("Approve selected") + style.dp(32));
        boolean horizontal = width - style.dp(24) >= needed;
        int orientation = horizontal ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL;
        if (reviewFooter.getOrientation() != orientation || reject.getLayoutParams().width != (horizontal ? 0 : -1)) {
            reviewFooter.setOrientation(orientation);
            reject.setLayoutParams(horizontal ? weighted() : matchWrap());
            approve.setLayoutParams(horizontal ? weighted() : matchWrap());
        }
    }

    void setContentSize(int width, int height) { arrangeDecisions(width); }
    int messageHeight(int width) {
        // Message measurement is independent of panel resizing and never applies panel minimums.
        message.setLimit(style.dp(210));
        message.measure(View.MeasureSpec.makeMeasureSpec(Math.max(1, width), View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(style.dp(210), View.MeasureSpec.AT_MOST));
        return message.getMeasuredHeight();
    }
    void showMessage(String value) { messageVisible = true; messageText.setText(value); message.scrollTo(0, 0); placeMessage(); }
    void hideMessage() { messageVisible = false; messageText.setText(""); placeMessage(); }
    private void placeMessage() {
        ViewGroup parent = (ViewGroup) message.getParent();
        ViewGroup desired = messageVisible ? expanded ? messageSlot : contentRoot : null;
        if (parent == desired) return;
        if (parent != null) parent.removeView(message);
        if (desired == messageSlot) messageSlot.addView(message, matchWrap());
        else if (desired != null) { message.setLimit(style.dp(210)); contentRoot.addView(message, new FrameLayout.LayoutParams(-1, -1)); }
    }

    private final class ScriptRow {
        final String id;
        final LinearLayout card, details;
        final TextView name, budget;
        final Switch toggle;
        final Button run, logs;
        String value = "";
        ScriptRow(String id) {
            this.id = id;
            card = column(); card.setPadding(style.dp(14), style.dp(14), style.dp(14), style.dp(14));
            card.setBackground(style.round(RAISED, 16, BORDER));
            name = style.text(id, 16, FG); card.addView(name, matchWrap());
            budget = style.text("", 13, MUTED); card.addView(budget, matchWrap());
            toggle = new Switch(context); toggle.setMinHeight(style.dp(48)); toggle.setTextSize(15);
            // Avoid OEM/accent-theme colors leaking into the shared dark/mint palette.
            // https://developer.android.com/reference/android/widget/Switch#setThumbTintList(android.content.res.ColorStateList)
            toggle.setThumbTintList(new android.content.res.ColorStateList(
                new int[][]{new int[]{android.R.attr.state_checked}, new int[0]}, new int[]{ACCENT, MUTED}));
            toggle.setTrackTintList(android.content.res.ColorStateList.valueOf(BORDER));
            card.addView(toggle, matchWrap());
            run = secondary("Run again", ACCENT); run.setOnClickListener(v -> actions.onToggle(id, true));
            logs = secondary("Logs", ACCENT); logs.setOnClickListener(v -> actions.onSelect(id));
            LinearLayout buttons = new LinearLayout(context); buttons.addView(run, weighted()); buttons.addView(logs, weighted());
            card.addView(buttons, matchWrap());
            details = column(); disclosure(card, "Details", details);
        }
        void update(JSONObject item, boolean interactive) {
            String next = item.toString();
            if (!value.equals(next)) {
                value = next;
                boolean running = item.optBoolean("running"), on = running || item.optBoolean("enabled");
                toggle.setOnCheckedChangeListener(null);
                toggle.setChecked(on); toggle.setText(running ? "Running" : on ? "Enabled idle" : "Disabled");
                toggle.setTextColor(on ? SUCCESS : MUTED);
                toggle.setContentDescription((on ? "Stop and disable " : "Enable and run ") + id);
                toggle.setOnCheckedChangeListener((v, checked) -> actions.onToggle(id, checked));
                boolean unlimited = item.optBoolean("unlimited");
                int effectiveCapabilities = item.optInt("capabilitiesRequested") & item.optInt("capabilitiesGranted");
                budget.setText((unlimited ? "∞ UNLIMITED · GRANTED" : item.optInt("runtimeSeconds", 30) + "s runtime budget") +
                    " · " + Integer.bitCount(effectiveCapabilities) + " capabilities granted");
                budget.setTextColor(unlimited ? WARNING : MUTED);
                run.setVisibility(item.optBoolean("enabled") && !running ? View.VISIBLE : View.GONE);
                details.removeAllViews();
                details.addView(style.text(item.optString("description"), 15, MUTED), matchWrap());
                JSONArray targets = item.optJSONArray("targets");
                if (targets == null || targets.length() == 0) details.addView(style.text("Read — · Write — · no memory targets", 13, MUTED), matchWrap());
                if (targets != null) for (int i = 0; i < targets.length(); ++i) {
                    JSONObject target = targets.optJSONObject(i); if (target == null) continue;
                    int bits = target.optInt("requested") & target.optInt("granted");
                    details.addView(style.text(target.optString("package") + "\nRead " + ((bits & 1) != 0 ? "✓" : "—") +
                        " · Write " + ((bits & 2) != 0 ? "✓" : "—"), 13, (bits & 2) != 0 ? WARNING : MUTED), matchWrap());
                }
                String[] labels = {"logs", "overlay", "sandbox-io", "time-unlimited", "mcp-run"};
                int requested = item.optInt("capabilitiesRequested");
                for (int i = 0; i < labels.length; ++i) if ((requested & (1 << i)) != 0) {
                    boolean granted = (effectiveCapabilities & (1 << i)) != 0;
                    details.addView(style.text(labels[i] + " · " + (granted ? "granted" : "denied"), 13,
                        granted && i == 3 ? WARNING : granted ? ACCENT : MUTED), matchWrap());
                }
            }
            enabled(toggle, interactive); enabled(run, interactive); enabled(logs, true);
        }
    }

    private void installGesture(View target, int kind) {
        final float[] down = new float[2], last = new float[2];
        final boolean[] dragging = new boolean[1];
        final int slop = ViewConfiguration.get(context).getScaledTouchSlop();
        target.setOnTouchListener((v, event) -> {
            float x = event.getRawX(), y = event.getRawY();
            switch (event.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    down[0] = last[0] = x; down[1] = last[1] = y; dragging[0] = false; v.setPressed(true); return true;
                case MotionEvent.ACTION_MOVE:
                    if (!dragging[0] && Math.abs(x - down[0]) + Math.abs(y - down[1]) > slop) dragging[0] = true;
                    if (dragging[0]) {
                        int dx = Math.round(x - last[0]), dy = Math.round(y - last[1]);
                        if (kind == 0) actions.onPanelDrag(dx, dy);
                        else if (kind == 1) actions.onBubbleDrag(dx, dy);
                        else actions.onResize(dx, dy);
                        last[0] = x; last[1] = y; v.setPressed(false);
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    v.setPressed(false);
                    if (dragging[0] && kind == 1) actions.onBubbleDragEnd(event.getActionMasked() == MotionEvent.ACTION_CANCEL);
                    if (!dragging[0] && event.getActionMasked() == MotionEvent.ACTION_UP) v.performClick();
                    return true;
                default: return false;
            }
        });
    }
    private void installResizeAccessibility(View grip) {
        // Public custom actions, no accessibility dependency or gesture-only resizing.
        // https://developer.android.com/reference/android/view/accessibility/AccessibilityNodeInfo.AccessibilityAction
        // https://developer.android.com/reference/android/view/View.AccessibilityDelegate
        final int smaller = 0x01000001, larger = 0x01000002, reset = 0x01000003;
        grip.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_YES);
        grip.setAccessibilityDelegate(new View.AccessibilityDelegate() {
            @Override public void onInitializeAccessibilityNodeInfo(View host, AccessibilityNodeInfo info) {
                super.onInitializeAccessibilityNodeInfo(host, info);
                info.addAction(new AccessibilityNodeInfo.AccessibilityAction(smaller, "Smaller"));
                info.addAction(new AccessibilityNodeInfo.AccessibilityAction(larger, "Larger"));
                info.addAction(new AccessibilityNodeInfo.AccessibilityAction(reset, "Reset size"));
            }
            @Override public boolean performAccessibilityAction(View host, int action, Bundle args) {
                if (action == reset) actions.onResetSize();
                else if (action == smaller || action == larger) { int delta = style.dp(action == smaller ? -32 : 32); actions.onResize(delta, delta); }
                else return super.performAccessibilityAction(host, action, args);
                return true;
            }
        });
    }
    private LinearLayout column() { LinearLayout view = new LinearLayout(context); view.setOrientation(LinearLayout.VERTICAL); return view; }
    private ScrollView scroll(View child) { ScrollView view = new ScrollView(context); view.addView(child); return view; }
    private Button secondary(String label, int color) { return style.button(label, RAISED, color); }
    private static LinearLayout.LayoutParams weighted() { return new LinearLayout.LayoutParams(0, -2, 1); }
    private static void enabled(View view, boolean value) { view.setEnabled(value); view.setAlpha(value ? 1f : .42f); }
    private final class ConsoleScrollView extends ScrollView {
        private int anchorY;
        private boolean restoreSizeAnchor, anchorBottom, latestRequested;
        private String latestScript = "", latestRun = "";
        private long latestGeneration;

        ConsoleScrollView(Context context) {
            super(context);
            // Platform focus scrolling otherwise animates a selectable TextView's
            // entire rectangle into view when a banner/resize changes the viewport.
            // https://developer.android.com/reference/android/widget/ScrollView
            // https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/core/java/android/widget/ScrollView.java
            setSmoothScrollingEnabled(false);
        }

        void requestLatest(String script, String run, long generation) {
            latestScript = script;
            latestRun = run;
            latestGeneration = generation;
            latestRequested = true;
            requestLayout(); // Consume only after the new output has its actual wrapped height.
        }

        @Override protected void onSizeChanged(int w, int h, int oldw, int oldh) {
            anchorY = getScrollY();
            anchorBottom = oldh > 0 && getChildCount() != 0 &&
                anchorY + oldh >= getChildAt(0).getHeight() - style.dp(32);
            restoreSizeAnchor = true;
            super.onSizeChanged(w, h, oldw, oldh);
        }

        @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            int readingY = restoreSizeAnchor ? anchorY : getScrollY();
            boolean follow = restoreSizeAnchor && anchorBottom;
            super.onLayout(changed, left, top, right, bottom);
            if (latestRequested && latestGeneration == consoleGeneration &&
                    latestScript.equals(selected) && latestRun.equals(consoleRun) &&
                    consoleLatest && expanded && tab == Tab.CONSOLE) {
                follow = true;
                consoleLatest = false;
            }
            latestRequested = false;
            restoreSizeAnchor = false;
            scrollTo(0, follow && getChildCount() != 0 ? getChildAt(0).getHeight() : readingY);
        }
    }

    private static final class LimitedScrollView extends ScrollView {
        private int limit = 1;
        LimitedScrollView(Context context) { super(context); }
        void setLimit(int value) { if (limit != value) { limit = value; requestLayout(); } }
        @Override protected void onMeasure(int ws, int hs) {
            int height = View.MeasureSpec.getMode(hs) == View.MeasureSpec.UNSPECIFIED ? limit : Math.min(limit, View.MeasureSpec.getSize(hs));
            super.onMeasure(ws, View.MeasureSpec.makeMeasureSpec(height, View.MeasureSpec.AT_MOST));
        }
    }
}
