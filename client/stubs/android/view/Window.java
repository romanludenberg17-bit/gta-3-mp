package android.view;
public abstract class Window {
    public final WindowManager.LayoutParams getAttributes() { throw new RuntimeException(); }
    public void setAttributes(WindowManager.LayoutParams a) { throw new RuntimeException(); }
    public abstract View getDecorView();
    public final Callback getCallback() { throw new RuntimeException(); }
    public void setCallback(Callback c) { throw new RuntimeException(); }
    public interface Callback { boolean dispatchTouchEvent(MotionEvent e); }
}
