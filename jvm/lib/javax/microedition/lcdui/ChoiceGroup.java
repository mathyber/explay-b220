package javax.microedition.lcdui;

import java.util.Vector;

/* Radio buttons (EXCLUSIVE), check boxes (MULTIPLE) or one line that opens a
   list (POPUP). Up/down move inside the group; at its ends the form moves on. */
public class ChoiceGroup extends Item implements Choice {
    private static final int ROW = 18;

    private final int type;
    private final Vector strings = new Vector(), images = new Vector(), fonts = new Vector();
    private boolean[] selected = new boolean[4];
    private int cursor, fit;

    public ChoiceGroup(String label, int choiceType) {
        this(label, choiceType, new String[0], null);
    }

    public ChoiceGroup(String label, int choiceType, String[] stringElements, Image[] imageElements) {
        super(label);
        if (choiceType != EXCLUSIVE && choiceType != MULTIPLE && choiceType != POPUP) throw new IllegalArgumentException();
        if (stringElements == null) throw new NullPointerException();
        if (imageElements != null && imageElements.length != stringElements.length) throw new IllegalArgumentException();
        type = choiceType;
        for (int i = 0; i < stringElements.length; i++) append(stringElements[i], imageElements == null ? null : imageElements[i]);
    }

    private void check(int n, int limit) {
        if (n < 0 || n >= limit) throw new IndexOutOfBoundsException();
    }

    public int size() { return strings.size(); }
    public String getString(int n) { check(n, size()); return (String) strings.elementAt(n); }
    public Image getImage(int n) { check(n, size()); return (Image) images.elementAt(n); }

    public int append(String s, Image image) {
        insert(size(), s, image);
        return size() - 1;
    }

    public void insert(int n, String s, Image image) {
        if (s == null) throw new NullPointerException();
        check(n, size() + 1);
        strings.insertElementAt(s, n);
        images.insertElementAt(image, n);
        fonts.insertElementAt(null, n);
        boolean[] next = new boolean[Math.max(selected.length, size())];
        System.arraycopy(selected, 0, next, 0, n);
        System.arraycopy(selected, n, next, n + 1, size() - 1 - n);
        selected = next;
        if (type != MULTIPLE && size() == 1) selected[0] = true;
        changed();
    }

    public void delete(int n) {
        check(n, size());
        boolean was = selected[n];
        strings.removeElementAt(n);
        images.removeElementAt(n);
        fonts.removeElementAt(n);
        System.arraycopy(selected, n + 1, selected, n, selected.length - n - 1);
        selected[selected.length - 1] = false;
        if (cursor >= size()) cursor = Math.max(0, size() - 1);
        if (was && type != MULTIPLE && size() > 0) selected[Math.min(n, size() - 1)] = true;
        changed();
    }

    public void deleteAll() {
        strings.removeAllElements();
        images.removeAllElements();
        fonts.removeAllElements();
        selected = new boolean[4];
        cursor = 0;
        changed();
    }

    public void set(int n, String s, Image image) {
        check(n, size());
        if (s == null) throw new NullPointerException();
        strings.setElementAt(s, n);
        images.setElementAt(image, n);
        changed();
    }

    public boolean isSelected(int n) { check(n, size()); return selected[n]; }

    public int getSelectedIndex() {
        if (type == MULTIPLE) return -1;
        for (int i = 0; i < size(); i++) if (selected[i]) return i;
        return -1;
    }

    public int getSelectedFlags(boolean[] flags) {
        if (flags.length < size()) throw new IllegalArgumentException();
        int count = 0;
        for (int i = 0; i < flags.length; i++) {
            flags[i] = i < size() && selected[i];
            if (flags[i]) count++;
        }
        return count;
    }

    public void setSelectedIndex(int n, boolean on) {
        check(n, size());
        if (type == MULTIPLE) selected[n] = on;
        else if (on) {
            for (int i = 0; i < size(); i++) selected[i] = i == n;
            cursor = n;
        }
        changed();
    }

    public void setSelectedFlags(boolean[] flags) {
        if (flags.length < size()) throw new IllegalArgumentException();
        if (type == MULTIPLE) {
            for (int i = 0; i < size(); i++) selected[i] = flags[i];
            changed();
        } else {
            int first = 0;
            while (first < size() && !flags[first]) first++;
            if (size() > 0) setSelectedIndex(first < size() ? first : 0, true);
        }
    }

