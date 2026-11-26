package javax.microedition.lcdui;

import java.util.Vector;
import go1.Events;

/* Items stacked one per row under the title. Up/down move the focus between
   focusable items (a choice group or custom item takes them first) and scroll
   the page; OK acts on the focused item. The soft keys show the form's
   commands and those of the focused item. */
public class Form extends Screen {
    private static final int MARGIN = 2, GAP = 4, SCROLL = 16;

    private final Vector items = new Vector();
    private ItemStateListener stateListener;
    private int focus = -1, scroll;

    public Form(String title) {
        this.title = title;
    }

    public Form(String title, Item[] items) {
        this(title);
        if (items != null) for (int i = 0; i < items.length; i++) append(items[i]);
    }

    public int append(Item item) {
        insert(size(), item);
        return size() - 1;
    }

    public int append(String str) {
        if (str == null) throw new NullPointerException();
        return append(new StringItem(null, str));
    }

    public int append(Image img) {
        if (img == null) throw new NullPointerException();
        return append(new ImageItem(null, img, ImageItem.LAYOUT_DEFAULT, null));
    }

    public void insert(int n, Item item) {
        if (item == null) throw new NullPointerException();
        if (item.owner != null) throw new IllegalStateException();
        if (n < 0 || n > size()) throw new IndexOutOfBoundsException();
        item.owner = this;
        items.insertElementAt(item, n);
        if (focus >= n) focus++;
        if (focus < 0 && item.focusable()) focus = n;
        go1Changed();
    }

    public void delete(int n) {
        Item item = get(n);
        item.owner = null;
        items.removeElementAt(n);
        if (focus == n) focus = next(n - 1, 1);
        else if (focus > n) focus--;
        go1Changed();
    }

    public void deleteAll() {
        for (int i = 0; i < size(); i++) ((Item) items.elementAt(i)).owner = null;
        items.removeAllElements();
        focus = -1;
        scroll = 0;
        go1Changed();
    }

    public void set(int n, Item item) {
        if (item == null) throw new NullPointerException();
        if (item.owner != null) throw new IllegalStateException();
        get(n).owner = null;
        item.owner = this;
        items.setElementAt(item, n);
        if (focus == n && !item.focusable()) focus = next(n, 1);
        go1Changed();
    }

    public Item get(int n) {
        if (n < 0 || n >= size()) throw new IndexOutOfBoundsException();
        return (Item) items.elementAt(n);
    }

    public int size() { return items.size(); }
    public void setItemStateListener(ItemStateListener l) { stateListener = l; }

    void stateChanged(Item item) {
        if (stateListener != null) stateListener.itemStateChanged(item);
    }

    void focusItem(Item item) {
        int n = items.indexOf(item);
        if (n >= 0 && item.focusable()) {
            focus = n;
            reveal();
            go1Changed();
        }
    }

    /* Index of the next focusable item from 'from' in direction dir, or -1. */
    private int next(int from, int dir) {
        for (int i = from + dir; i >= 0 && i < size(); i += dir)
            if (get(i).focusable()) return i;
        if (dir > 0) for (int i = from; i >= 0 && i < size(); i--) if (get(i).focusable()) return i;
        return -1;
    }

    private Item focused() {
        return focus >= 0 && focus < size() ? get(focus) : null;
    }

    Vector go1SoftCommands() {
        Item item = focused();
        if (item == null || item.commands.isEmpty()) return commands;
        Vector all = new Vector();
        for (int i = 0; i < commands.size(); i++) all.addElement(commands.elementAt(i));
        for (int i = 0; i < item.commands.size(); i++)
            if (!all.contains(item.commands.elementAt(i))) all.addElement(item.commands.elementAt(i));
        return all;
    }

