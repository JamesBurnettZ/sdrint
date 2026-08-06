package net.jamesburnettnet.sdrscanner.sdr;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Optional;
import java.util.logging.Level;
import java.util.logging.Logger;

import org.usb4java.Context;
import org.usb4java.Device;
import org.usb4java.DeviceDescriptor;
import org.usb4java.DeviceHandle;
import org.usb4java.DeviceList;
import org.usb4java.LibUsb;

/**
 * Owns at most one open {@link RtlSdrDevice} at a time, mirroring the C++
 * app's SdrDeviceManager: enumerate on demand (no hotplug), open/close/reopen
 * by index.
 */
public final class SdrDeviceManager {
    private static final Logger LOG = Logger.getLogger(SdrDeviceManager.class.getName());

    private List<UsbDeviceInfo> mDevices = List.of();
    private RtlSdrDevice mCurrentDevice;
    private int mCurrentIndex = -1;

    /** Re-enumerates RTL2832-compatible USB devices. Does not disturb an already-open device. */
    public synchronized List<UsbDeviceInfo> rescan() {
        mDevices = enumerate();
        return mDevices;
    }

    public synchronized List<UsbDeviceInfo> getDevices() {
        return mDevices;
    }

    public synchronized boolean isDeviceOpen() {
        return mCurrentDevice != null;
    }

    public synchronized Optional<RtlSdrDevice> getCurrentDevice() {
        return Optional.ofNullable(mCurrentDevice);
    }

    /** Opens the device at the given index from the last {@link #rescan()} result. */
    public synchronized RtlSdrDevice openDevice(int index) {
        if (index < 0 || index >= mDevices.size()) {
            throw new TunerException("No device at index " + index);
        }

        closeDevice();

        UsbDeviceInfo info = mDevices.get(index);
        RtlSdrDevice device = new RtlSdrDevice(info);
        if (!device.open()) {
            throw new TunerException("Failed to open device: " + device.lastError());
        }

        mCurrentDevice = device;
        mCurrentIndex = index;
        return device;
    }

    public synchronized void closeDevice() {
        if (mCurrentDevice != null) {
            mCurrentDevice.close();
            mCurrentDevice = null;
            mCurrentIndex = -1;
        }
    }

    /** Closes and reopens the currently-open device at the same index, to reset USB transfer state. */
    public synchronized RtlSdrDevice reopenCurrentDevice() {
        if (mCurrentIndex < 0) {
            throw new TunerException("No device is currently open");
        }
        int index = mCurrentIndex;
        closeDevice();
        return openDevice(index);
    }

    private List<UsbDeviceInfo> enumerate() {
        List<UsbDeviceInfo> found = new ArrayList<>();
        Context context = new Context();
        int status = LibUsb.init(context);
        if (status != LibUsb.SUCCESS) {
            LOG.warning("Couldn't initialize libusb for device enumeration: " + LibUsb.errorName(status));
            return found;
        }

        try {
            DeviceList deviceList = new DeviceList();
            int count = LibUsb.getDeviceList(context, deviceList);
            if (count < 0) {
                LOG.warning("Couldn't enumerate USB devices: " + LibUsb.errorName(count));
                return found;
            }

            try {
                for (Device device : deviceList) {
                    UsbDeviceInfo info = describeIfMatch(device);
                    if (info != null) {
                        found.add(info);
                    }
                }
            } finally {
                LibUsb.freeDeviceList(deviceList, false);
            }
        } finally {
            LibUsb.exit(context);
        }

        return Collections.unmodifiableList(found);
    }

    private UsbDeviceInfo describeIfMatch(Device device) {
        DeviceDescriptor descriptor = new DeviceDescriptor();
        if (LibUsb.getDeviceDescriptor(device, descriptor) != LibUsb.SUCCESS) {
            return null;
        }

        int vendorId = descriptor.idVendor() & 0xFFFF;
        int productId = descriptor.idProduct() & 0xFFFF;
        if (!UsbSupport.RTL2832_VID_PID.contains(UsbSupport.vidPid(vendorId, productId))) {
            return null;
        }

        int bus = LibUsb.getBusNumber(device);
        String portAddress = UsbSupport.getPortAddress(device);

        String manufacturer = "";
        String product = "";
        String serial = "";

        DeviceHandle handle = new DeviceHandle();
        if (LibUsb.open(device, handle) == LibUsb.SUCCESS) {
            try {
                manufacturer = readStringDescriptor(handle, descriptor.iManufacturer());
                product = readStringDescriptor(handle, descriptor.iProduct());
                serial = readStringDescriptor(handle, descriptor.iSerialNumber());
            } finally {
                LibUsb.close(handle);
            }
        }

        return new UsbDeviceInfo(bus, portAddress, vendorId, productId, manufacturer, product, serial);
    }

    private String readStringDescriptor(DeviceHandle handle, byte index) {
        if (index == 0) {
            return "";
        }
        try {
            String value = LibUsb.getStringDescriptor(handle, index);
            return value != null ? value : "";
        } catch (RuntimeException e) {
            LOG.log(Level.FINE, "Couldn't read USB string descriptor", e);
            return "";
        }
    }
}
