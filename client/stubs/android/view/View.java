package android.view;
public class View {
    public View(android.content.Context c) { throw new RuntimeException(); }
    public final ViewParent getParent() { throw new RuntimeException(); }
    public void setPadding(int l, int t, int r, int b) { throw new RuntimeException(); }
    public void setBackgroundColor(int c) { throw new RuntimeException(); }
    public static final int VISIBLE = 0, INVISIBLE = 4, GONE = 8;
    public void setVisibility(int v) { throw new RuntimeException(); }
    public void setClickable(boolean b) { throw new RuntimeException(); }
    public void setBackground(android.graphics.drawable.Drawable d) { throw new RuntimeException(); }
    public void setMinimumHeight(int h) { throw new RuntimeException(); }
    public void setMinimumWidth(int w) { throw new RuntimeException(); }
    public final boolean requestFocus() { throw new RuntimeException(); }
    public android.os.IBinder getWindowToken() { throw new RuntimeException(); }
    public void setAlpha(float a) { throw new RuntimeException(); }
    public void setLayoutParams(ViewGroup.LayoutParams p) { throw new RuntimeException(); }
    public boolean post(Runnable r) { throw new RuntimeException(); }
    public boolean postDelayed(Runnable r, long ms) { throw new RuntimeException(); }
    public void setFocusable(boolean b) { throw new RuntimeException(); }
    public void setOnClickListener(OnClickListener l) { throw new RuntimeException(); }
    public void setOnLongClickListener(OnLongClickListener l) { throw new RuntimeException(); }
    public void setTag(Object tag) { throw new RuntimeException(); }
    public Object getTag() { throw new RuntimeException(); }
    public void setSystemUiVisibility(int v) { throw new RuntimeException(); }
    public void setOnTouchListener(OnTouchListener l) { throw new RuntimeException(); }
    public interface OnTouchListener { boolean onTouch(View v, MotionEvent e); }
    public interface OnClickListener { void onClick(View v); }
    public interface OnLongClickListener { boolean onLongClick(View v); }
}
