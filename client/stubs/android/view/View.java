package android.view;
public class View {
    public View(android.content.Context c) { throw new RuntimeException(); }
    public final ViewParent getParent() { throw new RuntimeException(); }
    public void setPadding(int l, int t, int r, int b) { throw new RuntimeException(); }
    public void setBackgroundColor(int c) { throw new RuntimeException(); }
    public void setOnClickListener(OnClickListener l) { throw new RuntimeException(); }
    public void setOnLongClickListener(OnLongClickListener l) { throw new RuntimeException(); }
    public interface OnClickListener { void onClick(View v); }
    public interface OnLongClickListener { boolean onLongClick(View v); }
}
