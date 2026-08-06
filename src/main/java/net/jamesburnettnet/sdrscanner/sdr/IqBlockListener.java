package net.jamesburnettnet.sdrscanner.sdr;

/**
 * Receives normalized (roughly -1..1) wideband IQ blocks from the device's
 * streaming callback thread. Implementations must return quickly -- this is
 * called directly from the USB event-pump thread, matching the C++ app's
 * rtlsdr_read_async callback contract.
 */
@FunctionalInterface
public interface IqBlockListener {
    void onIqBlock(float[] inPhase, float[] quadrature, int length);
}
