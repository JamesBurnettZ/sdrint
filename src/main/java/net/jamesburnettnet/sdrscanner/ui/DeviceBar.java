package net.jamesburnettnet.sdrscanner.ui;

import java.util.List;

import javax.swing.JButton;
import javax.swing.JComboBox;
import javax.swing.JLabel;
import javax.swing.JPanel;

import net.jamesburnettnet.sdrscanner.sdr.SdrDeviceManager;
import net.jamesburnettnet.sdrscanner.sdr.UsbDeviceInfo;
import net.miginfocom.swing.MigLayout;

/**
 * Device selection row. Auto-detects on app start; from then on:
 * <ul>
 *   <li>Not connected: shows the device combo, a "Detect" button (re-enumerate USB, e.g. after plugging in a
 *       different SDR), and a "Connect" button.</li>
 *   <li>Connected: shows just "Disconnect" and the connected device's name -- Detect/combo are hidden since
 *       only one device is used at a time.</li>
 * </ul>
 * Ported from the C++ app's DeviceBar. Reads state directly from
 * {@link SdrDeviceManager}, but delegates actual connect/disconnect/detect
 * actions to a {@link Listener} rather than mutating the manager itself --
 * matching the C++ original's separation, since the caller (MainWindow)
 * needs to stop any active scan before touching the device.
 */
public final class DeviceBar extends JPanel {
    public interface Listener {
        void onConnectRequested(int index);

        void onDisconnectRequested();

        void onDetectRequested();
    }

    private record ComboItem(int index, String label) {
        @Override
        public String toString() {
            return label;
        }
    }

    private final SdrDeviceManager manager;
    private Listener listener;

    private final JLabel deviceLabel = new JLabel("SDR Device:");
    private final JComboBox<ComboItem> combo = new JComboBox<>();
    private final JButton detectButton = new JButton("Detect");
    private final JButton connectButton = new JButton("Connect");
    private final JLabel statusLabel = new JLabel("No device");

    public DeviceBar(SdrDeviceManager manager) {
        this.manager = manager;

        setLayout(new MigLayout("insets 0", "[][grow,fill][][][]"));
        combo.setPrototypeDisplayValue(new ComboItem(-1, "X".repeat(40)));
        statusLabel.setForeground(UiColors.DEVICE_STATUS_DISCONNECTED);
        statusLabel.putClientProperty("html.disable", null);
        setBoldColor(statusLabel, UiColors.DEVICE_STATUS_DISCONNECTED);

        add(deviceLabel);
        add(combo);
        add(detectButton);
        add(connectButton);
        add(statusLabel);

        detectButton.addActionListener(e -> {
            if (listener != null) {
                listener.onDetectRequested();
            }
        });
        connectButton.addActionListener(e -> {
            if (listener == null) {
                return;
            }
            if (manager.isDeviceOpen()) {
                listener.onDisconnectRequested();
                return;
            }
            ComboItem selected = (ComboItem) combo.getSelectedItem();
            if (selected != null && selected.index() >= 0) {
                listener.onConnectRequested(selected.index());
            }
        });
        combo.addActionListener(e -> updateForState());

        refreshCombo();
    }

    public void setListener(Listener listener) {
        this.listener = listener;
    }

    /** Rebuilds the device combo from the manager's last {@code rescan()} and refreshes connect/status state. */
    public void refreshCombo() {
        combo.removeAllItems();
        List<UsbDeviceInfo> devices = manager.getDevices();
        for (int i = 0; i < devices.size(); i++) {
            combo.addItem(new ComboItem(i, devices.get(i).label()));
        }
        if (combo.getItemCount() == 0) {
            combo.addItem(new ComboItem(-1, "(no devices found -- click Detect)"));
        }
        updateForState();
    }

    /** Call after the manager's open/close state changes, to reflect it in the UI. */
    public void updateForState() {
        boolean connected = manager.isDeviceOpen();

        combo.setVisible(!connected);
        detectButton.setVisible(!connected);
        deviceLabel.setVisible(!connected);

        if (connected) {
            connectButton.setText("Disconnect");
            String name = manager.getCurrentDevice().map(net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice::getName).orElse("");
            statusLabel.setText("Connected: " + name);
            setBoldColor(statusLabel, UiColors.DEVICE_STATUS_CONNECTED);
        } else {
            connectButton.setText("Connect");
            ComboItem selected = (ComboItem) combo.getSelectedItem();
            connectButton.setEnabled(selected != null && selected.index() >= 0);
            statusLabel.setText("No device");
            setBoldColor(statusLabel, UiColors.DEVICE_STATUS_DISCONNECTED);
        }
    }

    private static void setBoldColor(JLabel label, java.awt.Color color) {
        label.setForeground(color);
        label.setFont(label.getFont().deriveFont(java.awt.Font.BOLD));
    }
}
