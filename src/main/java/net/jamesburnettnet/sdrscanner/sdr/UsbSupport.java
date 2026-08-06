package net.jamesburnettnet.sdrscanner.sdr;

import java.nio.ByteBuffer;
import java.util.Set;

import org.usb4java.Device;
import org.usb4java.LibUsb;

/** Small USB enumeration helpers shared between {@link Rtl2832Device} and {@link SdrDeviceManager}. */
final class UsbSupport {
    private UsbSupport() {
    }

    /** Known RTL2832-based USB Vendor:Product ID pairs (generic dongles plus common rebrands). */
    static final Set<Integer> RTL2832_VID_PID = Set.of(
            vidPid(0x0BDA, 0x2832), vidPid(0x0BDA, 0x2838),
            vidPid(0x185B, 0x0620), vidPid(0x185B, 0x0650), vidPid(0x185B, 0x0680),
            vidPid(0x1B80, 0xD393), vidPid(0x1B80, 0xD395), vidPid(0x1B80, 0xD398),
            vidPid(0x1B80, 0xD39D), vidPid(0x1B80, 0xD3A4),
            vidPid(0x1D19, 0x1101), vidPid(0x1D19, 0x1102), vidPid(0x1D19, 0x1103),
            vidPid(0x1F4D, 0xB803), vidPid(0x1F4D, 0xC803), vidPid(0x1F4D, 0xD286), vidPid(0x1F4D, 0xD803),
            vidPid(0x0CCD, 0x00A9), vidPid(0x0CCD, 0x00B3), vidPid(0x0CCD, 0x00B4), vidPid(0x0CCD, 0x00B7),
            vidPid(0x0CCD, 0x00C6), vidPid(0x0CCD, 0x00D3), vidPid(0x0CCD, 0x00D7), vidPid(0x0CCD, 0x00E0));

    static int vidPid(int vendorId, int productId) {
        return (vendorId << 16) | (productId & 0xFFFF);
    }

    /** Dotted-notation port address (root hub through intermediate hubs), ported from sdrtrunk's TunerManager. */
    static String getPortAddress(Device device) {
        ByteBuffer portNumbers = ByteBuffer.allocateDirect(7);
        int portCount = LibUsb.getPortNumbers(device, portNumbers);
        portNumbers.rewind();

        StringBuilder sb = new StringBuilder();
        for (int x = 0; x < portCount; x++) {
            if (x > 0) {
                sb.append('.');
            }
            sb.append(portNumbers.get() & 0xFF);
        }
        return sb.toString();
    }
}
