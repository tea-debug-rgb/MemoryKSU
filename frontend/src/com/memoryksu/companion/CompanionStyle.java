package com.memoryksu.companion;

import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

final class CompanionStyle {
    static final int BG = 0xff101515;
    static final int SURFACE = 0xff192121;
    static final int RAISED = 0xff222c2b;
    static final int FG = 0xffe5eeeb;
    static final int MUTED = 0xff9caca6;
    static final int BORDER = 0xff35423e;
    static final int ACCENT = 0xff9cdec8;
    static final int SUCCESS = 0xffa4d9b5;
    static final int WARNING = 0xffedcc8c;
    static final int ERROR = 0xfff0aaa5;
    static final int ON_ACCENT = 0xff10251c;

    private final Context context;

    CompanionStyle(Context context) { this.context = context; }

    int dp(int value) {
        return Math.round(value * context.getResources().getDisplayMetrics().density);
    }

    TextView text(String value, int sp, int color) {
        TextView view = new TextView(context);
        view.setText(value);
        view.setTextSize(sp);
        view.setTextColor(color);
        return view;
    }

    Button button(String label, int fill, int foreground) {
        Button button = new Button(context);
        button.setAllCaps(false);
        button.setText(label);
        button.setTextSize(15);
        button.setTextColor(foreground);
        button.setBackground(round(fill, 10, fill));
        button.setPadding(dp(12), dp(8), dp(12), dp(8));
        // Public minimum-height API keeps touch targets accessible while allowing font growth.
        // https://developer.android.com/reference/android/view/View#setMinimumHeight(int)
        button.setMinimumHeight(dp(48));
        button.setMinWidth(0);
        button.setMinimumWidth(dp(48));
        return button;
    }

    GradientDrawable round(int fill, int radiusDp, int stroke) {
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(fill);
        shape.setCornerRadius(dp(radiusDp));
        shape.setStroke(dp(1), stroke);
        return shape;
    }

    LinearLayout card() {
        LinearLayout card = new LinearLayout(context);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(14), dp(14), dp(14), dp(14));
        card.setBackground(round(SURFACE, 16, BORDER));
        return card;
    }

    static LinearLayout.LayoutParams matchWrap() {
        return new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT);
    }
}
