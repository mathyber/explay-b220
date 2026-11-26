package javax.microedition.lcdui;

import java.util.Calendar;
import java.util.Date;
import java.util.TimeZone;

/* Date and/or time as "dd.mm.yyyy hh:mm". OK opens a text editor with that
   line; the numbers typed are read back in the same order. */
public class DateField extends Item {
    public static final int DATE = 1;
    public static final int TIME = 2;
    public static final int DATE_TIME = 3;

    private static final Command DONE = new Command("OK", Command.OK, 1);
    private static final Command BACK = new Command("Назад", Command.BACK, 1);

    private int mode;
    private Date date;
    private final TimeZone zone;

    public DateField(String label, int mode) {
        this(label, mode, null);
    }

    public DateField(String label, int mode, TimeZone timeZone) {
        super(label);
        zone = timeZone != null ? timeZone : TimeZone.getDefault();
        setInputMode(mode);
    }

    public Date getDate() { return date; }
    public void setDate(Date date) { this.date = date; changed(); }
    public int getInputMode() { return mode; }

    public void setInputMode(int mode) {
        if (mode < DATE || mode > DATE_TIME) throw new IllegalArgumentException();
        this.mode = mode;
        changed();
    }

    String text() {
        if (date == null) return mode == TIME ? "--:--" : mode == DATE ? "--.--.----" : "--.--.---- --:--";
        Calendar c = Calendar.getInstance(zone);
        c.setTime(date);
        StringBuffer b = new StringBuffer();
        if ((mode & DATE) != 0) {
            two(b, c.get(Calendar.DAY_OF_MONTH)).append('.');
            two(b, c.get(Calendar.MONTH) + 1).append('.').append(c.get(Calendar.YEAR));
        }
        if (mode == DATE_TIME) b.append(' ');
        if ((mode & TIME) != 0) {
            two(b, c.get(Calendar.HOUR_OF_DAY)).append(':');
            two(b, c.get(Calendar.MINUTE));
        }
        return b.toString();
    }

    private static StringBuffer two(StringBuffer b, int v) {
        if (v < 10) b.append('0');
        return b.append(v);
    }

    /* Numbers of the edited line in field order; false when they do not fit. */
    boolean parse(String s) {
        int[] n = new int[5];
        int count = 0, v = -1;
        for (int i = 0; i <= s.length(); i++) {
            char ch = i < s.length() ? s.charAt(i) : ' ';
            if (ch >= '0' && ch <= '9') v = (v < 0 ? 0 : v * 10) + (ch - '0');
            else if (v >= 0) {
                if (count == n.length) return false;
                n[count++] = v;
                v = -1;
            }
        }
        int need = mode == DATE ? 3 : mode == TIME ? 2 : 5;
        if (count != need) return false;
        Calendar c = Calendar.getInstance(zone);
        c.setTime(date != null ? date : new Date(0));
        int k = 0;
        if ((mode & DATE) != 0) {
            int day = n[k++], month = n[k++], year = n[k++];
            if (day < 1 || day > 31 || month < 1 || month > 12 || year < 1970) return false;
            c.set(Calendar.YEAR, year);
            c.set(Calendar.MONTH, month - 1);
            c.set(Calendar.DAY_OF_MONTH, day);
        } else {
            c.set(Calendar.YEAR, 1970);
            c.set(Calendar.MONTH, 0);
            c.set(Calendar.DAY_OF_MONTH, 1);
        }
        if ((mode & TIME) != 0) {
            int hour = n[k++], minute = n[k++];
            if (hour > 23 || minute > 59) return false;
            c.set(Calendar.HOUR_OF_DAY, hour);
            c.set(Calendar.MINUTE, minute);
        } else {
            c.set(Calendar.HOUR_OF_DAY, 0);
            c.set(Calendar.MINUTE, 0);
        }
        c.set(Calendar.SECOND, 0);
        c.set(Calendar.MILLISECOND, 0);
        date = c.getTime();
        return true;
    }

    boolean focusable() { return true; }

    int contentHeight(int w) { return Font.getDefaultFont().getHeight() + 6; }

    void paintContent(Graphics g, int x, int y, int w, boolean focused) {
        int h = contentHeight(w);
        g.setColor(0xffffff);
        g.fillRect(x, y, w, h - 1);
        g.setColor(focused ? FOCUS : 0x888888);
        g.drawRect(x, y, w - 1, h - 2);
        g.setFont(Font.getDefaultFont());
        g.setColor(TEXT);
        g.drawString(text(), x + 3, y + 3, Graphics.TOP | Graphics.LEFT);
    }

    void select() {
        if (defaultCommand != null && commandListener != null) {
            commandListener.commandAction(defaultCommand, this);
            return;
        }
        final Display display = display();
        if (display == null) return;
        final Form form = owner;
        String shown = date == null ? (mode == TIME ? "12:00" : mode == DATE ? "01.01.2026" : "01.01.2026 12:00") : text();
        final TextBox box = new TextBox(label == null ? "" : label, shown, 16, TextField.ANY);
        box.addCommand(DONE);
        box.addCommand(BACK);
        box.setCommandListener(new CommandListener() {
            public void commandAction(Command c, Displayable d) {
                if (c == DONE) {
                    if (!parse(box.getString())) return;  // stays in the editor
                    changed();
                    notifyStateChanged();
                }
                display.setCurrent(form);
            }
        });
        display.setCurrent(box);
    }
}
