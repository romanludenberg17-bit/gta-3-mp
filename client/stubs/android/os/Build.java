package android.os;
public class Build {
    public static final String MODEL = s(), MANUFACTURER = s();
    private static String s() { throw new RuntimeException(); }
    public static class VERSION {
        public static final int SDK_INT = i();
        public static final String RELEASE = s();
        private static int i() { throw new RuntimeException(); }
    }
}
