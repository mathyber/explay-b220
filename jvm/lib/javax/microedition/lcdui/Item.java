package javax.microedition.lcdui;

import java.util.Vector;

/* A Form element: an optional bold label above its content. The form stacks
   items one per row (layout hints are kept but not applied). Focusable items
   take keys while focused; OK runs the default command or the item's action. */
public abstract class Item {
    public static final int LAYOUT_DEFAULT = 0;
    public static final int LAYOUT_LEFT = 1;
    public static final int LAYOUT_RIGHT = 2;
    public static final int LAYOUT_CENTER = 3;
    public static final int LAYOUT_TOP = 0x10;
    public static final int LAYOUT_BOTTOM = 0x20;
    public static final int LAYOUT_VCENTER = 0x30;
    public static final int LAYOUT_NEWLINE_BEFORE = 0x100;
    public static final int LAYOUT_NEWLINE_AFTER = 0x200;
    public static final int LAYOUT_SHRINK = 0x400;
    public static final int LAYOUT_EXPAND = 0x800;
    public static final int LAYOUT_VSHRINK = 0x1000;
    public static final int LAYOUT_VEXPAND = 0x2000;
    public static final int LAYOUT_2 = 0x4000;
    public static final int PLAIN = 0;
    public static final int HYPERLINK = 1;
    public static final int BUTTON = 2;

    static final Font LABEL_FONT = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_SMALL);
    static final int TEXT = 0x000000, FOCUS = 0x3366cc;

    String label;
    int layout;
    Form owner;
    final Vector commands = new Vector();
    ItemCommandListener commandListener;
    Command defaultCommand;
    private int preferredWidth = -1, preferredHeight = -1;

    Item(String label) {
        this.label = label;
    }

    public String getLabel() { return label; }
    public void setLabel(String label) { this.label = label; changed(); }
    public int getLayout() { return layout; }
    public void setLayout(int layout) { this.layout = layout; changed(); }

    public void addCommand(Command c) {
        if (c == null) throw new NullPointerException();
        if (!commands.contains(c)) commands.addElement(c);
        changed();
    }

    public void removeCommand(Command c) {
        commands.removeElement(c);
        if (c == defaultCommand) defaultCommand = null;
        changed();
    }

    public void setItemCommandListener(ItemCommandListener l) { commandListener = l; }

    public void setDefaultCommand(Command c) {
        defaultCommand = c;
        if (c != null) addCommand(c);
    }

    public int getPreferredWidth() { return preferredWidth >= 0 ? preferredWidth : Display.WIDTH - 4; }
    public int getPreferredHeight() { return preferredHeight >= 0 ? preferredHeight : height(Display.WIDTH - 4); }
    public int getMinimumWidth() { return 16; }
    public int getMinimumHeight() { return height(Display.WIDTH - 4); }

    public void setPreferredSize(int width, int height) {
        if (width < -1 || height < -1) throw new IllegalArgumentException();
        preferredWidth = width;
        preferredHeight = height;
        changed();
    }

    public void notifyStateChanged() {
        if (owner != null) owner.stateChanged(this);
    }

    void changed() {
        if (owner != null) owner.go1Changed();
    }

    Display display() {
        return owner == null ? null : owner.display;
    }

    /* Layout and drawing used by Form, for a content width w. */
    int labelHeight(int w) {
        if (label == null || label.length() == 0) return 0;
        return Screen.wrap(label, LABEL_FONT, w, new Vector()) * LABEL_FONT.getHeight();
    }

    abstract int contentHeight(int w);

    final int height(int w) {
        return labelHeight(w) + contentHeight(w);
    }

    final void paint(Graphics g, int x, int y, int w, boolean focused) {
        if (label != null && label.length() > 0) {
            Vector lines = new Vector();
            Screen.wrap(label, LABEL_FONT, w, lines);
            g.setFont(LABEL_FONT);
            g.setColor(focused ? FOCUS : TEXT);
            for (int i = 0; i < lines.size(); i++)
                g.drawString((String) lines.elementAt(i), x, y + i * LABEL_FONT.getHeight(), Graphics.TOP | Graphics.LEFT);
            y += lines.size() * LABEL_FONT.getHeight();
        }
        paintContent(g, x, y, w, focused);
    }

    abstract void paintContent(Graphics g, int x, int y, int w, boolean focused);

    boolean focusable() {
        return !commands.isEmpty();
    }

    /* Keys while focused (navigation included); true when the item used the key. */
    boolean key(int kind, int code) {
        return false;
    }

    /* OK on the focused item. */
    void select() {
        if (defaultCommand != null && commandListener != null) commandListener.commandAction(defaultCommand, this);
    }

    /* Part of the item that must be visible while it is focused, relative to its top. */
    int focusTop(int w) { return 0; }
    int focusBottom(int w) { return height(w); }

    static void textLines(Graphics g, String text, Font font, int x, int y, int w, int color) {
        Vector lines = new Vector();
        Screen.wrap(text, font, w, lines);
        g.setFont(font);
        g.setColor(color);
        for (int i = 0; i < lines.size(); i++)
            g.drawString((String) lines.elementAt(i), x, y + i * font.getHeight(), Graphics.TOP | Graphics.LEFT);
    }

    static int textHeight(String text, Font font, int w) {
        if (text == null || text.length() == 0) return 0;
        return Screen.wrap(text, font, w, new Vector()) * font.getHeight();
    }
}
