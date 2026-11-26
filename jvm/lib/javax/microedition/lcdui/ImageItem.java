package javax.microedition.lcdui;

/* An image (or its alternative text when there is none). */
public class ImageItem extends Item {
    private Image image;
    private String altText;
    private final int appearance;

    public ImageItem(String label, Image image, int layout, String altText) {
        this(label, image, layout, altText, PLAIN);
    }

    public ImageItem(String label, Image image, int layout, String altText, int appearanceMode) {
        super(label);
        if (appearanceMode < PLAIN || appearanceMode > BUTTON) throw new IllegalArgumentException();
        if (image != null && image.isMutable()) image = Image.createImage(image);
        this.image = image;
        this.altText = altText;
        this.layout = layout;
        appearance = appearanceMode;
    }

    public Image getImage() { return image; }

    public void setImage(Image image) {
        this.image = image != null && image.isMutable() ? Image.createImage(image) : image;
        changed();
    }

    public String getAltText() { return altText; }
    public void setAltText(String text) { altText = text; changed(); }
    public int getAppearanceMode() { return appearance; }

    boolean focusable() {
        return appearance != PLAIN || super.focusable();
    }

    int contentHeight(int w) {
        if (image != null) return image.getHeight() + (appearance == BUTTON ? 4 : 0);
        return textHeight(altText, Font.getDefaultFont(), w);
    }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        if (image == null) {
            if (altText != null) textLines(g, altText, Font.getDefaultFont(), x, y, w, TEXT);
            return;
        }
        int ix = x;
        int align = layout & LAYOUT_CENTER;
        if (align == LAYOUT_CENTER) ix = x + (w - image.getWidth()) / 2;
        else if (align == LAYOUT_RIGHT) ix = x + w - image.getWidth();
        if (appearance == BUTTON) {
            g.setColor(focused ? FOCUS : 0x999999);
            g.drawRect(ix, y, image.getWidth() + 3, image.getHeight() + 3);
            ix += 2;
            y += 2;
        }
        g.drawImage(image, ix, y, Graphics.TOP | Graphics.LEFT);
    }
}
