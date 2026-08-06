package net.jamesburnettnet.sdrscanner.sdr;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.LinkedTransferQueue;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.locks.ReentrantLock;
import java.util.logging.Level;
import java.util.logging.Logger;

import org.usb4java.Context;
import org.usb4java.Device;
import org.usb4java.DeviceDescriptor;
import org.usb4java.DeviceHandle;
import org.usb4java.DeviceList;
import org.usb4java.LibUsb;
import org.usb4java.LibUsbException;
import org.usb4java.Transfer;
import org.usb4java.TransferCallback;

/**
 * RTL2832U USB tuner controller: USB claim/transfer engine + RTL2832 demod
 * register access, ported from sdrtrunk's USBTunerController +
 * RTL2832TunerController (io.github.dsheirer.source.tuner.usb /
 * io.github.dsheirer.source.tuner.rtl), collapsed into one class and stripped
 * of sdrtrunk's multi-tuner-family abstraction (Tuner/TunerFactory/
 * SourceException/javax.usb) since this project only targets a single USB
 * tuner class (RTL2832 + R820T/R820T2/R828D).
 */
final class Rtl2832Device {
    private static final Logger LOG = Logger.getLogger(Rtl2832Device.class.getName());

    private static final int USB_INTERFACE = 0x0;
    private static final int USB_CONFIGURATION = 0x1;
    private static final int USB_BULK_TRANSFER_BUFFER_POOL_SIZE = 8;
    private static final byte USB_BULK_TRANSFER_ENDPOINT = (byte) 0x81;
    private static final long USB_BULK_TRANSFER_TIMEOUT_MS = 2000L;
    static final int USB_TRANSFER_BUFFER_SIZE = 65_536;

    private static final byte CONTROL_ENDPOINT_IN = (byte) (LibUsb.ENDPOINT_IN | LibUsb.REQUEST_TYPE_VENDOR);
    private static final byte CONTROL_ENDPOINT_OUT = (byte) (LibUsb.ENDPOINT_OUT | LibUsb.REQUEST_TYPE_VENDOR);
    private static final long TIMEOUT_US = 1_000_000L;
    private static final byte REQUEST_ZERO = (byte) 0;
    private static final byte EEPROM_ADDRESS = (byte) 0xA0;
    private static final int TWO_TO_22_POWER = 4_194_304;
    private static final int OSCILLATOR_FREQUENCY_HZ = 28_800_000;

    private static final byte[] FIR_FILTER_COEFFICIENTS = {
            (byte) 0xCA, (byte) 0xDC, (byte) 0xD7, (byte) 0xD8, (byte) 0xE0, (byte) 0xF2, (byte) 0x0E, (byte) 0x35,
            (byte) 0x06, (byte) 0x50, (byte) 0x9C, (byte) 0x0D, (byte) 0x71, (byte) 0x11, (byte) 0x14, (byte) 0x71,
            (byte) 0x74, (byte) 0x19, (byte) 0x41, (byte) 0xA5};

    /** Byte-to-float conversion for unsigned 8-bit offset-binary IQ samples, matching the C++ app exactly. */
    private static final float BYTE_TO_FLOAT = 1.0f / 127.5f;

    private final int mBus;
    private final String mPortAddress;
    private final ReentrantLock mLock = new ReentrantLock();

    private Context mDeviceContext;
    private Device mDevice;
    private DeviceHandle mDeviceHandle;
    private boolean mRunning;
    private Descriptor mDescriptor;
    private R820Tuner mTuner;
    private SampleRate mSampleRate = SampleRate.RATE_2_400MHZ;

    private final TransferManager mTransferManager = new TransferManager();
    private final UsbEventProcessor mEventProcessor = new UsbEventProcessor();
    private final AtomicBoolean mStreaming = new AtomicBoolean();
    private volatile IqBlockListener mListener;

    Rtl2832Device(int bus, String portAddress) {
        mBus = bus;
        mPortAddress = portAddress;
    }

    // --- Open / close -------------------------------------------------------

