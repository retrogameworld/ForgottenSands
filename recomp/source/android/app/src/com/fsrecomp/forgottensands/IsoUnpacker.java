package com.fsrecomp.forgottensands;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.channels.FileChannel;
import java.util.ArrayList;
import java.util.List;

/**
 * Step 37: unpacks an Xbox 360 game disc image (XDVDFS, at 0 / 0x2080000 / 0xFD90000 / 0x18300000) into a folder.
 * The same reading as the PC version's src/runtime/kernel/io/iso_extract.cpp. Plain Java (tested on the PC too).
 */
public final class IsoUnpacker {
    public interface Progress { void update(long done, long total); }

    private static final long SECTOR = 2048;
    private static final long[] PARTITIONS = { 0L, 0x2080000L, 0xFD90000L, 0x18300000L };

    private final FileChannel ch;
    private final Progress progress;
    private long base, total, done;

    private IsoUnpacker(FileChannel ch, Progress progress) { this.ch = ch; this.progress = progress; }

    /** Copies every file of the disc image into {@code to}. Throws with a readable message on failure. */
    public static void unpack(FileChannel ch, File to, Progress progress) throws IOException {
        new IsoUnpacker(ch, progress).run(to);
    }

    private static final class Entry { String name; long sector, size; boolean dir; }

    private ByteBuffer read(long pos, int n) throws IOException {
        ByteBuffer b = ByteBuffer.allocate(n).order(ByteOrder.LITTLE_ENDIAN);
        while (b.hasRemaining()) {
            int r = ch.read(b, pos + b.position());
            if (r < 0) throw new IOException("the disc image ends early (incomplete dump?)");
        }
        b.flip();
        return b;
    }

    private void run(File to) throws IOException {
        ByteBuffer v = null;
        base = -1;
        for (long p : PARTITIONS) {
            if (p + 0x10000 + 28 > ch.size()) continue;
            ByteBuffer b = read(p + 0x10000, 28);
            if (new String(b.array(), 0, 20, "US-ASCII").equals("MICROSOFT*XBOX*MEDIA")) { base = p; v = b; break; }
        }
        if (base < 0) throw new IOException("this is not an Xbox 360 game disc image");
        long root = v.getInt(20) & 0xFFFFFFFFL, rootSize = v.getInt(24) & 0xFFFFFFFFL;
        total = measure(root, rootSize, 0);
        done = 0;
        copyDir(root, rootSize, to, 0);
    }

    private List<Entry> dir(long sector, long size) throws IOException {
        List<Entry> out = new ArrayList<>();
        if (size == 0) return out;
        ByteBuffer d = read(base + sector * SECTOR, (int) size);
        int p = 0;
        while (p + 14 <= size) {
            if ((d.get(p) & 0xFF) == 0xFF && (d.get(p + 1) & 0xFF) == 0xFF) { p = (int) ((p / SECTOR + 1) * SECTOR); continue; }
            Entry e = new Entry();
            e.sector = d.getInt(p + 4) & 0xFFFFFFFFL;
            e.size = d.getInt(p + 8) & 0xFFFFFFFFL;
            int attr = d.get(p + 12) & 0xFF, len = d.get(p + 13) & 0xFF;
            if (len == 0 || p + 14 + len > size) break;
            e.name = new String(d.array(), p + 14, len, "ISO-8859-1");
            e.dir = (attr & 0x10) != 0;
            out.add(e);
            p = (p + 14 + len + 3) & ~3;
        }
        return out;
    }

    private static boolean safe(String n) {
        return !n.isEmpty() && !n.equals(".") && !n.equals("..") && n.indexOf('/') < 0 && n.indexOf('\\') < 0 && n.indexOf(':') < 0;
    }

    private long measure(long sector, long size, int depth) throws IOException {
        if (depth > 32) return 0;
        long t = 0;
        for (Entry e : dir(sector, size)) t += e.dir ? measure(e.sector, e.size, depth + 1) : e.size;
        return t;
    }

    private void copyDir(long sector, long size, File to, int depth) throws IOException {
        if (depth > 32) throw new IOException("the disc image is damaged");
        to.mkdirs();
        for (Entry e : dir(sector, size)) {
            if (!safe(e.name)) continue;
            File f = new File(to, e.name);
            if (e.dir) { copyDir(e.sector, e.size, f, depth + 1); continue; }
            try (FileOutputStream out = new FileOutputStream(f); FileChannel oc = out.getChannel()) {
                long pos = base + e.sector * SECTOR, left = e.size;
                while (left > 0) {
                    long n = ch.transferTo(pos, Math.min(left, 8L << 20), oc);
                    if (n <= 0) throw new IOException("the disc image ends early (incomplete dump?)");
                    pos += n; left -= n; done += n;
                    if (progress != null) progress.update(done, total);
                }
            }
        }
    }

    /** PC test: java IsoUnpacker <disc.iso> <out folder> */
    public static void main(String[] args) throws IOException {
        try (java.io.RandomAccessFile f = new java.io.RandomAccessFile(args[0], "r")) {
            final long[] last = { -1 };
            unpack(f.getChannel(), new File(args[1]), (d, t) -> {
                long pct = t > 0 ? d * 100 / t : 0;
                if (pct / 10 != last[0] / 10) { last[0] = pct; System.out.println(pct + "%"); }
            });
        }
    }
}
