package android.view;
public abstract class ViewGroup extends View implements ViewParent {
    public ViewGroup(android.content.Context c) { super(c); }
    public void addView(View v) { throw new RuntimeException(); }
    public void addView(View v, LayoutParams p) { throw new RuntimeException(); }
    public void removeView(View v) { throw new RuntimeException(); }
    public void setMotionEventSplittingEnabled(boolean split) { throw new RuntimeException(); }
    public static class LayoutParams {
        public static final int MATCH_PARENT = -1, WRAP_CONTENT = -2;
        public LayoutParams(int w, int h) { throw new RuntimeException(); }
    }
    public static class MarginLayoutParams extends LayoutParams {
        public int leftMargin, topMargin, rightMargin, bottomMargin;
        public MarginLayoutParams(int w, int h) { super(w, h); }
    }
}