    void open() {
        mDeviceContext = new Context();
        int status = LibUsb.init(mDeviceContext);
        if (status != LibUsb.SUCCESS) {
            throw new TunerException("Can't initialize libusb - " + LibUsb.errorName(status));
        }

        mDevice = findDevice();

        DeviceDescriptor deviceDescriptor = new DeviceDescriptor();
        status = LibUsb.getDeviceDescriptor(mDevice, deviceDescriptor);
        if (status != LibUsb.SUCCESS) {
            throw new TunerException("Can't read device descriptor - " + LibUsb.errorName(status));
        }

        mDeviceHandle = new DeviceHandle();
        status = LibUsb.open(mDevice, mDeviceHandle);
        LibUsb.unrefDevice(mDevice);

        if (status == LibUsb.ERROR_ACCESS) {
            mDeviceHandle = null;
            throw new TunerException("Access denied - on Linux, blacklist the dvb driver and/or install udev " +
                    "rules; on Windows, reinstall the Zadig WinUSB driver");
        } else if (status != LibUsb.SUCCESS) {
            mDeviceHandle = null;
            throw new TunerException("Can't open USB device - " + LibUsb.errorName(status));
        }

        if (LibUsb.kernelDriverActive(mDeviceHandle, USB_INTERFACE) == 1) {
            status = LibUsb.detachKernelDriver(mDeviceHandle, USB_INTERFACE);
            if (status != LibUsb.SUCCESS) {
                mDeviceHandle = null;
                throw new TunerException("Can't detach kernel driver - " + LibUsb.errorName(status));
            }
        }

        status = LibUsb.setConfiguration(mDeviceHandle, USB_CONFIGURATION);
        if (status == LibUsb.ERROR_BUSY) {
            mDeviceHandle = null;
            throw new TunerException("Device is in-use by another application");
        } else if (status != LibUsb.SUCCESS) {
            mDeviceHandle = null;
            throw new TunerException("Can't set USB configuration - " + LibUsb.errorName(status));
        }

        status = LibUsb.claimInterface(mDeviceHandle, USB_INTERFACE);
        if (status == LibUsb.ERROR_BUSY) {
            mDeviceHandle = null;
            throw new TunerException("Device is in-use by another application");
        } else if (status != LibUsb.SUCCESS) {
            mDeviceHandle = null;
            throw new TunerException("Can't claim USB interface - " + LibUsb.errorName(status));
        }

        mRunning = true;

        try {
            deviceStart();
        } catch (RuntimeException e) {
            mRunning = false;
            throw e;
        }
    }

    void close() {
        mRunning = false;

        Thread shutdown = new Thread(() -> {
            stopStreamingInternal();
            try {
                writeRegister(Block.SYS, Address.DEMOD_CTL, 0x20, 1);
            } catch (RuntimeException ignored) {
                // Best-effort demod power-down; device may already be gone.
            }
        }, "sdr-scanner device shutdown");
        shutdown.start();

        try {
            shutdown.join(500);
            if (shutdown.isAlive()) {
                shutdown.interrupt();
            }
        } catch (InterruptedException ignored) {
            Thread.currentThread().interrupt();
        }

        mTransferManager.freeTransfers();

        if (mDeviceHandle != null) {
            LibUsb.releaseInterface(mDeviceHandle, USB_INTERFACE);
            LibUsb.close(mDeviceHandle);
            mDeviceHandle = null;
            mDevice = null;
        }

        if (mDeviceContext != null) {
            LibUsb.exit(mDeviceContext);
            mDeviceContext = null;
        }
    }

    private Device findDevice() {
        DeviceList deviceList = new DeviceList();
        int count = LibUsb.getDeviceList(mDeviceContext, deviceList);
        Device found = null;

        if (count >= 0) {
            for (Device device : deviceList) {
                int bus = LibUsb.getBusNumber(device);
                int port = LibUsb.getPortNumber(device);

                if (port > 0 && bus == mBus && mPortAddress.equals(UsbSupport.getPortAddress(device))) {
                    found = device;
                } else {
                    LibUsb.unrefDevice(device);
                }
            }
        }

        LibUsb.freeDeviceList(deviceList, false);

        if (found == null) {
            throw new TunerException("Couldn't find USB device at bus " + mBus + " port " + mPortAddress);
        }

        return found;
    }

    // --- Device bring-up -----------------------------------------------------

