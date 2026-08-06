package net.jamesburnettnet.sdrscanner.model;

import java.io.BufferedWriter;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

import com.fasterxml.jackson.databind.JsonNode;
import com.fasterxml.jackson.databind.ObjectMapper;
import com.fasterxml.jackson.databind.node.ArrayNode;
import com.fasterxml.jackson.databind.node.ObjectNode;

import net.jamesburnettnet.sdrscanner.dsp.Modulation;

/**
 * JSON persistence for the user's frequency list (frequencies.json), plus
 * CSV export. Ported from the C++ app's FrequencyListStore.
 *
 * <p>Java has no {@code QStandardPaths} equivalent, so {@link #defaultFilePath()}
 * resolves the platform app-data directory manually: {@code %APPDATA%} on
 * Windows, {@code ~/Library/Application Support} on macOS, and
 * {@code $XDG_DATA_HOME} (or {@code ~/.local/share}) on Linux -- each
 * followed by {@code SDR-Scanner/SDR Scanner}, matching the org/app name
 * pairing the C++ app registered with Qt.
 */
public final class FrequencyListStore {
    private static final ObjectMapper MAPPER = new ObjectMapper();

    private FrequencyListStore() {
    }

    public static Path defaultFilePath() {
        Path dir = appDataDir();
        try {
            Files.createDirectories(dir);
        } catch (IOException ignored) {
            // Best-effort; the subsequent save will surface a real error if the directory truly can't be used.
        }
        return dir.resolve("frequencies.json");
    }

    private static Path appDataDir() {
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT);
        String home = System.getProperty("user.home");

        if (os.contains("win")) {
            String appData = System.getenv("APPDATA");
            Path base = appData != null ? Path.of(appData) : Path.of(home, "AppData", "Roaming");
            return base.resolve("SDR-Scanner").resolve("SDR Scanner");
        } else if (os.contains("mac")) {
            return Path.of(home, "Library", "Application Support", "SDR Scanner");
        } else {
            String xdgDataHome = System.getenv("XDG_DATA_HOME");
            Path base = xdgDataHome != null ? Path.of(xdgDataHome) : Path.of(home, ".local", "share");
            return base.resolve("SDR-Scanner").resolve("SDR Scanner");
        }
    }

    /** Not an error if the file doesn't exist yet (first run) -- returns an empty list. */
    public static List<Frequency> loadJson(Path path) throws IOException {
        if (!Files.exists(path)) {
            return new ArrayList<>();
        }

        JsonNode root = MAPPER.readTree(path.toFile());
        List<Frequency> result = new ArrayList<>();
        if (root != null && root.isArray()) {
            for (JsonNode node : root) {
                result.add(frequencyFromJson(node));
            }
        }
        return result;
    }

    public static void saveJson(Path path, List<Frequency> frequencies) throws IOException {
        ArrayNode array = MAPPER.createArrayNode();
        for (Frequency f : frequencies) {
            array.add(frequencyToJson(f));
        }
        MAPPER.writerWithDefaultPrettyPrinter().writeValue(path.toFile(), array);
    }

    public static void exportCsv(Path path, List<Frequency> frequencies) throws IOException {
        try (BufferedWriter writer = Files.newBufferedWriter(path)) {
            writer.write("Label,Frequency_MHz,Modulation,Squelch,Enabled\n");
            for (Frequency f : frequencies) {
                String label = f.getLabel().replace("\"", "'");
                String squelch = f.isAutoSquelch() ? "Auto" : String.format(Locale.ROOT, "%.1f", f.getSquelchDb());
                writer.write("\"" + label + "\"," + String.format(Locale.ROOT, "%.5f", f.mhz()) + ","
                        + f.getModulation() + "," + squelch + "," + (f.isEnabled() ? "1" : "0") + "\n");
            }
        }
    }

    private static ObjectNode frequencyToJson(Frequency f) {
        ObjectNode node = MAPPER.createObjectNode();
        node.put("id", f.getId().toString());
        node.put("label", f.getLabel());
        node.put("hz", (double) f.getHz());
        node.put("modulation", f.getModulation().toString());
        node.put("enabled", f.isEnabled());
        node.put("autoSquelch", f.isAutoSquelch());
        node.put("squelchDb", f.getSquelchDb());
        return node;
    }

    private static Frequency frequencyFromJson(JsonNode node) {
        Frequency f = new Frequency();

        String idStr = node.path("id").asText("");
        try {
            f.setId(idStr.isEmpty() ? UUID.randomUUID() : UUID.fromString(idStr));
        } catch (IllegalArgumentException e) {
            f.setId(UUID.randomUUID());
        }

        f.setLabel(node.path("label").asText(""));
        f.setHz((long) node.path("hz").asDouble(0));
        f.setModulation(Modulation.fromString(node.path("modulation").asText("NFM")));
        f.setEnabled(node.path("enabled").asBoolean(true));
        f.setAutoSquelch(node.path("autoSquelch").asBoolean(true));
        f.setSquelchDb(node.path("squelchDb").asDouble(-50.0));
        return f;
    }
}
