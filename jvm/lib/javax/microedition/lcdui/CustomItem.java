package javax.microedition.lcdui;

/* An item the application draws itself. It gets the keys while focused;
   up/down go to traverse() first and leave the item when it returns false. */
public abstract class CustomItem extends Item {
    protected static final int TRAVERSE_HORIZONTAL = 1;
    protected static final int TRAVERSE_VERTICAL = 2;
    protected static final int KEY_PRESS = 4;
    protected static final int KEY_RELEASE = 8;
    protected static final int KEY_REPEAT = 0x10;
    protected static final int POINTER_PRESS = 0x20;
    protected static final int POINTER_RELEASE = 0x40;
    protected static final int POINTER_DRAG = 0x80;
    protected static final int NONE = 0;

    private boolean inside;

    protected CustomItem(String label) {
        super(label);
    }

    public int getGameAction(int keyCode) {
        switch (keyCode) {
            case -1: case Canvas.KEY_NUM2: return Canvas.UP;
            case -2: case Canvas.KEY_NUM8: return Canvas.DOWN;
            case -3: case Canvas.KEY_NUM4: return Canvas.LEFT;
            case -4: case Canvas.KEY_NUM6: return Canvas.RIGHT;
            case -5: case Canvas.KEY_NUM5: return Canvas.FIRE;
            default: return 0;
        }
    }

    protected final int getInteractionModes() {
        return TRAVERSE_HORIZONTAL | TRAVERSE_VERTICAL | KEY_PRESS | KEY_RELEASE | KEY_REPEAT;
    }

    protected abstract int getMinContentWidth();
    protected abstract int getMinContentHeight();
    protected abstract int getPrefContentWidth(int height);
    protected abstract int getPrefContentHeight(int width);
    protected abstract void paint(Graphics g, int w, int h);

    protected void keyPressed(int keyCode) {}
    protected void keyReleased(int keyCode) {}
    protected void keyRepeated(int keyCode) {}
    protected void pointerPressed(int x, int y) {}
    protected void pointerReleased(int x, int y) {}
    protected void pointerDragged(int x, int y) {}
    protected void showNotify() {}
    protected void hideNotify() {}
    protected void sizeChanged(int w, int h) {}

    protected boolean traverse(int dir, int viewportWidth, int viewportHeight, int[] visRect_inout) {
        return false;
    }

    protected void traverseOut() {}

    protected final void invalidate() { changed(); }
    protected final void repaint() { changed(); }
    protected final void repaint(int x, int y, int w, int h) { changed(); }

    boolean focusable() { return true; }

    int contentHeight(int w) {
        return Math.max(getMinContentHeight(), getPrefContentHeight(Math.min(w, Math.max(getMinContentWidth(), getPrefContentWidth(-1)))));
    }

    private int contentWidth(int w) {
        return Math.min(w, Math.max(getMinContentWidth(), getPrefContentWidth(-1)));
    }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        int cw = contentWidth(w), ch = contentHeight(w);
        int clipX = g.getClipX(), clipY = g.getClipY(), clipW = g.getClipWidth(), clipH = g.getClipHeight();
        g.clipRect(x, y, cw, ch);
        g.translate(x, y);
        paint(g, cw, ch);
        g.translate(-x, -y);
        g.setClip(clipX, clipY, clipW, clipH);
        g.setColor(0x000000);
        g.setFont(Font.getDefaultFont());
        g.setStrokeStyle(Graphics.SOLID);
    }

    boolean key(int kind, int code) {
        int action = getGameAction(code);
        if (action == Canvas.UP || action == Canvas.DOWN || action == Canvas.LEFT || action == Canvas.RIGHT) {
            if (kind != go1.Events.KEY_PRESSED) return true;
            int w = Display.WIDTH - 4, h = contentHeight(w);
            int[] rect = {0, 0, w, h};
            if (traverse(action, w, h, rect)) {
                inside = true;
                return true;
            }
            if (action == Canvas.UP || action == Canvas.DOWN) {
                if (inside) traverseOut();
                inside = false;
                return false;
            }
        }
        if (kind == go1.Events.KEY_PRESSED) keyPressed(code);
        else if (kind == go1.Events.KEY_RELEASED) keyReleased(code);
        else keyRepeated(code);
        return true;
    }
}
