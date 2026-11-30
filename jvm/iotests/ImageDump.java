import java.io.InputStream;
import javax.microedition.lcdui.Image;

/* Decodes /p0, /p1, ... and prints each image's size and getRGB pixels as hex, a row per line. */
public class ImageDump {
    public static void main(String[] args) throws Exception {
        for (int i = 0; ; i++) {
            InputStream in = ImageDump.class.getResourceAsStream("/p" + i);
            if (in == null) break;
            Image img;
            try { img = Image.createImage(in); } catch (Exception e) { System.out.println(i + " error " + e); continue; }
            int w = img.getWidth(), h = img.getHeight();
            System.out.println(i + " " + w + " " + h);
            int[] row = new int[w];
            for (int y = 0; y < h; y++) {
                img.getRGB(row, 0, w, 0, y, w, 1);
                StringBuffer b = new StringBuffer(w * 6);
                for (int x = 0; x < w; x++) {
                    String s = Integer.toHexString(row[x] & 0xffffff);
                    for (int k = s.length(); k < 6; k++) b.append('0');
                    b.append(s);
                }
                System.out.println(b.toString());
            }
        }
    }
}
