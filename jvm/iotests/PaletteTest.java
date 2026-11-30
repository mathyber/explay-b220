import java.io.InputStream;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* /p0 is a palette PNG and /p1 the same picture as RGBA: drawing either one
   with every transform (drawRegion, createImage of a region) over a pattern
   must give the same pixels. Prints one line per check. */
public class PaletteTest {
    static Image load(String name) throws Exception {
        InputStream in = PaletteTest.class.getResourceAsStream(name);
        return Image.createImage(in);
    }

    static int[] pixels(Image img) {
        int[] rgb = new int[img.getWidth() * img.getHeight()];
        img.getRGB(rgb, 0, img.getWidth(), 0, 0, img.getWidth(), img.getHeight());
        return rgb;
    }

    static int[] drawn(Image source, int transform, boolean region) {
        Image target = Image.createImage(60, 60);
        Graphics g = target.getGraphics();
        for (int y = 0; y < 60; y += 6) {
            g.setColor((y * 4) << 16 | 0x3060);
            g.fillRect(0, y, 60, 3);
        }
        g.setClip(3, 2, 50, 55);
        if (region) {
            Image part = Image.createImage(source, 2, 3, 17, 11, transform);
            g.drawImage(part, 7, 9, Graphics.TOP | Graphics.LEFT);
        } else {
            g.drawRegion(source, 2, 3, 17, 11, transform, 7, 9, Graphics.TOP | Graphics.LEFT);
        }
        return pixels(target);
    }

    static boolean same(int[] a, int[] b) {
        if (a.length != b.length) return false;
        for (int i = 0; i < a.length; i++) if (a[i] != b[i]) return false;
        return true;
    }

    public static void main(String[] args) throws Exception {
        Image palette = load("/p0"), rgba = load("/p1");
        System.out.println("getRGB " + same(pixels(palette), pixels(rgba)));
        for (int transform = 0; transform < 8; transform++) {
            System.out.println("drawRegion " + transform + " " + same(drawn(palette, transform, false), drawn(rgba, transform, false)));
            System.out.println("region " + transform + " " + same(drawn(palette, transform, true), drawn(rgba, transform, true)));
        }
        Image part = Image.createImage(palette, 1, 1, 9, 5, 5);
        System.out.println("region size " + part.getWidth() + "x" + part.getHeight() + " " + part.isMutable());
    }
}
