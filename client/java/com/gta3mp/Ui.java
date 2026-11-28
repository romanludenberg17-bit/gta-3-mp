package com.gta3mp;

import android.app.Activity;
import android.content.Context;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

/**
 * GTA3MP look: dark translucent panels with a yellow accent, pill buttons.
 * Everything is an overlay view on top of the game (no Android dialogs:
 * those take the window focus and pause the game).
 */
final class Ui {
    static final int ACCENT = 0xFFF2B705;        // GTA yellow
    static final int PANEL = 0xF2141821;
    static final int TEXT = 0xFFFFFFFF;
    static final int TEXT_DIM = 0xFFB8C0CC;
    static final int LINE = 0x22FFFFFF;
    static final int ROW_ALT = 0x0DFFFFFF;

    static Activity act;
    static float density = 2f;
    static int screenW = 1920, screenH = 1080;
    static Typeface bold, regular;

    private Ui() { }

    static void init(Activity a) {
        act = a;
        try {
            density = a.getResources().getDisplayMetrics().density;
            screenW = a.getResources().getDisplayMetrics().widthPixels;
            screenH = a.getResources().getDisplayMetrics().heightPixels;
            if (screenH > screenW) { int t = screenW; screenW = screenH; screenH = t; }
        } catch (Throwable t) { }
        bold = Typeface.create("sans-serif-condensed", Typeface.BOLD);
        regular = Typeface.create("sans-serif", Typeface.NORMAL);
    }

    static int dp(float v) { return Math.round(v * density); }

