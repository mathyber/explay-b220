package javax.microedition.lcdui;

/* High-level screens: a title bar and simple text layout. */
public abstract class Screen extends Displayable {
    Screen() {}

    static int wrap(String text, Font font, int width, java.util.Vector lines) {
        int start = 0;
        while (start < text.length()) {
            int end = start, lastSpace = -1;
            while (end < text.length() && text.charAt(end) != '\n'
                && font.substringWidth(text, start, end - start + 1) <= width) {
                if (text.charAt(end) == ' ') lastSpace = end;
                end++;
            }
            if (end < text.length() && text.charAt(end) != '\n' && lastSpace > start) end = lastSpace;
            if (end == start && end < text.length() && text.charAt(end) != '\n') end++;
            lines.addElement(text.substring(start, end));
            start = end;
            if (start < text.length() && (text.charAt(start) == '\n' || text.charAt(start) == ' ')) start++;
        }
        return lines.size();
    }

    int paintTitle(Graphics g) {
        g.setColor(0xffffff);
        g.fillRect(0, 0, Display.WIDTH, getHeight());
        int y = 0;
        if (title != null) {
            Font f = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_BOLD, Font.SIZE_MEDIUM);
            g.setColor(0x003366);
            g.fillRect(0, 0, Display.WIDTH, f.getHeight() + 4);
            g.setColor(0xffffff);
            g.setFont(f);
            g.drawString(title, Display.WIDTH / 2, 2, Graphics.TOP | Graphics.HCENTER);
            y = f.getHeight() + 4;
        }
        if (ticker != null) {
            // The ticker line stands still: its start is shown.
            Font f = Font.getFont(Font.FACE_SYSTEM, Font.STYLE_PLAIN, Font.SIZE_SMALL);
            g.setColor(0xffffcc);
            g.fillRect(0, y, Display.WIDTH, f.getHeight() + 2);
            g.setColor(0x000000);
            g.setFont(f);
            g.setClip(0, y, Display.WIDTH, f.getHeight() + 2);
            g.drawString(ticker.getString(), 2, y + 1, Graphics.TOP | Graphics.LEFT);
            g.setClip(0, 0, Display.WIDTH, Display.HEIGHT);
            y += f.getHeight() + 2;
        }
        return y;
    }
}
