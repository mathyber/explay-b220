package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;

/* Ordered layers (index 0 is on top) drawn through a view window (MIDP 2.0). */
public class LayerManager {
    private Layer[] layers = new Layer[4];
    private int count;
    private int viewX, viewY, viewWidth = Integer.MAX_VALUE, viewHeight = Integer.MAX_VALUE;

    public LayerManager() {}

    public void append(Layer l) {
        remove(l);
        insertAt(l, count);
    }

    public void insert(Layer l, int index) {
        if (l == null) throw new NullPointerException();
        int at = indexOf(l);
        if (at >= 0) {
            if (index < 0 || index >= count) throw new IndexOutOfBoundsException();
            removeAt(at);
        } else if (index < 0 || index > count) throw new IndexOutOfBoundsException();
        insertAt(l, index);
    }

    public Layer getLayerAt(int index) {
        if (index < 0 || index >= count) throw new IndexOutOfBoundsException();
        return layers[index];
    }

    public int getSize() { return count; }

    public void remove(Layer l) {
        if (l == null) throw new NullPointerException();
        int at = indexOf(l);
        if (at >= 0) removeAt(at);
    }

    public void setViewWindow(int x, int y, int width, int height) {
        if (width < 0 || height < 0) throw new IllegalArgumentException();
        viewX = x;
        viewY = y;
        viewWidth = width;
        viewHeight = height;
    }

    /* The view window's top left corner lands at (x, y); the bottom layer is drawn first. */
    public void paint(Graphics g, int x, int y) {
        int clipX = g.getClipX(), clipY = g.getClipY(), clipW = g.getClipWidth(), clipH = g.getClipHeight();
        // The default window is Integer.MAX_VALUE wide: keep x + width from overflowing.
        g.clipRect(x, y, Math.min(viewWidth, 0x3fffffff), Math.min(viewHeight, 0x3fffffff));
        g.translate(x - viewX, y - viewY);
        for (int i = count - 1; i >= 0; i--)
            if (layers[i].isVisible()) layers[i].paint(g);
        g.translate(viewX - x, viewY - y);
        g.setClip(clipX, clipY, clipW, clipH);
    }

    private int indexOf(Layer l) {
        for (int i = 0; i < count; i++) if (layers[i] == l) return i;
        return -1;
    }

    private void insertAt(Layer l, int index) {
        if (l == null) throw new NullPointerException();
        if (count == layers.length) {
            Layer[] more = new Layer[layers.length * 2];
            System.arraycopy(layers, 0, more, 0, count);
            layers = more;
        }
        System.arraycopy(layers, index, layers, index + 1, count - index);
        layers[index] = l;
        count++;
    }

    private void removeAt(int index) {
        System.arraycopy(layers, index + 1, layers, index, count - index - 1);
        layers[--count] = null;
    }
}
