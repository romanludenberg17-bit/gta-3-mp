package android.app;
public class Activity extends android.content.Context {
    public void runOnUiThread(Runnable r) { throw new RuntimeException(); }
    public void addContentView(android.view.View v, android.view.ViewGroup.LayoutParams p) { throw new RuntimeException(); }
    public boolean isFinishing() { throw new RuntimeException(); }
    public android.view.Window getWindow() { throw new RuntimeException(); }
}
