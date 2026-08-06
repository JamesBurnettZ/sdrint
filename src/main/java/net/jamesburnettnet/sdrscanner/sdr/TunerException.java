package net.jamesburnettnet.sdrscanner.sdr;

/** Unchecked error from the RTL2832/R820T USB register or streaming layer. */
public class TunerException extends RuntimeException {
    public TunerException(String message) {
        super(message);
    }

    public TunerException(String message, Throwable cause) {
        super(message, cause);
    }
}
