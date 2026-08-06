package net.jamesburnettnet.sdrscanner.app;

import net.jamesburnettnet.sdrscanner.audio.AudioOutput;
import net.jamesburnettnet.sdrscanner.dsp.GrowableFloatArray;

/**
 * Phase 4 throwaway CLI smoke test: plays a synthesized 440Hz tone through
 * AudioOutput for a few seconds, exercising volume and mute -- a hand-run
 * validation step, not part of the shipped app.
 */
public final class AudioSmokeTest {
    public static void main(String[] args) throws InterruptedException {
        AudioOutput audio = new AudioOutput();
        audio.start();
        audio.setVolume(0.5);

        double toneHz = 440.0;
        int sampleRate = 48000;
        double phase = 0.0;
        double phaseInc = 2.0 * Math.PI * toneHz / sampleRate;

        System.out.println("Playing 440Hz tone for 2s at volume 0.5...");
        for (int block = 0; block < 100; block++) { // 100 * 20ms = 2s
            GrowableFloatArray samples = new GrowableFloatArray(960);
            for (int n = 0; n < 960; n++) {
                samples.append((float) (0.3 * Math.sin(phase)));
                phase += phaseInc;
                if (phase > Math.PI) {
                    phase -= 2 * Math.PI;
                }
            }
            audio.pushAudio(samples);
            Thread.sleep(20);
        }

        System.out.println("Muting for 1s...");
        audio.setMuted(true);
        Thread.sleep(1000);

        System.out.println("Unmuting, playing 1s more...");
        audio.setMuted(false);
        for (int block = 0; block < 50; block++) {
            GrowableFloatArray samples = new GrowableFloatArray(960);
            for (int n = 0; n < 960; n++) {
                samples.append((float) (0.3 * Math.sin(phase)));
                phase += phaseInc;
                if (phase > Math.PI) {
                    phase -= 2 * Math.PI;
                }
            }
            audio.pushAudio(samples);
            Thread.sleep(20);
        }

        audio.stop();
        System.out.println("Done.");
    }
}
