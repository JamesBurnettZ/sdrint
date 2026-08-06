package net.jamesburnettnet.sdrscanner.app;

import javax.swing.SwingUtilities;

import net.jamesburnettnet.sdrscanner.ui.MainWindow;

public final class Main {
    public static void main(String[] args) {
        SwingUtilities.invokeLater(() -> new MainWindow().setVisible(true));
    }
}
