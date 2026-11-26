package javax.microedition.lcdui;

/* Empty space; never focused, takes no label or commands. */
public class Spacer extends Item {
    private int minWidth, minHeight;

    public Spacer(int minWidth, int minHeight) {
        super(null);
        setMinimumSize(minWidth, minHeight);
    }

    public void setMinimumSize(int minWidth, int minHeight) {
        if (minWidth < 0 || minHeight < 0) throw new IllegalArgumentException();
        this.minWidth = minWidth;
        this.minHeight = minHeight;
        changed();
    }

    public int getMinimumWidth() { return minWidth; }
    public void setLabel(String label) { throw new IllegalStateException(); }
    public void addCommand(Command c) { throw new IllegalStateException(); }
    public void setDefaultCommand(Command c) { throw new IllegalStateException(); }

    int contentHeight(int w) { return minHeight; }
    void paintContent(Graphics g, int x, int y, int w, boolean focused) {}
}
