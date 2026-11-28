package android.view;
public final class MotionEvent {
    public static final int ACTION_DOWN = 0, ACTION_UP = 1, ACTION_MOVE = 2, ACTION_CANCEL = 3,
        ACTION_POINTER_DOWN = 5, ACTION_POINTER_UP = 6, ACTION_POINTER_INDEX_SHIFT = 8;
    public final int getActionMasked() { throw new RuntimeException(); }
    public final int getActionIndex() { throw new RuntimeException(); }
    public final int getPointerId(int index) { throw new RuntimeException(); }
    public final int findPointerIndex(int id) { throw new RuntimeException(); }
    public final int getPointerCount() { throw new RuntimeException(); }
    public final float getX(int index) { throw new RuntimeException(); }
    public final float getY(int index) { throw new RuntimeException(); }
    public final void getPointerProperties(int index, PointerProperties out) { throw new RuntimeException(); }
    public final void getPointerCoords(int index, PointerCoords out) { throw new RuntimeException(); }
    public final long getDownTime() { throw new RuntimeException(); }
    public final long getEventTime() { throw new RuntimeException(); }
    public final int getMetaState() { throw new RuntimeException(); }
    public final int getButtonState() { throw new RuntimeException(); }
    public final float getXPrecision() { throw new RuntimeException(); }
    public final float getYPrecision() { throw new RuntimeException(); }
    public final int getDeviceId() { throw new RuntimeException(); }
    public final int getEdgeFlags() { throw new RuntimeException(); }
    public final int getSource() { throw new RuntimeException(); }
    public final int getFlags() { throw new RuntimeException(); }
    public final void recycle() { throw new RuntimeException(); }
    public static MotionEvent obtain(MotionEvent other) { throw new RuntimeException(); }
    public static MotionEvent obtain(long downTime, long eventTime, int action, int pointerCount,
            PointerProperties[] props, PointerCoords[] coords, int metaState, int buttonState,
            float xPrecision, float yPrecision, int deviceId, int edgeFlags, int source, int flags) {
        throw new RuntimeException();
    }
    public static final class PointerProperties {
        public int id, toolType;
        public PointerProperties() { throw new RuntimeException(); }
    }
    public static final class PointerCoords {
        public float x, y, pressure, size;
        public PointerCoords() { throw new RuntimeException(); }
    }
}
