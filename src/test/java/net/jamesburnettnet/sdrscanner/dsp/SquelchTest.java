package net.jamesburnettnet.sdrscanner.dsp;

import org.junit.jupiter.api.Test;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;

class SquelchTest {
    @Test
    void manualThresholdHasHysteresis() {
        Squelch squelch = new Squelch();
        squelch.setManual(-50.0);

        assertFalse(squelch.update(-60.0), "below threshold should stay closed");
        assertTrue(squelch.update(-40.0), "above threshold should open");
        // Between threshold and threshold-hysteresis, an already-open squelch must stay open (no chatter).
        assertTrue(squelch.update(-51.0), "power just below threshold but within hysteresis band must stay open");
        assertFalse(squelch.update(-54.0), "power below threshold-hysteresis(3dB) must close");
    }

    @Test
    void autoModeStopsTrackingNoiseFloorOnceOpen() {
        Squelch squelch = new Squelch();
        squelch.setAuto(10.0);

        // First sample initializes the noise floor directly (squelch starts closed).
        squelch.update(-90.0);
        assertEquals(-90.0, squelch.noiseFloorDb(), 1e-9);
        assertEquals(-80.0, squelch.thresholdDb(), 1e-9, "auto threshold = noiseFloor + margin");

        // The transitional closed->open reading still blends in once (the noise-floor gate uses the open state
        // from *before* this call's transition, matching the C++ reference's call order exactly).
        boolean opened = squelch.update(-40.0);
        assertTrue(opened);
        double floorAfterTransition = squelch.noiseFloorDb();
        assertTrue(floorAfterTransition > -90.0, "the transitional reading still blends into the floor once");

        // But once squelch is *already* open going into a call, the noise floor must not drift further -- this
        // is what stops a long transmission from dragging the tracked floor upward.
        boolean stillOpen = squelch.update(-40.0);
        assertTrue(stillOpen);
        assertEquals(floorAfterTransition, squelch.noiseFloorDb(), 1e-9,
                "noise floor must not update on subsequent calls while squelch stays open");
    }

    @Test
    void marginTightensAfterChatter() {
        Squelch squelch = new Squelch();
        squelch.setAuto(10.0);
        squelch.update(-90.0); // initialize noise floor, threshold = -80

        // Alternate above/below threshold repeatedly within the chatter window to rack up transitions.
        for (int i = 0; i < 5; i++) {
            squelch.update(-40.0); // opens
            squelch.update(-95.0); // closes (well below threshold - hysteresis)
        }
        // Pad out the rest of the 220-block chatter window with quiet (closed) samples.
        for (int i = 0; i < 210; i++) {
            squelch.update(-90.0);
        }

        assertEquals(12.0, squelch.marginDb(), 1e-9, "5 open/close cycles (10 transitions) should tighten margin by +2dB once");
    }

    @Test
    void resetClearsOpenStateAndNoiseFloorInitialization() {
        Squelch squelch = new Squelch();
        squelch.setAuto(10.0);
        squelch.update(-90.0);
        squelch.update(-40.0);
        assertTrue(squelch.isOpen());

        squelch.reset();
        assertFalse(squelch.isOpen());

        // After reset, the very next update() re-initializes the noise floor directly (not EMA-blended).
        squelch.update(-70.0);
        assertEquals(-70.0, squelch.noiseFloorDb(), 1e-9);
    }
}
