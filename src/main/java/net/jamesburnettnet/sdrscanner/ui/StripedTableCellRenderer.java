package net.jamesburnettnet.sdrscanner.ui;

import java.awt.Color;
import java.awt.Component;

import javax.swing.JTable;
import javax.swing.table.DefaultTableCellRenderer;

/** Alternating row-color renderer, matching Qt's QTableView::setAlternatingRowColors(true) default look. */
class StripedTableCellRenderer extends DefaultTableCellRenderer {
    private static final Color STRIPE = new Color(0xF0, 0xF0, 0xF0);

    @Override
    public Component getTableCellRendererComponent(JTable table, Object value, boolean isSelected, boolean hasFocus,
                                                     int row, int column) {
        Component c = super.getTableCellRendererComponent(table, value, isSelected, hasFocus, row, column);
        if (!isSelected) {
            c.setBackground(row % 2 == 0 ? Color.WHITE : STRIPE);
        }
        return c;
    }
}
