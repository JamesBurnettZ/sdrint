package net.jamesburnettnet.sdrscanner.dsp;

/** Demodulation mode for a scanned frequency. */
public enum Modulation {
    /** Wide FM (e.g. broadcast / wide analog). */
    FM,
    /** Narrowband FM (typical land-mobile / public-safety analog). */
    NFM,
    /** Amplitude modulation (aviation, etc.). */
    AM;

    public static Modulation fromString(String s) {
        if (s == null) {
            return NFM;
        }
        String u = s.trim().toUpperCase();
        if (u.equals("FM")) {
            return FM;
        }
        if (u.equals("AM")) {
            return AM;
        }
        return NFM;
    }
}
