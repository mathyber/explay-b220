package javax.bluetooth;

import java.io.IOException;
import javax.microedition.io.Connection;

public class RemoteDevice {
    private final String address;

    protected RemoteDevice(String address) {
        if (address == null) throw new NullPointerException();
        if (address.length() != 12) throw new IllegalArgumentException();
        this.address = address.toUpperCase();
    }

    public boolean isTrustedDevice() {
        return false;
    }

    public String getFriendlyName(boolean alwaysAsk) throws IOException {
        throw new IOException("Bluetooth is not available");
    }

    public final String getBluetoothAddress() {
        return address;
    }

    public boolean equals(Object other) {
        return other instanceof RemoteDevice && ((RemoteDevice) other).address.equals(address);
    }

    public int hashCode() {
        return address.hashCode();
    }

    public static RemoteDevice getRemoteDevice(Connection connection) throws IOException {
        throw new IllegalArgumentException();
    }

    public boolean authenticate() throws IOException {
        throw new IOException("Bluetooth is not available");
    }

    public boolean authorize(Connection connection) throws IOException {
        throw new IOException("Bluetooth is not available");
    }

    public boolean encrypt(Connection connection, boolean on) throws IOException {
        throw new IOException("Bluetooth is not available");
    }

    public boolean isAuthenticated() {
        return false;
    }

    public boolean isAuthorized(Connection connection) throws IOException {
        return false;
    }

    public boolean isEncrypted() {
        return false;
    }
}