    private void deviceStart() {
        boolean resetRequired = false;
        try {
            writeRegister(Block.USB, Address.USB_SYSCTL, 0x09, 1);
        } catch (LibUsbException e) {
            resetRequired = true;
        }

        if (resetRequired) {
            LibUsb.resetDevice(mDeviceHandle);
            writeRegister(Block.USB, Address.USB_SYSCTL, 0x09, 1);
        }

        byte[] eeprom;
        try {
            eeprom = readEEPROM((short) 0, 256);
        } catch (RuntimeException e) {
            LOG.log(Level.WARNING, "Error reading EEPROM device descriptor", e);
            eeprom = new byte[256];
        }
        mDescriptor = new Descriptor(eeprom);

        initBaseband();

        R820Tuner.Variant variant = identifyTunerVariant();
        if (variant == null) {
            throw new TunerException("Unrecognized embedded tuner -- only R820T/R820T2/R828D are supported");
        }

        mTuner = new R820Tuner(this, variant, mDescriptor.isRtlSdrV4());

        enableI2CRepeater(true);
        mTuner.initTuner();
        enableI2CRepeater(false);

        setSampleRate(SampleRate.RATE_2_400MHZ);
    }

    private void initBaseband() {
        writeRegister(Block.USB, Address.USB_SYSCTL, 0x09, 1);
        writeRegister(Block.USB, Address.USB_EPA_MAXPKT, 0x0002, 2);
        writeRegister(Block.USB, Address.USB_EPA_CTL, 0x1002, 2);

        writeRegister(Block.SYS, Address.DEMOD_CTL_1, 0x22, 1);
        writeRegister(Block.SYS, Address.DEMOD_CTL, 0xE8, 1);

        writeDemodRegister(Page.ONE, (short) 0x01, 0x14, 1);
        writeDemodRegister(Page.ONE, (short) 0x01, 0x10, 1);

        writeDemodRegister(Page.ONE, (short) 0x15, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x16, 0x0000, 2);

        writeDemodRegister(Page.ONE, (short) 0x16, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x17, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x18, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x19, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x1A, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x1B, 0x00, 1);

        for (int x = 0; x < FIR_FILTER_COEFFICIENTS.length; x++) {
            writeDemodRegister(Page.ONE, (short) (0x1C + x), FIR_FILTER_COEFFICIENTS[x], 1);
        }

        writeDemodRegister(Page.ZERO, (short) 0x19, 0x05, 1);

        writeDemodRegister(Page.ONE, (short) 0x93, 0xF0, 1);
        writeDemodRegister(Page.ONE, (short) 0x94, 0x0F, 1);

        writeDemodRegister(Page.ONE, (short) 0x11, 0x00, 1);
        writeDemodRegister(Page.ONE, (short) 0x04, 0x00, 1);
        writeDemodRegister(Page.ZERO, (short) 0x61, 0x60, 1);
        writeDemodRegister(Page.ZERO, (short) 0x06, 0x80, 1);
        writeDemodRegister(Page.ONE, (short) 0xB1, 0x1B, 1);
        writeDemodRegister(Page.ZERO, (short) 0x0D, 0x83, 1);
    }

    private R820Tuner.Variant identifyTunerVariant() {
        enableI2CRepeater(true);
        R820Tuner.Variant found = null;
        try {
            if (isTunerPresent(0x34, 0x00, 0x69)) {
                found = R820Tuner.Variant.R820T;
            } else if (isTunerPresent(0x74, 0x00, 0x69)) {
                found = R820Tuner.Variant.R828D;
            }
        } finally {
            enableI2CRepeater(false);
        }
        return found;
    }

    private boolean isTunerPresent(int i2cAddress, int checkAddress, int expectedValue) {
        try {
            int value = readI2CRegister((byte) i2cAddress, (byte) checkAddress, false);
            return value == (expectedValue & 0xFF);
        } catch (LibUsbException e) {
            return false;
        }
    }

    // --- Public accessors used by the RtlSdrDevice facade ---------------------

    boolean isOpen() {
        return mRunning;
    }

    ReentrantLock getLock() {
        return mLock;
    }

    R820Tuner getTuner() {
        return mTuner;
    }

