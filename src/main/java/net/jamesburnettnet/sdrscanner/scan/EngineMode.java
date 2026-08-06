package net.jamesburnettnet.sdrscanner.scan;

public enum EngineMode {
    IDLE,
    /** Cycling through groups, nothing squelch-open. */
    SCANNING,
    /** Squelch open on a channel, playing audio. */
    HOLDING,
    EXPLORING
}