    static GradientDrawable round(int color, float radiusDp, int strokeColor) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radiusDp));
        if (strokeColor != 0) g.setStroke(Math.max(1, dp(1.2f)), strokeColor);
        return g;
    }

    static TextView text(String s, float sp, int color, boolean isBold) {
        TextView t = new TextView(act);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setTypeface(isBold ? bold : regular);
        return t;
    }

    static TextView shadowText(float sp, int color, boolean isBold) {
        TextView t = text("", sp, color, isBold);
        t.setShadowLayer(4f, 0f, 0f, 0xFF000000);
        t.setClickable(false);
        t.setFocusable(false);
        return t;
    }

    /** pill button; primary = yellow filled, otherwise outlined */
    static Button button(String label, boolean primary, View.OnClickListener l) {
        Button b = new Button(act);
        b.setText(label);
        b.setTextSize(14);
        b.setTypeface(bold);
        b.setTextColor(primary ? 0xFF111111 : TEXT);
        b.setBackground(round(primary ? ACCENT : 0x00000000, 22, primary ? 0 : 0x66FFFFFF));
        b.setPadding(dp(18), dp(6), dp(18), dp(6));
        b.setMinimumHeight(dp(40));
        b.setMinimumWidth(dp(110));
        b.setOnClickListener(l);
        return b;
    }

    /** small floating pill over the game (Чат / Меню) */
    static Button floating(String label, View.OnClickListener l) {
        Button b = new Button(act);
        b.setText(label);
        b.setTextSize(13);
        b.setTypeface(bold);
        b.setTextColor(TEXT);
        b.setBackground(round(0xB3141821, 18, 0x80F2B705));
        b.setPadding(dp(14), dp(2), dp(14), dp(2));
        b.setMinimumHeight(dp(34));
        b.setMinimumWidth(dp(70));
        b.setOnClickListener(l);
        return b;
    }

    static EditText input(String value, String hint, int type) {
        EditText e = new EditText(act);
        e.setSingleLine();
        e.setInputType(type);
        e.setText(value);
        e.setHint(hint);
        e.setTextColor(TEXT);
        e.setHintTextColor(0x80FFFFFF);
        e.setTextSize(15);
        e.setBackground(round(0x33FFFFFF, 10, 0x40FFFFFF));
        e.setPadding(dp(12), dp(8), dp(12), dp(8));
        return e;
    }

    static FrameLayout.LayoutParams at(int w, int h, int gravity, int left, int top) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(w, h, gravity);
        p.leftMargin = left;
        p.topMargin = top;
        return p;
    }

    static LinearLayout.LayoutParams lin(int w, int h, int top) {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(w, h);
        p.topMargin = top;
        return p;
    }

    static void remove(View v) {
        if (v != null && v.getParent() != null) ((ViewGroup) v.getParent()).removeView(v);
    }

    static void keyboard(View v, boolean show) {
        try {
            InputMethodManager imm = (InputMethodManager) act.getSystemService(Context.INPUT_METHOD_SERVICE);
            if (show) { v.requestFocus(); imm.showSoftInput(v, 0); }
            else imm.hideSoftInputFromWindow(v.getWindowToken(), 0);
        } catch (Throwable t) { }
    }

    // ------------------------------------------------------------------ panel
    /** A modal panel: dimmed backdrop, card with title, scrollable body, button row. */
    static final class Panel {
        final FrameLayout backdrop;
        final LinearLayout card, body, buttons;
        View focus;

        Panel(String title) {
            backdrop = new FrameLayout(act);
            backdrop.setBackgroundColor(0x8C000000);
            backdrop.setClickable(true);                 // swallow touches under the panel

            card = new LinearLayout(act);
            card.setOrientation(LinearLayout.VERTICAL);
            card.setBackground(round(PANEL, 16, 0x33F2B705));
            card.setPadding(dp(20), dp(14), dp(20), dp(14));

            LinearLayout head = new LinearLayout(act);
            head.setOrientation(LinearLayout.VERTICAL);
            TextView t = text(title.toUpperCase(), 19, TEXT, true);
            head.addView(t);
            View bar = new View(act);
            bar.setBackground(round(ACCENT, 2, 0));
            head.addView(bar, lin(dp(48), dp(3), dp(6)));
            card.addView(head);

            ScrollView scroll = new ScrollView(act);
            body = new LinearLayout(act);
            body.setOrientation(LinearLayout.VERTICAL);
            body.setPadding(0, dp(10), 0, dp(4));
            scroll.addView(body);
            int maxBody = (int) (screenH * 0.62f);
            card.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            scroll.setMinimumHeight(0);
            this.scrollMax = maxBody;
            this.scroll = scroll;

            buttons = new LinearLayout(act);
            buttons.setOrientation(LinearLayout.HORIZONTAL);
            buttons.setGravity(Gravity.RIGHT | Gravity.CENTER_VERTICAL);
            card.addView(buttons, lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, dp(10)));

            int w = Math.min(dp(560), (int) (screenW * 0.86f));
            backdrop.addView(card, new FrameLayout.LayoutParams(w, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        }

        final ScrollView scroll;
        final int scrollMax;
        int rows;

        Panel message(String s) {
            TextView t = text(s, 15, TEXT_DIM, false);
            t.setLineSpacing(0f, 1.15f);
            body.addView(t);
            return this;
        }

        /** list row; "left\tright" puts the right part in a yellow column */
        Panel row(String item, View.OnClickListener l) {
            String left = item, right = "";
            int tab = item.indexOf('\t');
            if (tab >= 0) { left = item.substring(0, tab); right = item.substring(tab + 1).replace('\t', ' '); }
            LinearLayout r = new LinearLayout(act);
            r.setOrientation(LinearLayout.HORIZONTAL);
            r.setGravity(Gravity.CENTER_VERTICAL);
            r.setPadding(dp(12), 0, dp(12), 0);
            r.setMinimumHeight(dp(46));
            r.setBackground(round(rows % 2 == 0 ? ROW_ALT : 0x00000000, 8, 0));
            r.setClickable(true);
            r.setOnClickListener(l);
            TextView a = text(left, 16, TEXT, false);
            r.addView(a, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            if (right.length() > 0) r.addView(text(right, 15, ACCENT, true));
            body.addView(r, lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, dp(2)));
            rows++;
            return this;
        }

        EditText field(String label, String value, String hint, int type) {
            if (label != null && label.length() > 0)
                body.addView(text(label, 13, TEXT_DIM, true), lin(ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(8)));
            EditText e = input(value, hint, type);
            body.addView(e, lin(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, dp(4)));
            if (focus == null) focus = e;
            return e;
        }

        Panel button(String label, boolean primary, View.OnClickListener l) {
            if (label == null || label.length() == 0) return this;
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
            p.leftMargin = dp(10);
            buttons.addView(Ui.button(label, primary, l), p);
            return this;
        }

        void show() {
            // keep tall lists scrollable inside the screen
            if (rows * dp(48) > scrollMax)
                scroll.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, scrollMax));
            act.addContentView(backdrop, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT));
            if (focus != null) {
                final View f = focus;
                f.postDelayed(new Runnable() { public void run() { keyboard(f, true); } }, 150);
            }
        }

        void close() {
            if (focus != null) keyboard(focus, false);
            remove(backdrop);
        }
    }

    static final int TEXT_INPUT = InputType.TYPE_CLASS_TEXT;
    static final int PASSWORD_INPUT = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD;
    static final int NUMBER_INPUT = InputType.TYPE_CLASS_NUMBER;
}
