package android.view;
public abstract class Window {
    public final WindowManager.LayoutParams getAttributes() { throw new RuntimeException(); }
    public void setAttributes(WindowManager.LayoutParams a) { throw new RuntimeException(); }
    public abstract View getDecorView();
}
