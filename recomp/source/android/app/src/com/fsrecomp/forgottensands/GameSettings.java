package com.fsrecomp.forgottensands;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Step 37: the few settings the Android start screen changes, kept in files/settings.toml (the same plain file the
 * game reads next to its program, see src/runtime/user/config.cpp). Only the lines of these keys are changed; the
 * rest of the file (comments, other keys) stays as it is. A missing key means the game's default.
 */
final class GameSettings {
    private final File file;
    private String text;

    GameSettings(File file) {
        this.file = file;
        String t = "";
        if (file.isFile()) {
            try (FileInputStream in = new FileInputStream(file)) {
                byte[] b = new byte[(int) Math.min(file.length(), 1 << 20)];
                int n = 0, r;
                while (n < b.length && (r = in.read(b, n, b.length - n)) > 0) n += r;
                t = new String(b, 0, n, StandardCharsets.UTF_8);
            } catch (Exception ignored) {
            }
        }
        text = t;
    }

    private static Pattern line(String key) {
        return Pattern.compile("^[ \\t]*" + Pattern.quote(key) + "[ \\t]*=[ \\t]*([^\\r\\n#]*?)[ \\t]*(#[^\\r\\n]*)?$", Pattern.MULTILINE);
    }

    /** The value as written in the file (strings without their quotes), or {@code fallback}. */
    String get(String key, String fallback) {
        Matcher m = line(key).matcher(text);
        if (!m.find()) return fallback;
        String v = m.group(1).trim();
        if (v.length() >= 2 && v.startsWith("\"") && v.endsWith("\"")) v = v.substring(1, v.length() - 1);
        return v;
    }

    /** Sets a key (value written as given: pass quotes for strings) and saves the file. */
    boolean set(String key, String value) {
        Matcher m = line(key).matcher(text);
        String l = key + " = " + value;
        if (m.find()) text = text.substring(0, m.start()) + l + text.substring(m.end());
        else text = text + (text.isEmpty() || text.endsWith("\n") ? "" : "\n") + l + "\n";
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (Exception e) {
            return false;
        }
    }
}
