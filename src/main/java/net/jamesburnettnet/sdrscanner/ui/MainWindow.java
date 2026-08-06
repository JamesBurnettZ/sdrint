package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Dimension;
import java.awt.event.WindowAdapter;
import java.awt.event.WindowEvent;
import java.io.IOException;
import java.util.List;
import java.util.Locale;

import javax.swing.JCheckBox;
import javax.swing.JCheckBoxMenuItem;
import javax.swing.JComboBox;
import javax.swing.JFrame;
import javax.swing.JLabel;
import javax.swing.JMenu;
import javax.swing.JMenuBar;
import javax.swing.JOptionPane;
import javax.swing.JPanel;
import javax.swing.JScrollPane;
import javax.swing.JSlider;
import javax.swing.JSplitPane;
import javax.swing.JButton;
import javax.swing.SwingUtilities;
import javax.swing.Timer;
import javax.swing.WindowConstants;

import net.jamesburnettnet.sdrscanner.audio.AudioOutput;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.jamesburnettnet.sdrscanner.model.FrequencyListStore;
import net.jamesburnettnet.sdrscanner.scan.ScanEngine;
import net.jamesburnettnet.sdrscanner.scan.ScannerStateHolder;
import net.jamesburnettnet.sdrscanner.scan.SquelchCalibrator;
import net.jamesburnettnet.sdrscanner.sdr.RtlSdrDevice;
import net.jamesburnettnet.sdrscanner.sdr.SdrDeviceManager;
import net.miginfocom.swing.MigLayout;

/**
 * Top-level application window: wires the device manager, audio output,
 * scan engine, and every widget together. Ported from the C++ app's
 * MainWindow.
 */
public final class MainWindow extends JFrame {
    private record HumOption(int hz, String label) {
        @Override
        public String toString() {
            return label;
        }
    }

    private final SdrDeviceManager deviceManager = new SdrDeviceManager();
    private final AudioOutput audioOutput = new AudioOutput();
    private final ScannerStateHolder stateHolder = new ScannerStateHolder();
    private ScanEngine engine;

    private final DeviceBar deviceBar;
    private final LcdPanel lcdPanel = new LcdPanel();
    private final SignalStripChart signalChart = new SignalStripChart();
    private final ActivityLogWidget activityLog = new ActivityLogWidget();
    private final FrequencyTableView freqTable = new FrequencyTableView();

    private final JButton scanButton = new JButton("Start Scan");
    private final JButton stopButton = new JButton("Stop");
    private final JButton exploreButton = new JButton("Explore...");
    private final JCheckBox muteCheck = new JCheckBox("Mute");
    private final JSlider volumeSlider = new JSlider(0, 100, 80);

    private final JCheckBox humFilterCheck = new JCheckBox("Hum Filter", true);
    private final JComboBox<HumOption> humFilterCombo = new JComboBox<>(new HumOption[] {new HumOption(60, "60 Hz"), new HumOption(50, "50 Hz")});
    private boolean humFilterEnabled = true;
    private int humFilterHz = 60;

    private final JLabel statusLabel = new JLabel("Ready");
    private Timer statusClearTimer;

    public MainWindow() {
        super("SDR Scanner v" + appVersion());
        deviceBar = new DeviceBar(deviceManager);

        setDefaultCloseOperation(WindowConstants.DO_NOTHING_ON_CLOSE);
        addWindowListener(new WindowAdapter() {
            @Override
            public void windowClosing(WindowEvent e) {
                stopScan();
                saveFrequencies();
                dispose();
                System.exit(0);
            }
        });

        audioOutput.start();
        audioOutput.setVolume(0.8);

        lcdPanel.setStateHolder(stateHolder);
        signalChart.setStateHolder(stateHolder);

        buildLayout();
        buildMenuBar();

        Timer highlightTimer = new Timer(150, e -> freqTable.setActiveFrequencyId(stateHolder.read().activeFrequencyId()));
        highlightTimer.start();

        wireDeviceBar();
        wireScanControls();
        wireAudioControls();
        wireHumFilterControls();
        wireCalibrationHandler();
        freqTable.model().setListChangedListener(this::saveFrequencies);

        loadFrequencies();
        deviceManager.rescan();
        deviceBar.refreshCombo();
    }

    private static String appVersion() {
        String v = MainWindow.class.getPackage().getImplementationVersion();
        return v != null ? v : "dev";
    }

