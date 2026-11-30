package javax.bluetooth;

/* A 128-bit Bluetooth UUID; a short one extends the Bluetooth base UUID. */
public class UUID {
    private static final String BASE_TAIL = "00001000800000805F9B34FB";
    private final String hex;  /* 32 upper-case hex digits */

    public UUID(long value) {
        if (value < 0 || value > 0xffffffffL) throw new IllegalArgumentException();
        hex = padded(Long.toString(value, 16).toUpperCase(), 8)+BASE_TAIL;
    }

    public UUID(String value, boolean shortUUID) {
        if (value == null) throw new NullPointerException();
        int length = value.length();
        if (length < 1 || length > 32 || (shortUUID && length > 8)) throw new IllegalArgumentException();
        for (int i = 0; i < length; i++)
            if (Character.digit(value.charAt(i), 16) < 0) throw new NumberFormatException(value);
        String digits = value.toUpperCase();
        hex = shortUUID ? padded(digits, 8)+BASE_TAIL : padded(digits, 32);
    }

    private static String padded(String digits, int length) {
        StringBuffer b = new StringBuffer(length);
        for (int i = digits.length(); i < length; i++) b.append('0');
        return b.append(digits).toString();
    }

    public String toString() {
        int start = 0;
        while (start < 31 && hex.charAt(start) == '0') start++;
        return hex.substring(start);
    }

    public boolean equals(Object other) {
        return other instanceof UUID && ((UUID) other).hex.equals(hex);
    }

    public int hashCode() {
        return hex.hashCode();
    }
}