    boolean softKey(int type, int code) {
        if (code != -6 && code != -7) return false;
        Command c = commandFor(code == -7);
        if (c == null) return false;
        if (type == Events.KEY_PRESSED) {
            Item item = focused();
            if (item != null && item.commands.contains(c) && !commands.contains(c)) {
                if (item.commandListener != null) item.commandListener.commandAction(c, item);
            } else if (listener != null) listener.commandAction(c, this);
        }
        return true;
    }

    private int width() { return Display.WIDTH - 2 * MARGIN; }

    /* Top of item n on the page (0 is the top of the first item). */
    private int top(int n) {
        int y = 0;
        for (int i = 0; i < n; i++) y += get(i).height(width()) + GAP;
        return y;
    }

    private int pageHeight() {
        return size() == 0 ? 0 : top(size()) - GAP;
    }

    private int viewHeight() {
        return getHeight() - titleHeight();
    }

    private int titleHeight() {
        int h = 0;
        if (title != null) h += Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_MEDIUM).getHeight() + 4;
        if (ticker != null) h += Font.getFont(Font.FACE_SYSTEM, Font.STYLE_PLAIN, Font.SIZE_SMALL).getHeight() + 2;
        return h + MARGIN;
    }

    /* Scrolls so the focused part of the focused item is visible. */
    private void reveal() {
        Item item = focused();
        if (item == null) return;
        int y = top(focus), view = viewHeight();
        int a = y + item.focusTop(width()), b = y + item.focusBottom(width());
        if (b - a > view) b = a + view;
        if (a < scroll) scroll = a;
        if (b > scroll + view) scroll = b - view;
        clampScroll();
    }

    private void clampScroll() {
        scroll = Math.max(0, Math.min(scroll, pageHeight() - viewHeight()));
    }

    public void go1Key(int kind, int code) {
        if (softKey(kind, code) || kind == Events.KEY_RELEASED) return;
        Item item = focused();
        if (item != null && item.key(kind, code)) {
            reveal();
            go1Changed();
            return;
        }
        boolean up = code == -1 || code == Canvas.KEY_NUM2, down = code == -2 || code == Canvas.KEY_NUM8;
        if (up || down) {
            int dir = down ? 1 : -1, view = viewHeight();
            if (item != null) {
                // A tall item scrolls before the focus leaves it.
                int y = top(focus), h = item.height(width());
                if (down && y + h > scroll + view) { scroll += SCROLL; clampScroll(); go1Changed(); return; }
                if (up && y < scroll) { scroll -= SCROLL; clampScroll(); go1Changed(); return; }
            }
            int n = -1;
            for (int i = focus + dir; i >= 0 && i < size(); i += dir) if (get(i).focusable()) { n = i; break; }
            if (n >= 0) {
                focus = n;
                reveal();
            } else {
                scroll += dir * SCROLL;
                clampScroll();
            }
            go1Changed();
            return;
        }
        if ((code == -5 || code == Canvas.KEY_NUM5) && kind == Events.KEY_PRESSED && item != null) {
            item.select();
            go1Changed();
        }
    }

    public void go1Paint(Graphics g) {
        int y0 = paintTitle(g) + MARGIN;
        int view = getHeight() - y0;
        clampScroll();
        int y = y0 - scroll;
        for (int i = 0; i < size(); i++) {
            Item item = get(i);
            int h = item.height(width());
            if (y + h > y0 && y < y0 + view) {
                g.setClip(0, Math.max(y0, y), Display.WIDTH, Math.min(y0 + view, y + h) - Math.max(y0, y));
                item.paint(g, MARGIN, y, width(), i == focus);
            }
            y += h + GAP;
        }
        g.setClip(0, 0, Display.WIDTH, Display.HEIGHT);
        int page = pageHeight();
        if (page > view) {
            // Scroll position at the right edge.
            int bar = Math.max(8, view * view / page);
            g.setColor(0xbbbbbb);
            g.fillRect(Display.WIDTH - 2, y0 + (view - bar) * scroll / Math.max(1, page - view), 2, bar);
        }
        paintCommands(g);
    }
}