    String getUniqueId() {
        if (mDescriptor != null && mDescriptor.hasSerial()) {
            return mDescriptor.getSerial();
        }
        return "RTL2832-bus" + mBus + "-port" + mPortAddress;
    }

    String getDisplayName() {
        if (mDescriptor != null && mDescriptor.isValid()) {
            String product = mDescriptor.getProductLabel();
            if (product != null && !product.isBlank()) {
                return product;
            }
        }
        return "RTL2832 (" + (mTuner != null ? mTuner.getVariant() : "unknown") + ")";
    }

    void setSampleRate(SampleRate sampleRate) {
        mLock.lock();
        try {
            writeDemodRegister(Page.ONE, (short) 0x9F, sampleRate.ratioHigh, 2);
            writeDemodRegister(Page.ONE, (short) 0xA1, 0, 2);

            // Zero out sample-rate frequency correction (PPM); this app doesn't expose PPM correction.
            writeDemodRegister(Page.ONE, (short) 0x3F, 0, 1);
            writeDemodRegister(Page.ONE, (short) 0x3E, 0, 1);

            writeDemodRegister(Page.ONE, (short) 0x01, 0x14, 1);
            writeDemodRegister(Page.ONE, (short) 0x01, 0x10, 1);

            mSampleRate = sampleRate;
        } finally {
            mLock.unlock();
        }
    }

    double getCurrentSampleRate() {
        return mSampleRate.rate;
    }

    // --- Package-private register plumbing, used by R820Tuner -----------------

    void setIFFrequency(int frequency) {
        long ifFrequency = ((long) TWO_TO_22_POWER * (long) frequency) / (long) OSCILLATOR_FREQUENCY_HZ * -1;
        writeDemodRegister(Page.ONE, (short) 0x19, (int) (Long.rotateRight(ifFrequency, 16) & 0x3F), 1);
        writeDemodRegister(Page.ONE, (short) 0x1A, (int) (Long.rotateRight(ifFrequency, 8) & 0xFF), 1);
        writeDemodRegister(Page.ONE, (short) 0x1B, (int) (ifFrequency & 0xFF), 1);
    }

    void enableI2CRepeater(boolean enabled) {
        int value = enabled ? 0x18 : 0x10;
        if (isI2CRepeaterEnabled() != enabled) {
            writeDemodRegister(Page.ONE, (short) 1, value, 1);
        }
    }

    boolean isI2CRepeaterEnabled() {
        return readDemodRegister(Page.ONE, (short) 0x1, 1) == 0x18;
    }

    int readI2CRegister(byte i2cAddress, byte i2cRegister, boolean controlI2CRepeater) {
        short address = (short) (i2cAddress & 0xFF);
        ByteBuffer buffer = ByteBuffer.allocateDirect(1);
        buffer.put(i2cRegister);
        buffer.rewind();
        ByteBuffer data = ByteBuffer.allocateDirect(1);

        if (controlI2CRepeater) {
            enableI2CRepeater(true);
            write(address, Block.I2C, buffer);
            read(address, Block.I2C, data);
            enableI2CRepeater(false);
        } else {
            write(address, Block.I2C, buffer);
            read(address, Block.I2C, data);
        }

        return data.get() & 0xFF;
    }

    void writeI2CRegister(byte i2cAddress, byte i2cRegister, byte value, boolean controlI2CRepeater) {
        short address = (short) (i2cAddress & 0xFF);
        ByteBuffer buffer = ByteBuffer.allocateDirect(2);
        buffer.put(i2cRegister);
        buffer.put(value);
        buffer.rewind();

        if (controlI2CRepeater) {
            enableI2CRepeater(true);
            write(address, Block.I2C, buffer);
            enableI2CRepeater(false);
        } else {
            write(address, Block.I2C, buffer);
        }
    }

    void writeDemodRegister(Page page, short address, int value, int length) {
        ByteBuffer buffer = ByteBuffer.allocateDirect(length);
        buffer.order(ByteOrder.BIG_ENDIAN);
        if (length == 1) {
            buffer.put((byte) (value & 0xFF));
        } else if (length == 2) {
            buffer.putShort((short) (value & 0xFFFF));
        } else {
            throw new IllegalArgumentException("length must be 1 or 2 bytes");
        }

        short index = (short) (0x10 | page.value);
        short newAddress = (short) (address << 8 | 0x20);
        write(newAddress, index, buffer);
        readDemodRegister(Page.TEN, (short) 1, length);
    }

