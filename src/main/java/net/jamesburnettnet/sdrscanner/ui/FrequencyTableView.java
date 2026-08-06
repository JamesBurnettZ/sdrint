package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Color;
import java.awt.Component;
import java.awt.Window;
import java.awt.event.MouseAdapter;
import java.awt.event.MouseEvent;
import java.io.IOException;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

import javax.swing.JButton;
import javax.swing.JFileChooser;
import javax.swing.JLabel;
import javax.swing.JOptionPane;
import javax.swing.JPanel;
import javax.swing.JScrollPane;
import javax.swing.JTable;
import javax.swing.ListSelectionModel;
import javax.swing.SwingUtilities;
import javax.swing.filechooser.FileNameExtensionFilter;
import javax.swing.table.DefaultTableCellRenderer;
import javax.swing.table.TableRowSorter;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;
import net.jamesburnettnet.sdrscanner.model.Frequency;
import net.jamesburnettnet.sdrscanner.model.FrequencyListModel;
import net.jamesburnettnet.sdrscanner.model.FrequencyListStore;
import net.miginfocom.swing.MigLayout;

/**
 * Composite widget: the frequency table plus Add/Edit/Delete/Import/Export
 * controls. Owns the FrequencyListModel. Sortable by clicking a column
 * header. Ported from the C++ app's FrequencyTableView.
 *
 * <p>Qt's {@code QSortFilterProxyModel} (sorting on the numeric EditRole)
 * has no direct Swing equivalent; instead {@link TableRowSorter} sorts
 * using {@link FrequencyListModel#getColumnClass}, which already returns
 * {@code Double.class} for the frequency column, giving the same
 * numeric-not-lexical ordering for free.
 */
public final class FrequencyTableView extends JPanel {
    public interface CalibrationResultListener {
        void onResult(boolean ok, double noiseFloorDb, double suggestedSquelchDb, String error);
    }

    /** Supplied by whoever owns the live SDR device (MainWindow), since this widget only knows the frequency list. */
    public interface CalibrationRequestHandler {
        void requestCalibration(long freqHz, Modulation modulation, CalibrationResultListener onDone);
    }

    private final FrequencyListModel model = new FrequencyListModel();
    private final JTable table = new JTable(model);
    private final TableRowSorter<FrequencyListModel> sorter = new TableRowSorter<>(model);
    private CalibrationRequestHandler calibrationHandler;

    public FrequencyTableView() {
        setLayout(new MigLayout("insets 0, wrap 1", "[grow,fill]", "[][grow,fill][]"));

        table.setRowSorter(sorter);
        table.setSelectionMode(ListSelectionModel.MULTIPLE_INTERVAL_SELECTION);
        table.setRowSelectionAllowed(true);
        table.setColumnSelectionAllowed(false);
        table.setAutoResizeMode(JTable.AUTO_RESIZE_LAST_COLUMN);
        table.getTableHeader().setReorderingAllowed(false);
        table.setFillsViewportHeight(true);

        table.getColumnModel().getColumn(FrequencyListModel.COL_FREQUENCY)
                .setCellRenderer(rowAwareRenderer(v -> String.format(Locale.ROOT, "%.5f", (Double) v)));
        table.getColumnModel().getColumn(FrequencyListModel.COL_LABEL).setCellRenderer(rowAwareRenderer(null));
        table.getColumnModel().getColumn(FrequencyListModel.COL_MODULATION).setCellRenderer(rowAwareRenderer(null));
        table.getColumnModel().getColumn(FrequencyListModel.COL_SQUELCH).setCellRenderer(rowAwareRenderer(null));
        // COL_ENABLED is left with JTable's default Boolean checkbox renderer/editor.

        table.addMouseListener(new MouseAdapter() {
            @Override
            public void mouseClicked(MouseEvent e) {
                if (e.getClickCount() == 2) {
                    editSelected();
                }
            }
        });

        JButton addBtn = new JButton("Add...");
        JButton editBtn = new JButton("Edit...");
        JButton deleteBtn = new JButton("Delete");
        JButton importBtn = new JButton("Import...");
        JButton exportBtn = new JButton("Export...");
        JButton selectAllBtn = new JButton("Select All");
        JButton deselectAllBtn = new JButton("Deselect All");
        selectAllBtn.setToolTipText("Enable all frequencies");
        deselectAllBtn.setToolTipText("Disable all frequencies");

        addBtn.addActionListener(e -> addFrequency());
        editBtn.addActionListener(e -> editSelected());
        deleteBtn.addActionListener(e -> deleteSelected());
        importBtn.addActionListener(e -> importList());
        exportBtn.addActionListener(e -> exportList());
        selectAllBtn.addActionListener(e -> setEnabledForVisible(true));
        deselectAllBtn.addActionListener(e -> setEnabledForVisible(false));

        JPanel selectionRow = new JPanel(new MigLayout("insets 0", "[grow][][]"));
        selectionRow.add(new JLabel(), "grow");
        selectionRow.add(selectAllBtn);
        selectionRow.add(deselectAllBtn);

        JPanel buttonRow = new JPanel(new MigLayout("insets 0", "[][][][grow][][]"));
        buttonRow.add(addBtn);
        buttonRow.add(editBtn);
        buttonRow.add(deleteBtn);
        buttonRow.add(new JLabel(), "grow");
        buttonRow.add(importBtn);
        buttonRow.add(exportBtn);

        add(selectionRow);
        add(new JScrollPane(table), "grow");
        add(buttonRow);
    }

    public FrequencyListModel model() {
        return model;
    }

