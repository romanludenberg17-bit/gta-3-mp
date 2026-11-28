package android.view;
public interface WindowManager {
    public static class LayoutParams extends ViewGroup.LayoutParams {
        public int layoutInDisplayCutoutMode;
        public LayoutParams() { super(0, 0); }
    }
}
