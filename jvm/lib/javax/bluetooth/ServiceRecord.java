package javax.bluetooth;

import java.io.IOException;

public interface ServiceRecord {
    int NOAUTHENTICATE_NOENCRYPT = 0;
    int AUTHENTICATE_NOENCRYPT = 1;
    int AUTHENTICATE_ENCRYPT = 2;

    DataElement getAttributeValue(int attributeId);

    RemoteDevice getHostDevice();

    int[] getAttributeIDs();

    boolean populateRecord(int[] attributeIds) throws IOException;

    String getConnectionURL(int requiredSecurity, boolean mustBeMaster);

    void setDeviceServiceClasses(int classes);

    boolean setAttributeValue(int attributeId, DataElement value);
}
