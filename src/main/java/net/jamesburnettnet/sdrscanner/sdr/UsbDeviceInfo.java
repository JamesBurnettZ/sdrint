package net.jamesburnettnet.sdrscanner.sdr;

/** A discovered RTL2832-based USB device, before it's opened. */
public record UsbDeviceInfo(int bus, String portAddress, int vendorId, int productId, String manufacturer,
                             String product, String serial) {
    /** Label for the device combo box, matching the C++ DeviceBar's "<name>  [<serial>]" format. */
    public String label() {
        String name = (product == null || product.isBlank()) ? "RTL2832" : product;
        return (serial == null || serial.isBlank()) ? name : name + "  [" + serial + "]";
    }
}
