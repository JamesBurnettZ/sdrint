package net.jamesburnettnet.sdrscanner.model;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Objects;
import java.util.UUID;

import javax.swing.table.AbstractTableModel;

/**
 * Table model backing the main frequency list UI. Owns the authoritative
 * in-memory list of Frequency entries. Ported from the C++ app's
 * FrequencyListModel (a QAbstractTableModel) onto Swing's AbstractTableModel.
 *
 * <p>Qt's DisplayRole/EditRole split (numeric EditRole for correct sort,
 * formatted DisplayRole for display) has no direct Swing equivalent;
 * instead {@link #getValueAt} returns the raw numeric MHz value for the
 * frequency column (so a {@code TableRowSorter} sorts numerically by
 * default) and a Phase 6 custom cell renderer formats it for display.
 * Likewise, the active-row highlight (Qt's BackgroundRole) is purely a
 * rendering concern applied by a custom cell renderer in the UI layer,
 * which reads {@link #getActiveId()}; this model only tracks which id is
 * active and fires the row-changed events needed to trigger a repaint.
 */
public final class FrequencyListModel extends AbstractTableModel {
    public static final int COL_ENABLED = 0;
    public static final int COL_FREQUENCY = 1;
    public static final int COL_LABEL = 2;
    public static final int COL_MODULATION = 3;
    public static final int COL_SQUELCH = 4;
    private static final int COLUMN_COUNT = 5;
    private static final String[] HEADERS = {"On", "Frequency (MHz)", "Label", "Mode", "Squelch"};

    public interface ListChangedListener {
        void onListChanged();
    }

    private final List<Frequency> items = new ArrayList<>();
    private UUID activeId;
    private ListChangedListener listChangedListener;

    public void setListChangedListener(ListChangedListener listener) {
        this.listChangedListener = listener;
    }

    private void fireListChanged() {
        if (listChangedListener != null) {
            listChangedListener.onListChanged();
        }
    }

    @Override
    public int getRowCount() {
        return items.size();
    }

    @Override
    public int getColumnCount() {
        return COLUMN_COUNT;
    }

    @Override
    public String getColumnName(int column) {
        return HEADERS[column];
    }

    @Override
    public Class<?> getColumnClass(int columnIndex) {
        return switch (columnIndex) {
            case COL_ENABLED -> Boolean.class;
            case COL_FREQUENCY -> Double.class; // numeric, so a TableRowSorter orders by value, not lexically
            default -> String.class;
        };
    }

    @Override
    public boolean isCellEditable(int rowIndex, int columnIndex) {
        return columnIndex == COL_ENABLED;
    }

    @Override
    public Object getValueAt(int rowIndex, int columnIndex) {
        Frequency f = items.get(rowIndex);
        return switch (columnIndex) {
            case COL_ENABLED -> f.isEnabled();
            case COL_FREQUENCY -> f.mhz();
            case COL_LABEL -> f.getLabel();
            case COL_MODULATION -> f.getModulation().toString();
            case COL_SQUELCH -> f.isAutoSquelch() ? "Auto" : String.format(Locale.ROOT, "%.1f", f.getSquelchDb());
            default -> null;
        };
    }

    @Override
    public void setValueAt(Object value, int rowIndex, int columnIndex) {
        if (columnIndex == COL_ENABLED && value instanceof Boolean enabled) {
            items.get(rowIndex).setEnabled(enabled);
            fireTableCellUpdated(rowIndex, columnIndex);
            fireListChanged();
        }
    }

    public void addFrequency(Frequency frequency) {
        int row = items.size();
        items.add(frequency);
        fireTableRowsInserted(row, row);
        fireListChanged();
    }

    public void updateFrequency(int row, Frequency frequency) {
        if (row < 0 || row >= items.size()) {
            return;
        }
        items.set(row, frequency);
        fireTableRowsUpdated(row, row);
        fireListChanged();
    }

    public void removeRows(List<Integer> rows) {
        List<Integer> sorted = new ArrayList<>(rows);
        sorted.sort(Collections.reverseOrder());
        for (int row : sorted) {
            if (row < 0 || row >= items.size()) {
                continue;
            }
            items.remove(row);
            fireTableRowsDeleted(row, row);
        }
        fireListChanged();
    }

    public Frequency at(int row) {
        return items.get(row);
    }

    public List<Frequency> items() {
        return new ArrayList<>(items);
    }

    public List<Frequency> enabledItems() {
        List<Frequency> out = new ArrayList<>();
        for (Frequency f : items) {
            if (f.isEnabled()) {
                out.add(f);
            }
        }
        return out;
    }

    public void setItems(List<Frequency> newItems) {
        items.clear();
        items.addAll(newItems);
        fireTableDataChanged();
        fireListChanged();
    }

    /** Sets enabled/disabled for exactly the given rows (used by Select All / Deselect All). */
    public void setEnabledForRows(List<Integer> rows, boolean enabled) {
        for (int row : rows) {
            if (row < 0 || row >= items.size()) {
                continue;
            }
            items.get(row).setEnabled(enabled);
            fireTableCellUpdated(row, COL_ENABLED);
        }
        if (!rows.isEmpty()) {
            fireListChanged();
        }
    }

    /** Highlights the row for this Frequency id (e.g. during an active call); pass null to clear the highlight. */
    public void setActiveId(UUID id) {
        if (Objects.equals(activeId, id)) {
            return;
        }
        int oldRow = rowForId(activeId);
        int newRow = rowForId(id);
        activeId = id;
        if (oldRow >= 0) {
            fireTableRowsUpdated(oldRow, oldRow);
        }
        if (newRow >= 0) {
            fireTableRowsUpdated(newRow, newRow);
        }
    }

    public UUID getActiveId() {
        return activeId;
    }

    public int rowForId(UUID id) {
        if (id == null) {
            return -1;
        }
        for (int i = 0; i < items.size(); i++) {
            if (id.equals(items.get(i).getId())) {
                return i;
            }
        }
        return -1;
    }
}
