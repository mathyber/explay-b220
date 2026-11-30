package javax.bluetooth;

import javax.microedition.io.Connection;

/* JSR-82 entry point. MIDlets get no Bluetooth stack on this phone (the
   firmware's SPP client serves the loader, not Java), so getLocalDevice reports
   BluetoothStateException, as a phone with Bluetooth off does; games then do
   without their two-player mode (PES 2012). */
public class LocalDevice {
    private LocalDevice() {}

    public static LocalDevice getLocalDevice() throws BluetoothStateException {
        throw new BluetoothStateException("Bluetooth is not available");
    }

    public static boolean isPowerOn() {
        return false;
    }

    public static String getProperty(String property) {
        return "bluetooth.api.version".equals(property) ? "1.1" : null;
    }

    public DiscoveryAgent getDiscoveryAgent() {
        return null;
    }

    public String getFriendlyName() {
        return null;
    }

    public DeviceClass getDeviceClass() {
        return null;
    }

    public boolean setDiscoverable(int mode) throws BluetoothStateException {
        throw new BluetoothStateException("Bluetooth is not available");
    }

    public int getDiscoverable() {
        return DiscoveryAgent.NOT_DISCOVERABLE;
    }

    public String getBluetoothAddress() {
        return null;
    }

    public ServiceRecord getRecord(Connection notifier) {
        throw new IllegalArgumentException();
    }

    public void updateRecord(ServiceRecord record) throws ServiceRegistrationException {
        throw new ServiceRegistrationException();
    }
}
