package javax.microedition.lcdui.game;

import javax.microedition.lcdui.Graphics;
import javax.microedition.lcdui.Image;

/* A grid of cells, each showing a tile of one image (MIDP 2.0). Static tiles are
   numbered from 1, row by row through the image; 0 is an empty cell; animated
   tiles are -1, -2, ... and stand for a static tile that can be changed at once
   for every cell using them. Only the cells inside the clip are drawn. */
public class TiledLayer extends Layer {
    private final int columns, rows;
    private final int[] cells;
    private Image image;
    private int tileWidth, tileHeight, imageColumns, staticTiles;
    private int[] animated = new int[4];
    private int animatedCount;

    public TiledLayer(int columns, int rows, Image image, int tileWidth, int tileHeight) {
        super(columns * tileWidth, rows * tileHeight);
        if (columns < 1 || rows < 1) throw new IllegalArgumentException();
        this.columns = columns;
        this.rows = rows;
        cells = new int[columns * rows];
        tiles(image, tileWidth, tileHeight);
    }

    private void tiles(Image image, int tileWidth, int tileHeight) {
        if (image == null) throw new NullPointerException();
        if (tileWidth < 1 || tileHeight < 1 || image.getWidth() % tileWidth != 0 || image.getHeight() % tileHeight != 0)
            throw new IllegalArgumentException();
        this.image = image;
        this.tileWidth = tileWidth;
        this.tileHeight = tileHeight;
        imageColumns = image.getWidth() / tileWidth;
        staticTiles = imageColumns * (image.getHeight() / tileHeight);
        width = columns * tileWidth;
        height = rows * tileHeight;
    }

    public void setStaticTileSet(Image image, int tileWidth, int tileHeight) {
        int previous = staticTiles;
        tiles(image, tileWidth, tileHeight);
        if (staticTiles < previous) {
            // Fewer tiles than before: the cells and animated tiles start over.
            for (int i = 0; i < cells.length; i++) cells[i] = 0;
            animatedCount = 0;
        }
    }

    public int createAnimatedTile(int staticTileIndex) {
        if (staticTileIndex < 0 || staticTileIndex > staticTiles) throw new IndexOutOfBoundsException();
        if (animatedCount == animated.length) {
            int[] more = new int[animated.length * 2];
            System.arraycopy(animated, 0, more, 0, animatedCount);
            animated = more;
        }
        animated[animatedCount++] = staticTileIndex;
        return -animatedCount;
    }

    public void setAnimatedTile(int animatedTileIndex, int staticTileIndex) {
        int i = -animatedTileIndex - 1;
        if (i < 0 || i >= animatedCount) throw new IndexOutOfBoundsException();
        if (staticTileIndex < 0 || staticTileIndex > staticTiles) throw new IndexOutOfBoundsException();
        animated[i] = staticTileIndex;
    }

    public int getAnimatedTile(int animatedTileIndex) {
        int i = -animatedTileIndex - 1;
        if (i < 0 || i >= animatedCount) throw new IndexOutOfBoundsException();
        return animated[i];
    }

    private void checkTile(int tileIndex) {
        if (tileIndex > staticTiles || tileIndex < -animatedCount) throw new IndexOutOfBoundsException();
    }

    public void setCell(int col, int row, int tileIndex) {
        if (col < 0 || col >= columns || row < 0 || row >= rows) throw new IndexOutOfBoundsException();
        checkTile(tileIndex);
        cells[row * columns + col] = tileIndex;
    }

    public int getCell(int col, int row) {
        if (col < 0 || col >= columns || row < 0 || row >= rows) throw new IndexOutOfBoundsException();
        return cells[row * columns + col];
    }

    public void fillCells(int col, int row, int numCols, int numRows, int tileIndex) {
        if (numCols < 0 || numRows < 0) throw new IllegalArgumentException();
        if (col < 0 || row < 0 || col + numCols > columns || row + numRows > rows) throw new IndexOutOfBoundsException();
        checkTile(tileIndex);
        for (int r = row; r < row + numRows; r++)
            for (int c = col; c < col + numCols; c++) cells[r * columns + c] = tileIndex;
    }

    public final int getCellWidth() { return tileWidth; }
    public final int getCellHeight() { return tileHeight; }
    public final int getColumns() { return columns; }
    public final int getRows() { return rows; }

    /* Static tile shown by a cell value: 0 for none. */
    final int shown(int value) {
        return value < 0 ? animated[-value - 1] : value;
    }

    public final void paint(Graphics g) {
        if (!visible) return;
        int clipX = g.getClipX(), clipY = g.getClipY();
        int firstCol = Math.max(0, floorDiv(clipX - x, tileWidth)), lastCol = Math.min(columns - 1, floorDiv(clipX + g.getClipWidth() - 1 - x, tileWidth));
        int firstRow = Math.max(0, floorDiv(clipY - y, tileHeight)), lastRow = Math.min(rows - 1, floorDiv(clipY + g.getClipHeight() - 1 - y, tileHeight));
        for (int r = firstRow; r <= lastRow; r++) {
            for (int c = firstCol; c <= lastCol; c++) {
                int tile = shown(cells[r * columns + c]);
                if (tile == 0) continue;
                tile--;
                g.drawRegion(image, tile % imageColumns * tileWidth, tile / imageColumns * tileHeight, tileWidth, tileHeight,
                    0, x + c * tileWidth, y + r * tileHeight, Graphics.TOP | Graphics.LEFT);
            }
        }
    }

    /* Whether any non-empty cell overlaps the rectangle (layer-independent coordinates). */
    final boolean anyTileIn(int left, int top, int w, int h) {
        if (!visible || w <= 0 || h <= 0) return false;
        int firstCol = Math.max(0, floorDiv(left - x, tileWidth)), lastCol = Math.min(columns - 1, floorDiv(left + w - 1 - x, tileWidth));
        int firstRow = Math.max(0, floorDiv(top - y, tileHeight)), lastRow = Math.min(rows - 1, floorDiv(top + h - 1 - y, tileHeight));
        for (int r = firstRow; r <= lastRow; r++)
            for (int c = firstCol; c <= lastCol; c++)
                if (shown(cells[r * columns + c]) != 0) return true;
        return false;
    }

    private static int floorDiv(int a, int b) {
        int q = a / b;
        return (a % b != 0 && (a < 0)) ? q - 1 : q;
    }
}
