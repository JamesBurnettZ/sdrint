package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Window;
import java.util.ArrayList;
import java.util.List;

import javax.swing.JButton;
import javax.swing.JCheckBox;
import javax.swing.JComboBox;
import javax.swing.JDialog;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.JSpinner;
import javax.swing.SpinnerNumberModel;
import javax.swing.WindowConstants;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.miginfocom.swing.MigLayout;

/**
 * Explore mode setup: sweep between two frequencies at a custom step,
 * generating a synthetic frequency list that reuses the same grouped scan
 * engine (and thus the same 2.4MHz-window speed benefit) as a regular
 * saved-list scan. Ported from the C++ app's ExploreDialog.
 */
public final class ExploreDialog extends JDialog {
    private final JSpinner startSpin = new JSpinner(new SpinnerNumberModel(462.0, 0.01, 6000.0, 0.0025));
    private final JSpinner endSpin = new JSpinner(new SpinnerNumberModel(463.0, 0.01, 6000.0, 0.0025));
    private final JSpinner stepSpin = new JSpinner(new SpinnerNumberModel(0.0125, 0.0001, 10.0, 0.0025));
    private final JComboBox<Modulation> modulationCombo = new JComboBox<>(new Modulation[] {Modulation.NFM, Modulation.FM, Modulation.AM});
    private final JCheckBox autoSquelchCheck = new JCheckBox("Auto squelch", true);
    private final JSpinner squelchSpin = new JSpinner(new SpinnerNumberModel(-50.0, -100.0, 0.0, 0.1));
    private final JButton okButton = new JButton("OK");
    private final JButton cancelButton = new JButton("Cancel");

    private boolean accepted;

    public ExploreDialog(Window owner) {
        super(owner, "Explore Frequency Range", ModalityType.APPLICATION_MODAL);
        setDefaultCloseOperation(WindowConstants.DO_NOTHING_ON_CLOSE);

        ((JSpinner.NumberEditor) startSpin.getEditor()).getFormat().applyPattern("0.0000");
        ((JSpinner.NumberEditor) endSpin.getEditor()).getFormat().applyPattern("0.0000");
        ((JSpinner.NumberEditor) stepSpin.getEditor()).getFormat().applyPattern("0.0000");
        ((JSpinner.NumberEditor) squelchSpin.getEditor()).getFormat().applyPattern("0.0");
        squelchSpin.setEnabled(false);

        autoSquelchCheck.addActionListener(e -> squelchSpin.setEnabled(!autoSquelchCheck.isSelected()));
        okButton.addActionListener(e -> {
            accepted = true;
            dispose();
        });
        cancelButton.addActionListener(e -> {
            accepted = false;
            dispose();
        });

        JLabel explanation = new JLabel("<html>Sweeps from Start to End in Step increments. Frequencies within "
                + "2.4MHz<br>of each other are still captured together for fast simultaneous checking.</html>");

        JPanel form = new JPanel(new MigLayout("insets 0, wrap 2", "[right][grow,fill]"));
        form.add(new JLabel("Start:"));
        form.add(startSpin);
        form.add(new JLabel("End:"));
        form.add(endSpin);
        form.add(new JLabel("Step:"));
        form.add(stepSpin);
        form.add(new JLabel("Mode:"));
        form.add(modulationCombo);
        form.add(new JLabel());
        form.add(autoSquelchCheck);
        form.add(new JLabel("Squelch:"));
        form.add(squelchSpin);

        JPanel buttonRow = new JPanel(new MigLayout("insets 0", "[grow][][]"));
        buttonRow.add(new JLabel(), "grow");
        buttonRow.add(okButton);
        buttonRow.add(cancelButton);

        setLayout(new MigLayout("wrap 1", "[grow,fill]"));
        add(explanation);
        add(form, "gaptop 10");
        add(buttonRow, "gaptop 10");

        getRootPane().setDefaultButton(okButton);
        pack();
        setLocationRelativeTo(owner);
    }

    /** Builds one Frequency per step from start to end (inclusive). Empty if end &lt; start. */
    public List<Frequency> buildSweep() {
        List<Frequency> out = new ArrayList<>();
        double start = ((Number) startSpin.getValue()).doubleValue();
        double end = ((Number) endSpin.getValue()).doubleValue();
        double step = Math.max(0.0001, ((Number) stepSpin.getValue()).doubleValue());
        if (end < start) {
            return out;
        }

        Modulation mod = (Modulation) modulationCombo.getSelectedItem();
        boolean autoSquelch = autoSquelchCheck.isSelected();
        double squelchDb = ((Number) squelchSpin.getValue()).doubleValue();

        int steps = (int) ((end - start) / step + 0.5);
        for (int i = 0; i <= steps; i++) {
            Frequency f = new Frequency();
            f.setMhz(start + i * step);
            f.setLabel("Explore");
            f.setModulation(mod);
            f.setAutoSquelch(autoSquelch);
            f.setSquelchDb(squelchDb);
            f.setEnabled(true);
            out.add(f);
        }
        return out;
    }

    /** Shows the dialog modally and returns true if the user clicked OK. */
    public boolean showDialog() {
        accepted = false;
        setVisible(true);
        return accepted;
    }
}