    int readDemodRegister(Page page, short address, int length) {
        short index = page.value;
        short newAddress = (short) ((address << 8) | 0x20);
        ByteBuffer buffer = ByteBuffer.allocateDirect(length);
        read(newAddress, index, buffer);
        buffer.order(ByteOrder.LITTLE_ENDIAN);
        return length == 2 ? (buffer.getShort() & 0xFFFF) : (buffer.get() & 0xFF);
    }

    void read(short address, Block block, ByteBuffer buffer) {
        read(address, block.readIndex(), buffer);
    }

    private void writeRegister(Block block, Address address, int value, int length) {
        ByteBuffer buffer = ByteBuffer.allocateDirect(length);
        buffer.order(ByteOrder.BIG_ENDIAN);
        if (length == 1) {
            buffer.put((byte) (value & 0xFF));
        } else {
            buffer.putShort((short) value);
        }
        buffer.rewind();
        write(address.value, block, buffer);
    }

    private void write(short address, Block block, ByteBuffer buffer) {
        write(address, block.writeIndex(), buffer);
    }

    private void write(short value, short index, ByteBuffer buffer) {
        if (mDeviceHandle == null) {
            throw new LibUsbException("device handle is null", LibUsb.ERROR_NO_DEVICE);
        }
        int transferred = LibUsb.controlTransfer(mDeviceHandle, CONTROL_ENDPOINT_OUT, REQUEST_ZERO, value, index,
                buffer, TIMEOUT_US);
        if (transferred < 0) {
            throw new LibUsbException("error writing byte buffer", transferred);
        } else if (transferred != buffer.capacity()) {
            throw new LibUsbException("short write: " + transferred + " != " + buffer.capacity(), transferred);
        }
    }

    private void read(short address, short index, ByteBuffer buffer) {
        if (!mRunning) {
            return;
        }
        int transferred = LibUsb.controlTransfer(mDeviceHandle, CONTROL_ENDPOINT_IN, REQUEST_ZERO, address, index,
                buffer, TIMEOUT_US);
        if (transferred < 0) {
            throw new LibUsbException("read error", transferred);
        } else if (transferred != buffer.capacity()) {
            throw new LibUsbException("short read: " + transferred + " != " + buffer.capacity(), transferred);
        }
    }

    private byte[] readEEPROM(short offset, int length) {
        if (offset + length > 256) {
            throw new IllegalArgumentException("cannot read past byte 256 of the EEPROM");
        }

        byte[] data = new byte[length];
        ByteBuffer buffer = ByteBuffer.allocateDirect(1);

        writeRegister(Block.I2C, Address.EEPROM, offset, 1);

        for (int x = 0; x < length; x++) {
            try {
                read(EEPROM_ADDRESS, Block.I2C, buffer);
                data[x] = buffer.get();
                buffer.rewind();
            } catch (RuntimeException e) {
                LOG.log(Level.WARNING, "Error reading EEPROM byte " + x + "/" + length, e);
                break;
            }
        }

        return data;
    }

    // --- Streaming ------------------------------------------------------------

    void startStreaming(IqBlockListener listener) {
        mListener = listener;
        if (mStreaming.compareAndSet(false, true)) {
            resetUsbBuffer();
            List<Transfer> transfers = mTransferManager.getTransfers();
            mEventProcessor.start();
            mTransferManager.setAutoResubmit(true);
            mTransferManager.submitAll(transfers);
        }
    }

    void stopStreaming() {
        stopStreamingInternal();
    }

    private void stopStreamingInternal() {
        if (mStreaming.compareAndSet(true, false)) {
            mTransferManager.setAutoResubmit(false);
            mEventProcessor.stop();
            mTransferManager.cancelAll();
            mEventProcessor.handleFinalEvents();
        }
    }