    public List<Integer> selectedRows() {
        List<Integer> rows = new ArrayList<>();
        for (int viewRow : table.getSelectedRows()) {
            rows.add(table.convertRowIndexToModel(viewRow));
        }
        return rows;
    }

    public void setCalibrationHandler(CalibrationRequestHandler handler) {
        this.calibrationHandler = handler;
    }

    /** Highlights (and scrolls to) the row for this Frequency id, e.g. during an active call; null clears it. */
    public void setActiveFrequencyId(UUID id) {
        model.setActiveId(id);
        int sourceRow = model.rowForId(id);
        if (sourceRow < 0) {
            return;
        }
        int viewRow = table.convertRowIndexToView(sourceRow);
        if (viewRow >= 0) {
            table.scrollRectToVisible(table.getCellRect(viewRow, 0, true));
        }
    }

    private void addFrequency() {
        AddFrequencyDialog dlg = new AddFrequencyDialog(SwingUtilities.getWindowAncestor(this));
        wireCalibration(dlg);
        if (dlg.showDialog()) {
            model.addFrequency(dlg.getFrequency());
        }
    }

    private void editSelected() {
        List<Integer> rows = selectedRows();
        if (rows.size() != 1) {
            return;
        }
        int row = rows.get(0);

        AddFrequencyDialog dlg = new AddFrequencyDialog(SwingUtilities.getWindowAncestor(this));
        dlg.setFrequency(model.at(row));
        wireCalibration(dlg);
        if (dlg.showDialog()) {
            model.updateFrequency(row, dlg.getFrequency());
        }
    }

    private void wireCalibration(AddFrequencyDialog dlg) {
        if (calibrationHandler == null) {
            return;
        }
        dlg.setAutoTuneHandler((freqHz, modulation) -> {
            dlg.setCalibrating(true);
            calibrationHandler.requestCalibration(freqHz, modulation, (ok, noiseFloorDb, suggestedDb, error) ->
                    SwingUtilities.invokeLater(() -> {
                        if (ok) {
                            dlg.applyCalibrationResult(noiseFloorDb, suggestedDb);
                        } else {
                            dlg.showCalibrationError(error);
                        }
                    }));
        });
    }

    private void deleteSelected() {
        List<Integer> rows = selectedRows();
        if (rows.isEmpty()) {
            return;
        }
        int confirm = JOptionPane.showConfirmDialog(this, "Delete " + rows.size() + " frequency(ies)?", "Delete",
                JOptionPane.YES_NO_OPTION);
        if (confirm != JOptionPane.YES_OPTION) {
            return;
        }
        model.removeRows(rows);
    }

    private void importList() {
        JFileChooser chooser = new JFileChooser();
        chooser.setDialogTitle("Import Frequencies");
        chooser.setFileFilter(new FileNameExtensionFilter("Frequency List (*.json)", "json"));
        if (chooser.showOpenDialog(this) != JFileChooser.APPROVE_OPTION) {
            return;
        }
        try {
            List<Frequency> imported = FrequencyListStore.loadJson(chooser.getSelectedFile().toPath());
            List<Frequency> merged = model.items();
            merged.addAll(imported);
            model.setItems(merged);
        } catch (IOException e) {
            JOptionPane.showMessageDialog(this, e.getMessage(), "Import Failed", JOptionPane.WARNING_MESSAGE);
        }
    }

    private void exportList() {
        JFileChooser chooser = new JFileChooser();
        chooser.setDialogTitle("Export Frequencies");
        FileNameExtensionFilter csvFilter = new FileNameExtensionFilter("CSV (*.csv)", "csv");
        chooser.setFileFilter(csvFilter);
        chooser.addChoosableFileFilter(new FileNameExtensionFilter("Frequency List JSON (*.json)", "json"));
        if (chooser.showSaveDialog(this) != JFileChooser.APPROVE_OPTION) {
            return;
        }

        Path path = chooser.getSelectedFile().toPath();
        try {
            if (path.toString().toLowerCase(Locale.ROOT).endsWith(".json")) {
                FrequencyListStore.saveJson(path, model.items());
            } else {
                FrequencyListStore.exportCsv(path, model.items());
            }
        } catch (IOException e) {
            JOptionPane.showMessageDialog(this, e.getMessage(), "Export Failed", JOptionPane.WARNING_MESSAGE);
        }
    }

    private void setEnabledForVisible(boolean enabled) {
        List<Integer> rows = new ArrayList<>();
        for (int viewRow = 0; viewRow < table.getRowCount(); viewRow++) {
            rows.add(table.convertRowIndexToModel(viewRow));
        }
        model.setEnabledForRows(rows, enabled);
    }

    private DefaultTableCellRenderer rowAwareRenderer(java.util.function.Function<Object, String> formatter) {
        return new DefaultTableCellRenderer() {
            @Override
            public Component getTableCellRendererComponent(JTable t, Object value, boolean isSelected,
                                                             boolean hasFocus, int row, int column) {
                Object display = (formatter != null && value != null) ? formatter.apply(value) : value;
                Component c = super.getTableCellRendererComponent(t, display, isSelected, hasFocus, row, column);
                if (!isSelected) {
                    int modelRow = t.convertRowIndexToModel(row);
                    Frequency f = model.at(modelRow);
                    boolean active = f.getId().equals(model.getActiveId());
                    c.setBackground(active ? UiColors.ACTIVE_ROW_HIGHLIGHT : (row % 2 == 0 ? Color.WHITE : new Color(0xF0, 0xF0, 0xF0)));
                }
                return c;
            }
        };
    }
}
