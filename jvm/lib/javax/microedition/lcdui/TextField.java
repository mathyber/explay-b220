package javax.microedition.lcdui;

/* An edit line. OK (or any digit, '*' or '#') opens the full-screen TextBox
   editor with the same constraints; its OK puts the text back, Back drops it. */
public class TextField extends Item {
    public static final int ANY = 0;
    public static final int EMAILADDR = 1;
    public static final int NUMERIC = 2;
    public static final int PHONENUMBER = 3;
    public static final int URL = 4;
    public static final int DECIMAL = 5;
    public static final int CONSTRAINT_MASK = 0xffff;
    public static final int PASSWORD = 0x10000;
    public static final int UNEDITABLE = 0x20000;
    public static final int SENSITIVE = 0x40000;
    public static final int NON_PREDICTIVE = 0x80000;
    public static final int INITIAL_CAPS_WORD = 0x100000;
    public static final int INITIAL_CAPS_SENTENCE = 0x200000;

    private static final Command DONE = new Command("OK", Command.OK, 1);
    private static final Command BACK = new Command("Назад", Command.BACK, 1);

    private String text = "";
    private int maxSize, constraints;

    public TextField(String label, String text, int maxSize, int constraints) {
        super(label);
        if (maxSize <= 0) throw new IllegalArgumentException();
        this.maxSize = maxSize;
        setConstraints(constraints);
        setString(text);
    }

    public String getString() { return text; }

    public void setString(String s) {
        if (s != null && s.length() > maxSize) throw new IllegalArgumentException();
        text = s == null ? "" : s;
        changed();
    }

    public int getChars(char[] data) {
        text.getChars(0, text.length(), data, 0);
        return text.length();
    }

    public void setChars(char[] data, int offset, int length) {
        setString(data == null ? "" : new String(data, offset, length));
    }

    public void insert(String s, int position) {
        if (text.length() + s.length() > maxSize) throw new IllegalArgumentException();
        position = Math.max(0, Math.min(position, text.length()));
        setString(text.substring(0, position) + s + text.substring(position));
    }

    public void insert(char[] data, int offset, int length, int position) {
        insert(new String(data, offset, length), position);
    }

    public void delete(int offset, int length) {
        if (offset < 0 || length < 0 || offset + length > text.length()) throw new StringIndexOutOfBoundsException();
        setString(text.substring(0, offset) + text.substring(offset + length));
    }

    public int getMaxSize() { return maxSize; }

    public int setMaxSize(int size) {
        if (size <= 0) throw new IllegalArgumentException();
        maxSize = size;
        if (text.length() > size) setString(text.substring(0, size));
        return size;
    }

    public int size() { return text.length(); }
    public int getCaretPosition() { return text.length(); }

    public void setConstraints(int constraints) {
        int kind = constraints & CONSTRAINT_MASK;
        if (kind > DECIMAL) throw new IllegalArgumentException();
        this.constraints = constraints;
        changed();
    }

    public int getConstraints() { return constraints; }
    public void setInitialInputMode(String characterSubset) {}

    boolean focusable() { return true; }

    int contentHeight(int w) {
        return Font.getDefaultFont().getHeight() + 6;
    }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        int h = contentHeight(w);
        g.setColor(0xffffff);
        g.fillRect(x, y, w, h - 1);
        g.setColor(focused ? FOCUS : 0x888888);
        g.drawRect(x, y, w - 1, h - 2);
        if (focused) g.drawRect(x + 1, y + 1, w - 3, h - 4);
        String shown = text;
        if ((constraints & PASSWORD) != 0) {
            StringBuffer stars = new StringBuffer();
            for (int i = 0; i < text.length(); i++) stars.append('*');
            shown = stars.toString();
        }
        g.setClip(x + 3, y, w - 6, h);
        g.setFont(Font.getDefaultFont());
        g.setColor((constraints & UNEDITABLE) != 0 ? 0x777777 : TEXT);
        g.drawString(shown, x + 3, y + 3, Graphics.TOP | Graphics.LEFT);
    }

    boolean key(int kind, int code) {
        if (kind != go1.Events.KEY_PRESSED) return false;
        if ((code >= Canvas.KEY_NUM0 && code <= Canvas.KEY_NUM9) || code == Canvas.KEY_STAR || code == Canvas.KEY_POUND) {
            edit(code);
            return true;
        }
        return false;
    }

    void select() {
        if (defaultCommand != null && commandListener != null) commandListener.commandAction(defaultCommand, this);
        else edit(0);
    }

    /* The full-screen editor; a key that opened it is typed into it. */
    private void edit(int firstKey) {
        final Display display = display();
        if (display == null || (constraints & UNEDITABLE) != 0) return;
        final Form form = owner;
        final TextBox box = new TextBox(label == null ? "" : label, text, maxSize, constraints & ~UNEDITABLE);
        box.addCommand(DONE);
        box.addCommand(BACK);
        box.setCommandListener(new CommandListener() {
            public void commandAction(Command c, Displayable d) {
                if (c == DONE && !box.getString().equals(text)) {
                    setString(box.getString());
                    notifyStateChanged();
                }
                display.setCurrent(form);
            }
        });
        display.setCurrent(box);
        if (firstKey != 0) box.go1Key(go1.Events.KEY_PRESSED, firstKey);
    }
}
