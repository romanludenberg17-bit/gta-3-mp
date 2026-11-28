package android.content;
public abstract class Context {
    public java.io.File getExternalFilesDir(String type) { throw new RuntimeException(); }
    public java.io.File getFilesDir() { throw new RuntimeException(); }
    public SharedPreferences getSharedPreferences(String name, int mode) { throw new RuntimeException(); }
    public static final String INPUT_METHOD_SERVICE = "input_method";
    public Object getSystemService(String name) { throw new RuntimeException(); }
    public android.content.res.Resources getResources() { throw new RuntimeException(); }
    public android.content.res.AssetManager getAssets() { throw new RuntimeException(); }
    public void startActivity(Intent i) { throw new RuntimeException(); }
}
