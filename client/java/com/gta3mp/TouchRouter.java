package com.gta3mp;

import android.app.Activity;
import android.view.MotionEvent;
import android.view.Window;

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

/**
 * Camera look by swipe, together with the stick and the buttons.
 *
 * The game takes touches for the whole window, so a view over the screen only
 * ever got a second finger when nothing else was touched. Instead the window's
 * callback (the activity) is wrapped: a finger that goes down in the look area
 * is ours (camera) and is cut out of the events the game gets; every other
 * finger goes to the game exactly as before.
 */
final class TouchRouter implements InvocationHandler {
    private final Window.Callback orig;
    private int look = -1;
    private float lx, ly;

    private TouchRouter(Window.Callback orig) { this.orig = orig; }

    static void install(Activity a) {
        try {
            Window w = a.getWindow();
            Window.Callback cb = w.getCallback();
            if (cb == null || Proxy.isProxyClass(cb.getClass())) return;
            Object p = Proxy.newProxyInstance(TouchRouter.class.getClassLoader(),
                new Class<?>[] {Window.Callback.class}, new TouchRouter(cb));
            w.setCallback((Window.Callback) p);
        } catch (Throwable t) { }
    }

    public Object invoke(Object proxy, Method m, Object[] args) throws Throwable {
        if ("dispatchTouchEvent".equals(m.getName()) && args != null && args.length == 1
                && args[0] instanceof MotionEvent) {
            try {
                return Boolean.valueOf(route((MotionEvent) args[0]));
            } catch (Throwable t) {
                look = -1;
            }
        }
        try {
            return m.invoke(orig, args);
        } catch (InvocationTargetException e) {
            throw e.getCause();
        }
    }

    /** where a dragged finger may become the camera finger: everything except the
     * stick (left, lower part) and the bottom-right corner (gas/brake/sprint) */
    static boolean lookArea(float x, float y) {
        float w = Ui.screenW, h = Ui.screenH;
        if (x < w * 0.33f && y > h * 0.40f) return false;   // the movement stick
        return y > h * 0.08f;                    // not over the top bar (pills)
    }

    private int aim = -1;                        // finger holding the 🎯 button
    private int cand = -1;                       // finger the game got, may become the look finger
    private float cx0, cy0;

