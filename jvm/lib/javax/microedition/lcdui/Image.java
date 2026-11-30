package javax.microedition.lcdui;

import go1.Draw;
import java.io.IOException;
import java.io.InputStream;

/* RGB565 pixels with optional alpha (fields used by go1.Draw): a byte per pixel,
   or, in immutable images whose alpha is only 0 and 255, a bit per pixel.
   An immutable image from a palette PNG keeps a byte per pixel instead: indices
   into palette (RGB565), and alpha then holds the alpha of each palette entry
   (null: opaque). Games' sprites are almost all palette PNGs; this halves their
   memory (FIFA 09: 1.17 MB of pixels).
   Drawing a palette pixel costs several times a copied RGB565 one, so while the
   heap has room a palette image also gets pixels (RGB565) and, if transparent,
   mask (a bit per pixel) when it is drawn, and is drawn from those (midp.c,
   draw_region). The collector drops them again (pixels, mask = null) before it
   would report OutOfMemoryError (heap.c). Palettes with partial alpha are always
   drawn from the indices; for a palette image alphaBits marks that. */
public class Image {
    short[] pixels;
    byte[] alpha;
    boolean alphaBits;
    byte[] indices;
    short[] palette;
    byte[] mask;
    int width;
    int height;
    private boolean mutable;

    private Image() {}

    public static Image createImage(int w, int h) {
        if (w <= 0 || h <= 0) throw new IllegalArgumentException();
        Image img = new Image();
        img.width = w;
        img.height = h;
        img.pixels = new short[w * h];
        /* White: one pixel, then doubling copies. */
        short[] p = img.pixels;
        p[0] = (short) 0xffff;
        for (int n = 1; n < p.length; n += n) System.arraycopy(p, 0, p, n, Math.min(n, p.length - n));
        img.mutable = true;
        return img;
    }

    public static Image createImage(Image source) {
        if (!source.mutable) return source;
        Image img = new Image();
        img.width = source.width;
        img.height = source.height;
        img.pixels = new short[source.pixels.length];
        System.arraycopy(source.pixels, 0, img.pixels, 0, img.pixels.length);
        return img;
    }

    public static Image createImage(Image source, int x, int y, int w, int h, int transform) {
        if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > source.width || y + h > source.height
            || transform < 0 || transform > 7) throw new IllegalArgumentException();
        Image img = new Image();
        img.width = transform >= 4 ? h : w;
        img.height = transform >= 4 ? w : h;
        if (source.indices != null && !source.mutable) {
            /* A region of a palette image stays a palette image (sprite sheets). */
            img.palette = source.palette;
            img.alpha = source.alpha;
            img.indices = regionIndices(source, x, y, w, h, transform, img.width, img.height);
            return img;
        }
        img.pixels = new short[img.width * img.height];
        if (source.alpha != null) img.alpha = new byte[img.pixels.length];
        Draw.drawRegion(img, source, x, y, w, h, transform, 0, 0, 0, 0, img.width, img.height);
        Draw.packAlpha(img);
        return img;
    }

    /* The source index for each destination pixel, as Draw.drawRegion maps it. */
    private static byte[] regionIndices(Image source, int x, int y, int w, int h, int transform, int dw, int dh) {
        byte[] from = source.indices, to = new byte[dw * dh];
        int stride = source.width, at = 0;
        for (int dy = 0; dy < dh; dy++)
            for (int dx = 0; dx < dw; dx++) {
                int sx, sy;
                switch (transform) {
                case 2: sx = w - 1 - dx; sy = dy; break;
                case 1: sx = dx; sy = h - 1 - dy; break;
                case 3: sx = w - 1 - dx; sy = h - 1 - dy; break;
                case 4: sx = dy; sy = dx; break;
                case 5: sx = dy; sy = h - 1 - dx; break;
                case 6: sx = w - 1 - dy; sy = dx; break;
                case 7: sx = w - 1 - dy; sy = h - 1 - dx; break;
                default: sx = dx; sy = dy; break;
                }
                to[at++] = from[(y + sy) * stride + x + sx];
            }
        return to;
    }

    public static Image createImage(String name) throws IOException {
        InputStream in = Image.class.getResourceAsStream(name);
        if (in == null) throw new IOException(name);
        return createImage(in);
    }

    public static Image createImage(InputStream in) throws IOException {
        byte[] buffer = new byte[Math.max(256, in.available())];
        int n = 0;
        while (true) {
            if (n == buffer.length) {
                byte[] bigger = new byte[buffer.length * 2];
                System.arraycopy(buffer, 0, bigger, 0, n);
                buffer = bigger;
            }
            int r = in.read(buffer, n, buffer.length - n);
            if (r < 0) break;
            n += r;
        }
        return createImage(buffer, 0, n);
    }

    public static Image createImage(byte[] data, int offset, int length) {
        Image img = new Image();
        if (!Draw.decodePng(data, offset, length, img)) throw new IllegalArgumentException("unsupported image");
        return img;
    }

    public static Image createRGBImage(int[] rgb, int w, int h, boolean processAlpha) {
        if (w <= 0 || h <= 0) throw new IllegalArgumentException();
        if (rgb.length < w * h) throw new ArrayIndexOutOfBoundsException();
        Image img = new Image();
        img.width = w;
        img.height = h;
        img.pixels = new short[w * h];
        if (processAlpha) img.alpha = new byte[w * h];
        Draw.fromRGB(rgb, img.pixels, img.alpha, w * h);
        Draw.packAlpha(img);
        return img;
    }

    public Graphics getGraphics() {
        if (!mutable) throw new IllegalStateException();
        return new Graphics(this, width, height);
    }

    public int getWidth() { return width; }
    public int getHeight() { return height; }
    public boolean isMutable() { return mutable; }

    public void getRGB(int[] rgb, int offset, int scan, int x, int y, int w, int h) {
        Draw.getRGB(this, rgb, offset, scan, x, y, w, h);
    }
}
