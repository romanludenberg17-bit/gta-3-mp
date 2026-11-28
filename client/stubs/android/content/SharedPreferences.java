package android.content;
public interface SharedPreferences {
    String getString(String key, String def);
    int getInt(String key, int def);
    float getFloat(String key, float def);
    Editor edit();
    interface Editor {
        Editor putString(String k, String v);
        Editor putInt(String k, int v);
        Editor putFloat(String k, float v);
        Editor remove(String k);
        boolean commit();
    }
}