    private void buildLayout() {
        JPanel leftPane = new JPanel(new MigLayout("insets 0, wrap 1", "[grow,fill]", "[][][][][grow,fill][grow,fill]"));
        leftPane.add(lcdPanel);

        JPanel controlRow = new JPanel(new MigLayout("insets 0", "[][][]"));
        stopButton.setEnabled(false);
        controlRow.add(scanButton);
        controlRow.add(stopButton);
        controlRow.add(exploreButton);
        leftPane.add(controlRow);

        JPanel audioRow = new JPanel(new MigLayout("insets 0", "[][][grow,fill]"));
        audioRow.add(muteCheck);
        audioRow.add(new JLabel("Volume:"));
        audioRow.add(volumeSlider, "grow");
        leftPane.add(audioRow);

        humFilterCheck.setToolTipText("Notches 50/60Hz mains hum (and its harmonics) out of the demodulated "
                + "audio. Fixes a low hum riding along with clean audio -- usually caused by power/ground "
                + "noise coupled into the SDR, not something in the received signal itself.");
        JPanel humRow = new JPanel(new MigLayout("insets 0", "[][][grow]"));
        humRow.add(humFilterCheck);
        humRow.add(humFilterCombo);
        humRow.add(new JLabel(), "grow");
        leftPane.add(humRow);

        leftPane.add(signalChart, "grow, height 70:100:");
        leftPane.add(activityLog, "grow");

        JSplitPane splitPane = new JSplitPane(JSplitPane.HORIZONTAL_SPLIT, leftPane, freqTable);
        splitPane.setResizeWeight(0.0); // left pane fixed, right (frequency table) absorbs extra space
        splitPane.setDividerLocation(500);

        JPanel root = new JPanel(new MigLayout("insets 0, wrap 1", "[grow,fill]", "[][grow,fill][]"));
        root.add(deviceBar);
        root.add(splitPane, "grow");
        root.add(statusLabel);

        setContentPane(root);
        setSize(new Dimension(1280, 720));
        setLocationRelativeTo(null);
    }

    private void buildMenuBar() {
        JMenuBar menuBar = new JMenuBar();
        JMenu viewMenu = new JMenu("View");
        viewMenu.setMnemonic('V');

        JCheckBoxMenuItem toggleAnalyser = new JCheckBoxMenuItem("Show dBFS Analyser", true);
        toggleAnalyser.addActionListener(e -> signalChart.setVisible(toggleAnalyser.isSelected()));
        viewMenu.add(toggleAnalyser);

        JCheckBoxMenuItem toggleLog = new JCheckBoxMenuItem("Show Activity Log", true);
        toggleLog.addActionListener(e -> activityLog.setVisible(toggleLog.isSelected()));
        viewMenu.add(toggleLog);

        menuBar.add(viewMenu);
        setJMenuBar(menuBar);
    }

    private void showStatus(String message) {
        showStatus(message, 0);
    }

    private void showStatus(String message, int timeoutMs) {
        statusLabel.setText(message);
        if (statusClearTimer != null) {
            statusClearTimer.stop();
        }
        if (timeoutMs > 0) {
            statusClearTimer = new Timer(timeoutMs, e -> statusLabel.setText(" "));
            statusClearTimer.setRepeats(false);
            statusClearTimer.start();
        }
    }

    private void wireDeviceBar() {
        deviceBar.setListener(new DeviceBar.Listener() {
            @Override
            public void onConnectRequested(int index) {
                // Stop any active scan first: reopening/closing the device while ScanEngine's USB pump thread
                // is still active would race with the close.
                stopScan();
                try {
                    deviceManager.openDevice(index);
                    showStatus("Device connected: " + currentDeviceName(), 4000);
                } catch (RuntimeException e) {
                    showStatus("Failed to open device: " + e.getMessage(), 6000);
                }
                deviceBar.updateForState();
            }

            @Override
            public void onDisconnectRequested() {
                stopScan();
                deviceManager.closeDevice();
                showStatus("Device disconnected", 4000);
                deviceBar.updateForState();
            }

            @Override
            public void onDetectRequested() {
                stopScan();
                deviceManager.rescan();
                deviceBar.refreshCombo();
            }
        });
    }

    private String currentDeviceName() {
        return deviceManager.getCurrentDevice().map(RtlSdrDevice::getName).orElse("");
    }

    private void wireScanControls() {
        scanButton.addActionListener(e -> startScan());
        stopButton.addActionListener(e -> stopScan());
        exploreButton.addActionListener(e -> onExploreClicked());
    }

    private void startScan() {
        if (!deviceManager.isDeviceOpen()) {
            JOptionPane.showMessageDialog(this, "No SDR device open. Use Detect first.", "Scan", JOptionPane.WARNING_MESSAGE);
            return;
        }

        List<Frequency> freqs = freqTable.model().enabledItems();
        if (freqs.isEmpty()) {
            JOptionPane.showMessageDialog(this, "Add and enable at least one frequency first.", "Scan", JOptionPane.INFORMATION_MESSAGE);
            return;
        }

        stopScan();

        RtlSdrDevice device;
        try {
            device = deviceManager.reopenCurrentDevice();
        } catch (RuntimeException e) {
            showStatus("Failed to reopen SDR device.", 6000);
            return;
        }

        engine = new ScanEngine();
        wireEngineListeners();
        engine.configure(device, audioOutput, stateHolder, freqs, false);
        engine.start();
        updateButtonsForState(true);
        showStatus("Scanning " + freqs.size() + " frequency(ies)");
    }