    private void resetUsbBuffer() {
        writeRegister(Block.USB, Address.USB_EPA_CTL, 0x1002, 2);
        writeRegister(Block.USB, Address.USB_EPA_CTL, 0x0000, 2);
    }

    /** Converts a raw unsigned-8-bit-interleaved-IQ transfer buffer into normalized parallel float arrays. */
    private void dispatchTransfer(ByteBuffer buffer, int length) {
        IqBlockListener listener = mListener;
        if (listener == null) {
            return;
        }

        int sampleCount = length / 2;
        float[] inPhase = new float[sampleCount];
        float[] quadrature = new float[sampleCount];

        for (int i = 0; i < sampleCount; i++) {
            int iByte = buffer.get(i * 2) & 0xFF;
            int qByte = buffer.get(i * 2 + 1) & 0xFF;
            inPhase[i] = (iByte - 127.5f) * BYTE_TO_FLOAT;
            quadrature[i] = (qByte - 127.5f) * BYTE_TO_FLOAT;
        }

        listener.onIqBlock(inPhase, quadrature, sampleCount);
    }

    /** Manages the pool of USB bulk transfer buffers, mirroring sdrtrunk's USBTunerController.TransferManager. */
    private final class TransferManager implements TransferCallback {
        private List<Transfer> mAvailableTransfers;
        private final LinkedTransferQueue<Transfer> mInProgress = new LinkedTransferQueue<>();
        private volatile boolean mAutoResubmit;

        private synchronized List<Transfer> getTransfers() {
            if (mAvailableTransfers == null) {
                mAvailableTransfers = new ArrayList<>();
                for (int x = 0; x < USB_BULK_TRANSFER_BUFFER_POOL_SIZE; x++) {
                    Transfer transfer = LibUsb.allocTransfer();
                    if (transfer == null) {
                        throw new TunerException("Couldn't allocate USB transfer buffer");
                    }
                    ByteBuffer buffer = ByteBuffer.allocateDirect(USB_TRANSFER_BUFFER_SIZE);
                    LibUsb.fillBulkTransfer(transfer, mDeviceHandle, USB_BULK_TRANSFER_ENDPOINT, buffer, this,
                            "buffer-" + x, USB_BULK_TRANSFER_TIMEOUT_MS);
                    mAvailableTransfers.add(transfer);
                }
            }
            return mAvailableTransfers;
        }

        void setAutoResubmit(boolean autoResubmit) {
            mAutoResubmit = autoResubmit;
        }

        void submitAll(List<Transfer> transfers) {
            for (Transfer transfer : transfers) {
                submit(transfer);
            }
        }

        private synchronized void submit(Transfer transfer) {
            int status = LibUsb.submitTransfer(transfer);
            if (status == LibUsb.SUCCESS) {
                mInProgress.add(transfer);
            } else if (status != LibUsb.ERROR_BUSY) {
                LOG.warning("USB transfer submit failed: " + LibUsb.errorName(status));
            }
        }

        void cancelAll() {
            for (Transfer transfer : mInProgress) {
                LibUsb.cancelTransfer(transfer);
            }
        }

        synchronized void freeTransfers() {
            if (mAvailableTransfers != null) {
                for (Transfer transfer : mAvailableTransfers) {
                    try {
                        LibUsb.freeTransfer(transfer);
                    } catch (RuntimeException e) {
                        LOG.log(Level.WARNING, "Error freeing USB transfer buffer", e);
                    }
                }
                mAvailableTransfers.clear();
                mAvailableTransfers = null;
            }
        }

        @Override
        public void processTransfer(Transfer transfer) {
            mInProgress.remove(transfer);

            switch (transfer.status()) {
                case LibUsb.TRANSFER_COMPLETED:
                case LibUsb.TRANSFER_STALL:
                case LibUsb.TRANSFER_TIMED_OUT:
                case LibUsb.TRANSFER_ERROR:
                case LibUsb.TRANSFER_CANCELLED:
                    int length = transfer.actualLength();
                    if (length > 0) {
                        dispatchTransfer(transfer.buffer(), length);
                    }
                    transfer.buffer().rewind();
                    if (mAutoResubmit) {
                        submit(transfer);
                    }
                    break;
                default:
                    transfer.buffer().rewind();
                    break;
            }
        }
    }

