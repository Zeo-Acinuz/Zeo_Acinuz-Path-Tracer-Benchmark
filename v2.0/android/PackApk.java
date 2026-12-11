import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Clean-room APK assembler invoked directly via JDK 17 single-file source launcher.
 * Stores resources.arsc, classes.dex, and lib/arm64-v8a/libzapt_v20.so uncompressed (STORED)
 * so zipalign -P 16 aligns the native library on exact 16 KiB boundaries for Android 15/16+.
 */
public final class PackApk {
    public static void main(String[] args) throws Exception {
        if (args.length < 4) {
            System.err.println("Usage: PackApk <res_only.apk> <out_unaligned.apk> <classes.dex> <libzapt_v20.so>");
            System.exit(2);
        }
        try (ZipInputStream zin = new ZipInputStream(new FileInputStream(args[0]));
             ZipOutputStream zout = new ZipOutputStream(new FileOutputStream(args[1]))) {
            zout.setMethod(ZipOutputStream.STORED);
            ZipEntry entry;
            while ((entry = zin.getNextEntry()) != null) {
                if (entry.isDirectory()) {
                    zin.closeEntry();
                    continue;
                }
                addStored(zout, entry.getName(), zin.readAllBytes());
                zin.closeEntry();
            }
            addStored(zout, "classes.dex", Files.readAllBytes(Paths.get(args[2])));
            addStored(zout, "lib/arm64-v8a/libzapt_v20.so", Files.readAllBytes(Paths.get(args[3])));
        }
    }

    private static void addStored(ZipOutputStream zout, String name, byte[] data) throws Exception {
        ZipEntry ze = new ZipEntry(name);
        ze.setMethod(ZipEntry.STORED);
        ze.setSize(data.length);
        ze.setCompressedSize(data.length);
        CRC32 crc = new CRC32();
        crc.update(data);
        ze.setCrc(crc.getValue());
        zout.putNextEntry(ze);
        zout.write(data);
        zout.closeEntry();
    }
}
