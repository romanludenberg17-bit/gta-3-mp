package android.widget;
public class ImageView extends android.view.View {
    public ImageView(android.content.Context c) { super(c); }
    public void setImageBitmap(android.graphics.Bitmap b) { throw new RuntimeException(); }
    public void setScaleType(ScaleType t) { throw new RuntimeException(); }
    public enum ScaleType { MATRIX, FIT_XY, FIT_START, FIT_CENTER, FIT_END, CENTER, CENTER_CROP, CENTER_INSIDE }
}
