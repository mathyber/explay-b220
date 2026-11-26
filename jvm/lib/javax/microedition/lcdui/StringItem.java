package javax.microedition.lcdui;

/* Text; a HYPERLINK is blue and underlined, a BUTTON is framed. Either one,
   or a text with commands, can be focused; OK runs its default command. */
public class StringItem extends Item {
    private String text;
    private final int appearance;
    private Font font;

    public StringItem(String label, String text) {
        this(label, text, PLAIN);
    }

    public StringItem(String label, String text, int appearanceMode) {
        super(label);
        if (appearanceMode < PLAIN || appearanceMode > BUTTON) throw new IllegalArgumentException();
        this.text = text;
        appearance = appearanceMode;
    }

    public String getText() { return text; }
    public void setText(String text) { this.text = text; changed(); }
    public int getAppearanceMode() { return appearance; }
    public void setFont(Font font) { this.font = font; changed(); }
    public Font getFont() { return font != null ? font : Font.getDefaultFont(); }

    boolean focusable() {
        return appearance != PLAIN || super.focusable();
    }

    int contentHeight(int w) {
        int h = textHeight(text, getFont(), appearance == BUTTON ? w - 8 : w);
        return appearance == BUTTON ? Math.max(h, getFont().getHeight()) + 6 : h;
    }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        if (text == null) return;
        Font f = getFont();
        if (appearance == BUTTON) {
            int h = contentHeight(w);
            g.setColor(focused ? FOCUS : 0xdddddd);
            g.fillRoundRect(x, y, w, h - 1, 6, 6);
            g.setColor(focused ? 0xffffff : TEXT);
            g.drawRoundRect(x, y, w, h - 1, 6, 6);
            textLines(g, text, f, x + 4, y + 3, w - 8, focused ? 0xffffff : TEXT);
            return;
        }
        int color = appearance == HYPERLINK ? (focused ? FOCUS : 0x0000cc) : TEXT;
        textLines(g, text, f, x, y, w, color);
        if (appearance == HYPERLINK) {
            java.util.Vector lines = new java.util.Vector();
            Screen.wrap(text, f, w, lines);
            for (int i = 0; i < lines.size(); i++) {
                int ly = y + (i + 1) * f.getHeight() - 1;
                g.drawLine(x, ly, x + f.stringWidth((String) lines.elementAt(i)), ly);
            }
        }
    }
}
