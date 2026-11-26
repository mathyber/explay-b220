package javax.microedition.lcdui;

/* A bar from 0 to the maximum; an interactive gauge changes with left/right
   (4/6). An INDEFINITE one shows its state (running ones as a moving block). */
public class Gauge extends Item {
    public static final int INDEFINITE = -1;
    public static final int CONTINUOUS_IDLE = 0;
    public static final int INCREMENTAL_IDLE = 1;
    public static final int CONTINUOUS_RUNNING = 2;
    public static final int INCREMENTAL_UPDATING = 3;
    private static final int H = 12;

    private final boolean interactive;
    private int max, value, step;

    public Gauge(String label, boolean interactive, int maxValue, int initialValue) {
        super(label);
        this.interactive = interactive;
        setMaxValue(maxValue);
        setValue(initialValue);
    }

    public boolean isInteractive() { return interactive; }
    public int getMaxValue() { return max; }
    public int getValue() { return value; }

    public void setMaxValue(int maxValue) {
        if (maxValue == INDEFINITE ? interactive : maxValue <= 0) throw new IllegalArgumentException();
        max = maxValue;
        if (max == INDEFINITE) value = CONTINUOUS_IDLE;
        else if (value > max) value = max;
        changed();
    }

    public void setValue(int v) {
        if (max == INDEFINITE) {
            if (v < CONTINUOUS_IDLE || v > INCREMENTAL_UPDATING) throw new IllegalArgumentException();
            if (v == INCREMENTAL_UPDATING || v == CONTINUOUS_RUNNING) step++;
        } else v = Math.max(0, Math.min(max, v));
        value = v;
        changed();
    }

    boolean focusable() { return interactive || super.focusable(); }

    int contentHeight(int w) { return H + 2; }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        g.setColor(0xeeeeee);
        g.fillRect(x, y, w, H);
        g.setColor(focused ? FOCUS : 0x888888);
        g.drawRect(x, y, w - 1, H - 1);
        g.setColor(focused ? FOCUS : 0x33aa33);
        if (max == INDEFINITE) {
            if (value == CONTINUOUS_RUNNING || value == INCREMENTAL_UPDATING) {
                int block = w / 4, room = w - 4 - block;
                g.fillRect(x + 2 + (step * 8) % Math.max(1, room), y + 2, block, H - 4);
            }
            return;
        }
        g.fillRect(x + 2, y + 2, (w - 4) * value / max, H - 4);
    }

    boolean key(int kind, int code) {
        if (!interactive || kind == go1.Events.KEY_RELEASED) return false;
        int delta = code == -3 || code == Canvas.KEY_NUM4 ? -1 : code == -4 || code == Canvas.KEY_NUM6 ? 1 : 0;
        if (delta == 0) return false;
        int old = value;
        setValue(value + delta * Math.max(1, max / 10));
        if (value != old) notifyStateChanged();
        return true;
    }
}