    private void onExploreClicked() {
        ExploreDialog dlg = new ExploreDialog(this);
        if (!dlg.showDialog()) {
            return;
        }
        List<Frequency> sweep = dlg.buildSweep();
        if (sweep.isEmpty()) {
            JOptionPane.showMessageDialog(this, "Invalid range/step.", "Explore", JOptionPane.WARNING_MESSAGE);
            return;
        }

        stopScan();

        if (!deviceManager.isDeviceOpen()) {
            JOptionPane.showMessageDialog(this, "No SDR device open. Use Detect first.", "Explore", JOptionPane.WARNING_MESSAGE);
            return;
        }

        RtlSdrDevice device;
        try {
            device = deviceManager.reopenCurrentDevice();
        } catch (RuntimeException e) {
            showStatus("Failed to reopen SDR device.", 6000);
            return;
        }

        engine = new ScanEngine();
        wireEngineListeners();
        engine.configure(device, audioOutput, stateHolder, sweep, true);
        engine.start();
        updateButtonsForState(true);
        showStatus(String.format(Locale.ROOT, "Exploring %.4f -> %.4f MHz", sweep.get(0).mhz(), sweep.get(sweep.size() - 1).mhz()));
    }

    private void stopScan() {
        if (engine == null) {
            return;
        }
        engine.stop();
        engine = null;
        updateButtonsForState(false);
        freqTable.setActiveFrequencyId(null);
    }

    private void wireEngineListeners() {
        engine.setErrorListener(msg -> SwingUtilities.invokeLater(() -> showStatus(msg, 6000)));
        engine.setActivityListener((startTime, freqHz, label, modulation, durationMs) ->
                SwingUtilities.invokeLater(() -> activityLog.addEntry(startTime, freqHz, label, modulation, durationMs)));
        engine.setHumFilterEnabled(humFilterEnabled);
        engine.setHumFilterHz(humFilterHz);
    }

    private void updateButtonsForState(boolean running) {
        scanButton.setEnabled(!running);
        exploreButton.setEnabled(!running);
        stopButton.setEnabled(running);
    }

    private void wireAudioControls() {
        muteCheck.addActionListener(e -> audioOutput.setMuted(muteCheck.isSelected()));
        volumeSlider.addChangeListener(e -> audioOutput.setVolume(volumeSlider.getValue() / 100.0));
    }

    private void wireHumFilterControls() {
        humFilterCheck.addActionListener(e -> {
            humFilterEnabled = humFilterCheck.isSelected();
            if (engine != null) {
                engine.setHumFilterEnabled(humFilterEnabled);
            }
        });
        humFilterCombo.addActionListener(e -> {
            HumOption selected = (HumOption) humFilterCombo.getSelectedItem();
            if (selected != null) {
                humFilterHz = selected.hz();
                if (engine != null) {
                    engine.setHumFilterHz(humFilterHz);
                }
            }
        });
    }

    private void wireCalibrationHandler() {
        freqTable.setCalibrationHandler((freqHz, modulation, onDone) -> {
            if (engine != null) {
                onDone.onResult(false, 0.0, 0.0, "Stop scanning before using Auto Tune.");
                return;
            }
            if (!deviceManager.isDeviceOpen()) {
                onDone.onResult(false, 0.0, 0.0, "No SDR device open. Use Detect first.");
                return;
            }

            RtlSdrDevice device;
            try {
                device = deviceManager.reopenCurrentDevice();
            } catch (RuntimeException e) {
                onDone.onResult(false, 0.0, 0.0, "Failed to reopen SDR device.");
                return;
            }

            SquelchCalibrator calibrator = new SquelchCalibrator(device, freqHz, modulation, onDone::onResult);
            calibrator.start();
        });
    }

    private void loadFrequencies() {
        try {
            List<Frequency> items = FrequencyListStore.loadJson(FrequencyListStore.defaultFilePath());
            freqTable.model().setItems(items);
        } catch (IOException e) {
            showStatus("Could not load saved frequencies: " + e.getMessage(), 6000);
        }
    }

    private void saveFrequencies() {
        try {
            FrequencyListStore.saveJson(FrequencyListStore.defaultFilePath(), freqTable.model().items());
        } catch (IOException e) {
            showStatus("Could not save frequencies: " + e.getMessage(), 6000);
        }
    }
}
