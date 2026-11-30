package javax.microedition.m3g;

/* JSR-184 (3D) is not implemented. FIFA 13 only calls getInstance() and drops
   the result (an obfuscator leftover); a MIDlet that really draws in 3D checks
   the microedition.m3g.version property, which is not set. */
public class Graphics3D {
    private static Graphics3D instance;

    private Graphics3D() {}

    public static Graphics3D getInstance() {
        if (instance == null) instance = new Graphics3D();
        return instance;
    }
}
