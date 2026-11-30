package javax.bluetooth;

import java.util.Vector;

/* A service attribute value (JSR-82); keeps what it is given. */
public class DataElement {
    public static final int NULL = 0x0000;
    public static final int U_INT_1 = 0x0008;
    public static final int U_INT_2 = 0x0009;
    public static final int U_INT_4 = 0x000A;
    public static final int U_INT_8 = 0x000B;
    public static final int U_INT_16 = 0x000C;
    public static final int INT_1 = 0x0010;
    public static final int INT_2 = 0x0011;
    public static final int INT_4 = 0x0012;
    public static final int INT_8 = 0x0013;
    public static final int INT_16 = 0x0014;
    public static final int URL = 0x0040;
    public static final int UUID = 0x0018;
    public static final int BOOL = 0x0028;
    public static final int STRING = 0x0020;
    public static final int DATSEQ = 0x0030;
    public static final int DATALT = 0x0038;
    private final int type;
    private long number;
    private Object value;

    public DataElement(int type) {
        if (type != NULL && type != DATSEQ && type != DATALT) throw new IllegalArgumentException();
        this.type = type;
        if (type != NULL) value = new Vector();
    }

    public DataElement(boolean bool) {
        type = BOOL;
        number = bool ? 1 : 0;
    }

    public DataElement(int type, long value) {
        this.type = type;
        number = value;
    }

    public DataElement(int type, Object value) {
        this.type = type;
        this.value = value;
    }

    private Vector list() {
        if (!(value instanceof Vector)) throw new ClassCastException();
        return (Vector) value;
    }

    public void addElement(DataElement element) {
        list().addElement(element);
    }

    public void insertElementAt(DataElement element, int index) {
        list().insertElementAt(element, index);
    }

    public int getSize() {
        return list().size();
    }

    public boolean removeElement(DataElement element) {
        return list().removeElement(element);
    }

    public int getDataType() {
        return type;
    }

    public long getLong() {
        if (type == BOOL || value != null) throw new ClassCastException();
        return number;
    }

    public boolean getBoolean() {
        if (type != BOOL) throw new ClassCastException();
        return number != 0;
    }

    public Object getValue() {
        if (value == null) throw new ClassCastException();
        return value instanceof Vector ? ((Vector) value).elements() : value;
    }
}
