package android.widget;
public class FrameLayout extends android.view.ViewGroup {
    public FrameLayout(android.content.Context c) { super(c); }
    public static class LayoutParams extends android.view.ViewGroup.MarginLayoutParams {
        public LayoutParams(int w, int h, int gravity) { super(w, h); }
        public LayoutParams(int w, int h) { super(w, h); }
    }
}
