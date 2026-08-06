package net.jamesburnettnet.sdrscanner.model;

import java.time.Instant;
import java.time.ZoneId;
import java.time.format.DateTimeFormatter;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import javax.swing.table.AbstractTableModel;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;

/**
 * Table model backing the activity log: one row per completed transmission
 * (squelch open -&gt; close), newest first. Capped so a long session doesn't
 * grow this unboundedly. Ported from the C++ app's ActivityLogModel;
 * purely in-memory, no persistence.
 */
public final class ActivityLogModel extends AbstractTableModel {
    public static final int COL_TIME = 0;
    public static final int COL_FREQUENCY = 1;
    public static final int COL_LABEL = 2;
    public static final int COL_DURATION = 3;
    private static final int COLUMN_COUNT = 4;
    private static final String[] HEADERS = {"Time", "Frequency", "Label", "Duration"};
    private static final int MAX_ENTRIES = 500;
    private static final DateTimeFormatter TIME_FORMAT = DateTimeFormatter.ofPattern("HH:mm:ss")
            .withZone(ZoneId.systemDefault());

    public record Entry(Instant startTime, long freqHz, String label, Modulation modulation, long durationMs) {
    }

    private final List<Entry> entries = new ArrayList<>(); // newest first

    @Override
    public int getRowCount() {
        return entries.size();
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
    public Object getValueAt(int rowIndex, int columnIndex) {
        Entry e = entries.get(rowIndex);
        return switch (columnIndex) {
            case COL_TIME -> TIME_FORMAT.format(e.startTime());
            case COL_FREQUENCY -> String.format(Locale.ROOT, "%.4f MHz", e.freqHz() / 1_000_000.0);
            case COL_LABEL -> e.label().isEmpty() ? "(unlabeled)" : e.label();
            case COL_DURATION -> String.format(Locale.ROOT, "%.1fs", e.durationMs() / 1000.0);
            default -> "";
        };
    }

    public void addEntry(Instant startTime, long freqHz, String label, Modulation modulation, long durationMs) {
        entries.add(0, new Entry(startTime, freqHz, label, modulation, durationMs));
        fireTableRowsInserted(0, 0);

        if (entries.size() > MAX_ENTRIES) {
            int removedFrom = MAX_ENTRIES;
            int removedTo = entries.size() - 1;
            for (int i = entries.size() - 1; i >= MAX_ENTRIES; i--) {
                entries.remove(i);
            }
            fireTableRowsDeleted(removedFrom, removedTo);
        }
    }

    public void clear() {
        if (entries.isEmpty()) {
            return;
        }
        entries.clear();
        fireTableDataChanged();
    }
}
