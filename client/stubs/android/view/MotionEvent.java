package android.view;
public final class MotionEvent {
    public static final int ACTION_DOWN = 0, ACTION_UP = 1, ACTION_MOVE = 2, ACTION_CANCEL = 3,
        ACTION_POINTER_DOWN = 5, ACTION_POINTER_UP = 6;
    public final int getActionMasked() { throw new RuntimeException(); }
    public final int getActionIndex() { throw new RuntimeException(); }
    public final int getPointerId(int index) { throw new RuntimeException(); }
    public final int findPointerIndex(int id) { throw new RuntimeException(); }
    public final float getX(int index) { throw new RuntimeException(); }
    public final float getY(int index) { throw new RuntimeException(); }
}