    /** Dedicated libusb event pump thread, mirroring sdrtrunk's USBTunerController.UsbEventProcessor. */
    private final class UsbEventProcessor implements Runnable {
        private volatile boolean mProcessing;
        private Thread mThread;

        synchronized void start() {
            if (mThread == null) {
                mProcessing = true;
                mThread = new Thread(this, "sdr-scanner USB event pump");
                mThread.setPriority(Thread.MAX_PRIORITY);
                mThread.start();
            }
        }

        synchronized void stop() {
            mProcessing = false;
            try {
                if (mThread != null) {
                    mThread.join(1000);
                }
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
            mThread = null;
        }

        void handleFinalEvents() {
            try {
                LibUsb.handleEventsTimeout(mDeviceContext, 50);
            } catch (RuntimeException e) {
                LOG.log(Level.WARNING, "Error during final USB event processing", e);
            }
        }

        @Override
        public void run() {
            while (mProcessing) {
                try {
                    LibUsb.handleEventsTimeout(mDeviceContext, 250);
                } catch (RuntimeException e) {
                    LOG.log(Level.WARNING, "Error processing USB events", e);
                }
            }
        }
    }

    // --- Enums / value types ----------------------------------------------------

    enum Address {
        USB_SYSCTL(0x2000), USB_EPA_MAXPKT(0x2158), USB_EPA_CTL(0x2148), DEMOD_CTL(0x3000), GPO(0x3001),
        GPOE(0x3003), GPD(0x3004), DEMOD_CTL_1(0x300B), EEPROM(0xA0);

        final short value;

        Address(int value) {
            this.value = (short) value;
        }
    }

    enum Page {
        ZERO(0x0), ONE(0x1), TEN(0xA);

        final byte value;

        Page(int value) {
            this.value = (byte) (value & 0xFF);
        }
    }

    enum Block {
        USB(1), SYS(2), I2C(6);

        private final int value;

        Block(int value) {
            this.value = value;
        }

        short readIndex() {
            return (short) Integer.rotateLeft(value, 8);
        }

        short writeIndex() {
            return (short) (readIndex() | 0x10);
        }
    }

    /** Sample rates supported by the RTL2832; this app only ever uses RATE_2_400MHZ. */
    enum SampleRate {
        RATE_2_400MHZ(0x0300, 2_400_000);

        final int ratioHigh;
        final int rate;

        SampleRate(int ratioHigh, int rate) {
            this.ratioHigh = ratioHigh;
            this.rate = rate;
        }
    }

    /** Parsed 256-byte EEPROM descriptor: vendor/product/serial labels. */
    final class Descriptor {
        private final byte[] mData;
        private final List<String> mLabels = new ArrayList<>();

        Descriptor(byte[] data) {
            mData = (data != null && data.length == 256) ? data : new byte[256];
            parseLabels();
        }

        boolean isValid() {
            return mData[0] != 0 && mData[1] != 0;
        }

        boolean hasSerial() {
            return mData[6] == (byte) 0xA5 && mLabels.size() > 2;
        }

        String getSerial() {
            return mLabels.size() > 2 ? mLabels.get(2) : "";
        }

        String getVendorLabel() {
            return mLabels.isEmpty() ? "" : mLabels.get(0);
        }

        String getProductLabel() {
            return mLabels.size() > 1 ? mLabels.get(1) : "";
        }

        /** True for rtl-sdr.com Blog V4 dongles, which need extra R828D input-selector/notch handling. */
        boolean isRtlSdrV4() {
            return "RTLSDRBlog".equals(getVendorLabel()) && "Blog V4".equals(getProductLabel());
        }

        private void parseLabels() {
            int start = 0x09;
            while (start < 256) {
                start = parseLabel(start);
            }
        }

        private int parseLabel(int start) {
            if (start > 254 || mData[start + 1] != 0x03) {
                return 256;
            }
            int length = mData[start] & 0xFF;
            if (start + length > 255) {
                return 256;
            }
            byte[] bytes = Arrays.copyOfRange(mData, start + 2, start + length);
            mLabels.add(new String(bytes, Charset.forName("UTF-16LE")));
            return start + length;
        }
    }
}
