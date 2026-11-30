import java.io.InputStream;
import java.util.Vector;
import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* /p0, /p2, /p4 are palette PNGs and /p1, /p3, /p5 the same pictures as RGBA
   (opaque palette, alpha 0/255 only, partial alpha). Drawing either image of
   a pair with every transform (drawRegion, createImage of a region) over a
   pattern must give the same pixels: from the indices, from the RGB565 copy a
   palette image makes while there is memory, and after the collector dropped
   that copy under memory pressure. Prints one line per check. */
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

    static void compare(String pass, Image palette, Image rgba) {
        System.out.println(pass + " getRGB " + same(pixels(palette), pixels(rgba)));
        for (int transform = 0; transform < 8; transform++) {
            System.out.println(pass + " drawRegion " + transform + " " + same(drawn(palette, transform, false), drawn(rgba, transform, false)));
            System.out.println(pass + " region " + transform + " " + same(drawn(palette, transform, true), drawn(rgba, transform, true)));
        }
    }

    public static void main(String[] args) throws Exception {
        for (int pair = 0; pair < 3; pair++) {
            Image palette = load("/p" + (2 * pair)), rgba = load("/p" + (2 * pair + 1));
            compare(pair + " indices", palette, rgba);   /* first draws: copies made if they can be */
            compare(pair + " copy", palette, rgba);
            Vector filler = new Vector();
            try {
                while (true) filler.addElement(new byte[4096]);
            } catch (OutOfMemoryError e) {
                filler = null;
            }
            compare(pair + " dropped", palette, rgba);
        }
        Image part = Image.createImage(load("/p0"), 1, 1, 9, 5, 5);
        System.out.println("region size " + part.getWidth() + "x" + part.getHeight() + " " + part.isMutable());
    }
}