    private boolean route(MotionEvent e) {
        int a = e.getActionMasked();
        int ai = e.getActionIndex();
        int pid = e.getPointerId(ai);
        if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
            float x = e.getX(ai), y = e.getY(ai);
            if (aim < 0 && MP.aimHit(x, y)) {
                aim = pid;
                MP.setAim(true);
                return true;                     // the game never sees this finger
            }
            if (look < 0 && cand < 0 && lookArea(x, y) && MP.lookAllowed()) {
                // like GTA SA: a finger that is not on a game button turns the camera at
                // once; the game itself tells where its buttons are (Touchscreen::GetButtonAt)
                int b = MP.nativeGameButtonAt(x, y);
                if (b == 0) {
                    look = pid;
                    lx = x;
                    ly = y;
                    return true;
                }
                if (b < 0) {                     // unknown: the game gets it, a drag makes it ours
                    cand = pid;
                    cx0 = x;
                    cy0 = y;
                }
            }
        }
        if (cand >= 0 && look < 0 && a == MotionEvent.ACTION_MOVE) {
            int ci = e.findPointerIndex(cand);
            if (ci >= 0) {
                float dx = e.getX(ci) - cx0, dy = e.getY(ci) - cy0;
                float thr = Ui.dp(28);
                if (dx * dx + dy * dy > thr * thr) {
                    // a swipe: the game lets go of this finger, the camera takes it
                    releaseForGame(e, ci);
                    look = cand;
                    cand = -1;
                    lx = e.getX(ci);
                    ly = e.getY(ci);
                    return true;
                }
            }
        }
        if ((a == MotionEvent.ACTION_POINTER_UP || a == MotionEvent.ACTION_UP || a == MotionEvent.ACTION_CANCEL)
                && (pid == cand || a == MotionEvent.ACTION_CANCEL)) {
            cand = -1;
        }
        if (look < 0 && aim < 0) return orig.dispatchTouchEvent(e);
        if (look >= 0 && e.findPointerIndex(look) < 0) look = -1;      // lost track
        if (aim >= 0 && e.findPointerIndex(aim) < 0) { aim = -1; MP.setAim(false); }
        if (look >= 0 && a == MotionEvent.ACTION_MOVE) {
            int li = e.findPointerIndex(look);
            float x = e.getX(li), y = e.getY(li);
            MP.lookDelta(x - lx, y - ly);
            lx = x;
            ly = y;
        }
        if (a == MotionEvent.ACTION_POINTER_UP || a == MotionEvent.ACTION_UP) {
            if (pid == look) { look = -1; return true; }
            if (pid == aim) { aim = -1; MP.setAim(false); return true; }
        }
        if (a == MotionEvent.ACTION_CANCEL) {
            if (aim >= 0) MP.setAim(false);
            look = aim = -1;
        }
        MotionEvent f = without(e, a, ai);
        if (f == null) return true;
        try {
            return orig.dispatchTouchEvent(f);
        } finally {
            f.recycle();
        }
    }

    /** tell the game the finger at index `ci` was lifted (before it becomes ours) */
    private void releaseForGame(MotionEvent e, int ci) {
        int n = e.getPointerCount(), m = 0;
        for (int i = 0; i < n; i++) if (!ours(e.getPointerId(i))) m++;   // what the game knows
        MotionEvent.PointerProperties[] pp = new MotionEvent.PointerProperties[m];
        MotionEvent.PointerCoords[] pc = new MotionEvent.PointerCoords[m];
        int idx = -1;
        for (int i = 0, k = 0; i < n; i++) {
            if (ours(e.getPointerId(i))) continue;
            pp[k] = new MotionEvent.PointerProperties();
            pc[k] = new MotionEvent.PointerCoords();
            e.getPointerProperties(i, pp[k]);
            e.getPointerCoords(i, pc[k]);
            if (i == ci) idx = k;
            k++;
        }
        if (idx < 0 || m == 0) return;
        // the only finger: CANCEL (an UP would "click" an overlay button it started on)
        int action = m == 1 ? MotionEvent.ACTION_CANCEL
            : MotionEvent.ACTION_POINTER_UP | (idx << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        MotionEvent up = MotionEvent.obtain(e.getDownTime(), e.getEventTime(), action, m, pp, pc,
            e.getMetaState(), e.getButtonState(), e.getXPrecision(), e.getYPrecision(), e.getDeviceId(),
            e.getEdgeFlags(), e.getSource(), e.getFlags());
        try {
            orig.dispatchTouchEvent(up);
        } finally {
            up.recycle();
        }
    }

    private boolean ours(int id) { return id == look || id == aim; }

    /** the same event without our fingers (actions renumbered for the rest) */
    private MotionEvent without(MotionEvent e, int a, int ai) {
        int n = e.getPointerCount(), m = 0;
        for (int i = 0; i < n; i++) if (!ours(e.getPointerId(i))) m++;
        if (m == n) return MotionEvent.obtain(e);   /* none of ours in this event */
        if (m <= 0) return null;
        MotionEvent.PointerProperties[] pp = new MotionEvent.PointerProperties[m];
        MotionEvent.PointerCoords[] pc = new MotionEvent.PointerCoords[m];
        int newIndex = -1;
        for (int i = 0, k = 0; i < n; i++) {
            if (ours(e.getPointerId(i))) continue;
            pp[k] = new MotionEvent.PointerProperties();
            pc[k] = new MotionEvent.PointerCoords();
            e.getPointerProperties(i, pp[k]);
            e.getPointerCoords(i, pc[k]);
            if (i == ai) newIndex = k;
            k++;
        }
        int action;
        if (a == MotionEvent.ACTION_POINTER_DOWN || a == MotionEvent.ACTION_DOWN) {
            action = m == 1 ? MotionEvent.ACTION_DOWN
                : MotionEvent.ACTION_POINTER_DOWN | (newIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        } else if (a == MotionEvent.ACTION_POINTER_UP || a == MotionEvent.ACTION_UP) {
            action = m == 1 ? MotionEvent.ACTION_UP
                : MotionEvent.ACTION_POINTER_UP | (newIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        } else {
            action = a;                          // MOVE, CANCEL
        }
        return MotionEvent.obtain(e.getDownTime(), e.getEventTime(), action, m, pp, pc, e.getMetaState(),
            e.getButtonState(), e.getXPrecision(), e.getYPrecision(), e.getDeviceId(), e.getEdgeFlags(),
            e.getSource(), e.getFlags());
    }

}
