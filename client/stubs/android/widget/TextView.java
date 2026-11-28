package android.widget;
public class TextView extends android.view.View {
    public TextView(android.content.Context c) { super(c); }
    public final void setText(CharSequence t) { throw new RuntimeException(); }
    public final void setHint(CharSequence t) { throw new RuntimeException(); }
    public void setTextColor(int c) { throw new RuntimeException(); }
    public void setInputType(int t) { throw new RuntimeException(); }
    public void setSingleLine() { throw new RuntimeException(); }
    public void setTextSize(float s) { throw new RuntimeException(); }
    public CharSequence getText() { throw new RuntimeException(); }
}
