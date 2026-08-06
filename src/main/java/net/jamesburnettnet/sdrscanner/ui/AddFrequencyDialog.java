package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Window;
import java.util.UUID;

import javax.swing.JButton;
import javax.swing.JCheckBox;
import javax.swing.JComboBox;
import javax.swing.JDialog;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.JSpinner;
import javax.swing.JTextField;
import javax.swing.SpinnerNumberModel;
import javax.swing.WindowConstants;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.miginfocom.swing.MigLayout;

/**
 * Add/edit form for a single scanned frequency: MHz, label, modulation
 * (FM/NFM/AM), and squelch (auto or manual dB). Ported from the C++ app's
 * AddFrequencyDialog.
 *
 * <p>Also hosts the "Auto Tune" button: a one-shot noise-floor measurement
 * (performed elsewhere, via the handler wired up by whoever owns this
 * dialog) that fills in a fixed manual squelch value, as an alternative
 * to live auto-squelch drifting while scanning. Disables editing/closing
 * while a measurement is in flight, so the dialog can't be destroyed out
 * from under it.
 */
public final class AddFrequencyDialog extends JDialog {
    public interface AutoTuneHandler {
        void onAutoTuneRequested(long freqHz, Modulation modulation);
    }

    private final JSpinner mhzSpin = new JSpinner(new SpinnerNumberModel(462.5625, 0.01, 6000.0, 0.0001));
    private final JTextField labelField = new JTextField();
    private final JComboBox<Modulation> modulationCombo = new JComboBox<>(new Modulation[] {Modulation.NFM, Modulation.FM, Modulation.AM});
    private final JCheckBox autoSquelchCheck = new JCheckBox("Auto squelch", true);
    private final JSpinner squelchSpin = new JSpinner(new SpinnerNumberModel(-50.0, -100.0, 0.0, 0.1));
    private final JButton autoTuneButton = new JButton("Auto Tune");
    private final JLabel calibrationLabel = new JLabel(" ");
    private final JButton okButton = new JButton("OK");
    private final JButton cancelButton = new JButton("Cancel");

    private UUID id;
    private boolean calibrating;
    private boolean accepted;
    private AutoTuneHandler autoTuneHandler;

    public AddFrequencyDialog(Window owner) {
        super(owner, "Frequency", ModalityType.APPLICATION_MODAL);
        setDefaultCloseOperation(WindowConstants.DO_NOTHING_ON_CLOSE);

        ((JSpinner.NumberEditor) mhzSpin.getEditor()).getFormat().applyPattern("0.00000");
        ((JSpinner.NumberEditor) squelchSpin.getEditor()).getFormat().applyPattern("0.0");
        squelchSpin.setEnabled(false);

        labelField.setColumns(24);
        labelField.putClientProperty("JTextField.placeholderText", "e.g. County Fire Dispatch");

        autoSquelchCheck.setToolTipText("Adapts to the noise floor live while scanning. For a fixed value "
                + "instead, uncheck this and use Auto Tune.");
        autoTuneButton.setToolTipText("Briefly tunes the SDR to this frequency, measures the noise floor, "
                + "and fills in a fixed squelch value from it (switches off Auto squelch).");
        calibrationLabel.setForeground(new java.awt.Color(0x66, 0x66, 0x66));

        autoSquelchCheck.addActionListener(e -> squelchSpin.setEnabled(!autoSquelchCheck.isSelected()));
        autoTuneButton.addActionListener(e -> {
            if (autoTuneHandler != null) {
                Frequency tmp = new Frequency();
                tmp.setMhz(((Number) mhzSpin.getValue()).doubleValue());
                autoTuneHandler.onAutoTuneRequested(tmp.getHz(), (Modulation) modulationCombo.getSelectedItem());
            }
        });
        okButton.addActionListener(e -> {
            accepted = true;
            dispose();
        });
        cancelButton.addActionListener(e -> {
            if (!calibrating) {
                accepted = false;
                dispose();
            }
        });

        JPanel form = new JPanel(new MigLayout("insets 0, wrap 2", "[right][grow,fill]"));
        form.add(new JLabel("Frequency:"));
        form.add(mhzSpin);
        form.add(new JLabel("Label:"));
        form.add(labelField);
        form.add(new JLabel("Mode:"));
        form.add(modulationCombo);
        form.add(new JLabel());
        form.add(autoSquelchCheck);

        JPanel squelchRow = new JPanel(new MigLayout("insets 0", "[grow,fill][]"));
        squelchRow.add(squelchSpin, "grow");
        squelchRow.add(autoTuneButton);
        form.add(new JLabel("Squelch:"));
        form.add(squelchRow);
        form.add(new JLabel());
        form.add(calibrationLabel);

        JPanel buttonRow = new JPanel(new MigLayout("insets 0", "[grow][][]"));
        buttonRow.add(new JLabel(), "grow");
        buttonRow.add(okButton);
        buttonRow.add(cancelButton);

        setLayout(new MigLayout("wrap 1", "[grow,fill]"));
        add(form);
        add(buttonRow, "gaptop 10");

        getRootPane().setDefaultButton(okButton);
        pack();
        setLocationRelativeTo(owner);
    }

    public void setAutoTuneHandler(AutoTuneHandler handler) {
        this.autoTuneHandler = handler;
    }

    public void setFrequency(Frequency f) {
        id = f.getId();
        mhzSpin.setValue(f.mhz());
        labelField.setText(f.getLabel());
        modulationCombo.setSelectedItem(f.getModulation());
        autoSquelchCheck.setSelected(f.isAutoSquelch());
        squelchSpin.setValue(f.getSquelchDb());
        squelchSpin.setEnabled(!f.isAutoSquelch());
    }

    public Frequency getFrequency() {
        Frequency f = new Frequency();
        if (id != null) {
            f.setId(id);
        }
        f.setMhz(((Number) mhzSpin.getValue()).doubleValue());
        f.setLabel(labelField.getText().trim());
        f.setModulation((Modulation) modulationCombo.getSelectedItem());
        f.setAutoSquelch(autoSquelchCheck.isSelected());
        f.setSquelchDb(((Number) squelchSpin.getValue()).doubleValue());
        f.setEnabled(true);
        return f;
    }

    public void setCalibrating(boolean active) {
        calibrating = active;
        autoTuneButton.setEnabled(!active);
        okButton.setEnabled(!active);
        cancelButton.setEnabled(!active);
        calibrationLabel.setText(active ? "Measuring noise floor..." : " ");
    }

    public void applyCalibrationResult(double noiseFloorDb, double suggestedSquelchDb) {
        setCalibrating(false);
        autoSquelchCheck.setSelected(false);
        squelchSpin.setEnabled(true);
        squelchSpin.setValue(suggestedSquelchDb);
        calibrationLabel.setText(String.format(java.util.Locale.ROOT, "Measured noise floor: %.1f dBFS", noiseFloorDb));
    }

    public void showCalibrationError(String message) {
        setCalibrating(false);
        calibrationLabel.setText(message);
    }

    /** Shows the dialog modally and returns true if the user clicked OK. */
    public boolean showDialog() {
        accepted = false;
        setVisible(true);
        return accepted;
    }
}