    public void setFitPolicy(int policy) { fit = policy; }
    public int getFitPolicy() { return fit; }
    public void setFont(int n, Font font) { check(n, size()); fonts.setElementAt(font, n); changed(); }

    public Font getFont(int n) {
        check(n, size());
        Font f = (Font) fonts.elementAt(n);
        return f != null ? f : Font.getDefaultFont();
    }

    boolean focusable() { return size() > 0 || super.focusable(); }

    int contentHeight(int w) {
        return type == POPUP ? ROW + 2 : size() * ROW;
    }

    int focusTop(int w) { return type == POPUP ? 0 : labelHeight(w) + cursor * ROW; }
    int focusBottom(int w) { return type == POPUP ? height(w) : labelHeight(w) + (cursor + 1) * ROW; }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        if (type == POPUP) {
            int h = ROW + 2;
            g.setColor(0xffffff);
            g.fillRect(x, y, w, h - 1);
            g.setColor(focused ? FOCUS : 0x888888);
            g.drawRect(x, y, w - 1, h - 2);
            int n = getSelectedIndex();
            if (n >= 0) row(g, n, x + 3, y + 1, w - 18, false);
            g.setColor(focused ? FOCUS : 0x555555);
            int ax = x + w - 12, ay = y + h / 2 - 2;
            g.fillTriangle(ax, ay, ax + 8, ay, ax + 4, ay + 5);
            return;
        }
        for (int i = 0; i < size(); i++) {
            int ry = y + i * ROW;
            boolean here = focused && i == cursor;
            if (here) {
                g.setColor(FOCUS);
                g.fillRect(x, ry, w, ROW);
            }
            g.setColor(here ? 0xffffff : TEXT);
            if (type == EXCLUSIVE) g.drawArc(x + 2, ry + 4, 9, 9, 0, 360);
            else g.drawRect(x + 2, ry + 4, 9, 9);
            if (selected[i]) g.fillRect(x + 5, ry + 7, 4, 4);
            row(g, i, x + 16, ry, w - 16, here);
        }
    }

    private void row(Graphics g, int i, int x, int y, int w, boolean here) {
        Image image = (Image) images.elementAt(i);
        if (image != null) {
            g.drawImage(image, x, y + ROW / 2, Graphics.LEFT | Graphics.VCENTER);
            x += image.getWidth() + 3;
        }
        Font f = getFont(i);
        g.setFont(f);
        g.setColor(here ? 0xffffff : TEXT);
        g.drawString(getString(i), x, y + (ROW - f.getHeight()) / 2, Graphics.TOP | Graphics.LEFT);
    }

    boolean key(int kind, int code) {
        if (kind == go1.Events.KEY_RELEASED || type == POPUP || size() == 0) return false;
        if (code == -1 || code == Canvas.KEY_NUM2) {
            if (cursor == 0) return false;
            cursor--;
            return true;
        }
        if (code == -2 || code == Canvas.KEY_NUM8) {
            if (cursor >= size() - 1) return false;
            cursor++;
            return true;
        }
        return false;
    }

    void select() {
        if (size() == 0) {
            super.select();
            return;
        }
        if (type == POPUP) {
            popup();
            return;
        }
        if (type == MULTIPLE) selected[cursor] = !selected[cursor];
        else setSelectedIndex(cursor, true);
        changed();
        notifyStateChanged();
    }

    private void popup() {
        final Display display = display();
        if (display == null) return;
        final Form form = owner;
        String[] items = new String[size()];
        Image[] pictures = new Image[size()];
        for (int i = 0; i < size(); i++) {
            items[i] = getString(i);
            pictures[i] = getImage(i);
        }
        final List list = new List(label == null ? "" : label, List.IMPLICIT, items, pictures);
        int current = getSelectedIndex();
        if (current >= 0) list.setSelectedIndex(current, true);
        final Command back = new Command("Назад", Command.BACK, 1);
        list.addCommand(back);
        list.setCommandListener(new CommandListener() {
            public void commandAction(Command c, Displayable d) {
                if (c != back) {
                    int n = list.getSelectedIndex();
                    if (n >= 0 && n != getSelectedIndex()) {
                        setSelectedIndex(n, true);
                        notifyStateChanged();
                    }
                }
                display.setCurrent(form);
            }
        });
        display.setCurrent(list);
    }
}
