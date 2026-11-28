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

    static boolean inZone(float x, float y) {
        return x > Ui.screenW * 0.36f && x < Ui.screenW * 0.80f
            && y > Ui.screenH * 0.13f && y < Ui.screenH * 0.66f;
    }

    private int aim = -1;                        // finger holding the 🎯 button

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
            if (look < 0 && inZone(x, y) && MP.lookAllowed()) {
                look = pid;
                lx = x;
                ly = y;
                return true;
            }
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
