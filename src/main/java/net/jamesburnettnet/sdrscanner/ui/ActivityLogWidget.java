package net.jamesburnettnet.sdrscanner.ui;

import java.time.Instant;

import javax.swing.JButton;
import javax.swing.JLabel;
import javax.swing.JPanel;
import javax.swing.JScrollPane;
import javax.swing.JTable;
import javax.swing.ListSelectionModel;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.model.ActivityLogModel;
import net.miginfocom.swing.MigLayout;

/**
 * Displays the activity log: one row per completed transmission, across
 * every channel in whichever group is currently tuned (not just the one
 * being displayed), newest first. Ported from the C++ app's ActivityLogWidget.
 */
public final class ActivityLogWidget extends JPanel {
    private final ActivityLogModel model = new ActivityLogModel();
    private final JTable table = new JTable(model);

    public ActivityLogWidget() {
        setLayout(new MigLayout("insets 0, wrap 1", "[grow,fill]", "[][grow,fill]"));

        table.setSelectionMode(ListSelectionModel.SINGLE_SELECTION);
        table.setRowSelectionAllowed(true);
        table.setColumnSelectionAllowed(false);
        table.setAutoResizeMode(JTable.AUTO_RESIZE_LAST_COLUMN);
        table.getTableHeader().setReorderingAllowed(false);
        table.setFillsViewportHeight(true);
        table.setDefaultRenderer(Object.class, new StripedTableCellRenderer());

        JButton clearButton = new JButton("Clear");
        clearButton.addActionListener(e -> model.clear());

        JPanel headerRow = new JPanel(new MigLayout("insets 0", "[][grow][]"));
        headerRow.add(new JLabel("Activity Log"));
        headerRow.add(new JLabel(), "grow");
        headerRow.add(clearButton);

        add(headerRow);
        add(new JScrollPane(table), "grow");
    }

    public void addEntry(Instant startTime, long freqHz, String label, Modulation modulation, long durationMs) {
        model.addEntry(startTime, freqHz, label, modulation, durationMs);
    }
}
