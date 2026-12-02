package com.mikanengine;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.security.*;
import java.security.spec.X509EncodedKeySpec;
import java.util.*;
import java.util.zip.*;

/** Platform-independent verifier shared with the host-side tamper tests. */
public final class IntegrityCore {
    public static final String MANIFEST = "assets/mikan-integrity.manifest";
    public static final String SIGNATURE = "assets/mikan-integrity.sig";
    private static final int MAX_MANIFEST = 16 * 1024 * 1024;

    private IntegrityCore() {}

    public static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) text.append(String.format(Locale.ROOT, "%02x", b & 255));
        return text.toString();
    }

    public static void verifyCertificate(byte[] certificate, String expected) throws Exception {
        String actual = hex(MessageDigest.getInstance("SHA-256").digest(certificate));
        if (!actual.equals(expected)) throw new SecurityException("SIGNER_MISMATCH");
    }

    public static boolean excluded(String name) {
        if (name.equals(MANIFEST) || name.equals(SIGNATURE)) return true;
        return name.matches("META-INF/(MANIFEST\\.MF|[^/]+\\.(SF|RSA|DSA|EC))");
    }

    private static boolean safePath(String path) {
        if (path.isEmpty() || path.startsWith("/") || path.indexOf('\\') >= 0 ||
                path.indexOf('\0') >= 0 || path.indexOf('\r') >= 0) return false;
        for (String part : path.split("/", -1))
            if (part.isEmpty() || part.equals(".") || part.equals("..")) return false;
        return true;
    }

    private static byte[] read(ZipFile zip, String name, int limit) throws IOException {
        ZipEntry entry = zip.getEntry(name);
        if (entry == null || entry.isDirectory()) throw new SecurityException("MISSING_INTEGRITY_DATA");
        try (InputStream input = zip.getInputStream(entry);
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            byte[] buffer = new byte[8192]; int count;
            while ((count = input.read(buffer)) != -1) {
                if (output.size() > limit - count) throw new SecurityException("INTEGRITY_DATA_TOO_LARGE");
                output.write(buffer, 0, count);
            }
            return output.toByteArray();
        }
    }

    private static void verifyStream(InputStream input, long expectedSize, String expectedHash)
            throws Exception {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        byte[] buffer = new byte[65536]; long size = 0; int count;
        while ((count = input.read(buffer)) != -1) {
            size += count;
            if (size > expectedSize) throw new SecurityException("FILE_SIZE_MISMATCH");
            digest.update(buffer, 0, count);
        }
        if (size != expectedSize || !hex(digest.digest()).equals(expectedHash))
            throw new SecurityException("FILE_HASH_MISMATCH");
    }

    public static void verifyApk(File apk, File nativeDirectory, String packageName,
            String version, String abi, String signer, byte[] publicKey,
            String keyAlgorithm, String signatureAlgorithm) throws Exception {
        try (ZipFile zip = new ZipFile(apk)) {
            byte[] payload = read(zip, MANIFEST, MAX_MANIFEST);
            byte[] signature = read(zip, SIGNATURE, 8192);
            KeyFactory factory = KeyFactory.getInstance(keyAlgorithm);
            Signature verifier = Signature.getInstance(signatureAlgorithm);
            verifier.initVerify(factory.generatePublic(new X509EncodedKeySpec(publicKey)));
            verifier.update(payload);
            if (!verifier.verify(signature)) throw new SecurityException("MANIFEST_SIGNATURE_MISMATCH");
            String[] lines = new String(payload, StandardCharsets.UTF_8).split("\n", -1);
            if (lines.length < 6 || !lines[0].equals("MIKAN-INTEGRITY-1") ||
                    !lines[1].equals("package\t" + packageName) ||
                    !lines[2].equals("version\t" + version) ||
                    !lines[3].equals("signer\t" + signer) || !lines[lines.length-1].isEmpty())
                throw new SecurityException("MANIFEST_IDENTITY_MISMATCH");
            Map<String, String[]> entries = new HashMap<>();
            for (int i = 4; i < lines.length-1; ++i) {
                String[] parts = lines[i].split("\t", -1);
                if (parts.length != 3 || !parts[0].matches("[0-9a-f]{64}") ||
                        !parts[1].matches("0|[1-9][0-9]*") || !safePath(parts[2]) ||
                        excluded(parts[2]) || entries.put(parts[2], parts) != null)
                    throw new SecurityException("INVALID_INTEGRITY_MANIFEST");
                if (Long.parseLong(parts[1]) < 0) throw new SecurityException("INVALID_FILE_SIZE");
            }
            if (!entries.containsKey("AndroidManifest.xml") || !entries.containsKey("classes.dex") ||
                    !entries.containsKey("lib/" + abi + "/libmikanengine.so"))
                throw new SecurityException("MISSING_REQUIRED_FILE");
            Set<String> seen = new HashSet<>(), nativeNames = new HashSet<>();
            Enumeration<? extends ZipEntry> iterator = zip.entries();
            while (iterator.hasMoreElements()) {
                ZipEntry entry = iterator.nextElement(); String name = entry.getName();
                if (!seen.add(name)) throw new SecurityException("DUPLICATE_ZIP_ENTRY");
                if (entry.isDirectory() || excluded(name)) continue;
                String[] expected = entries.remove(name);
                if (expected == null) throw new SecurityException("UNLISTED_APK_FILE");
                long size = Long.parseLong(expected[1]);
                try (InputStream input = zip.getInputStream(entry)) {
                    verifyStream(input, size, expected[0]);
                }
                String prefix = "lib/" + abi + "/";
                if (name.startsWith(prefix) && name.endsWith(".so")) {
                    String basename = name.substring(prefix.length());
                    if (!basename.matches("lib[A-Za-z0-9_.+-]+\\.so"))
                        throw new SecurityException("INVALID_NATIVE_LIBRARY");
                    File library = new File(nativeDirectory, basename);
                    if (!library.getCanonicalFile().getParentFile().equals(nativeDirectory.getCanonicalFile()))
                        throw new SecurityException("NATIVE_LIBRARY_PATH_MISMATCH");
                    try (InputStream input = new FileInputStream(library)) {
                        verifyStream(input, size, expected[0]);
                    }
                    nativeNames.add(basename);
                }
            }
            if (!entries.isEmpty()) throw new SecurityException("MISSING_APK_FILE");
            File[] actualLibraries = nativeDirectory.listFiles();
            if (actualLibraries == null) throw new SecurityException("MISSING_NATIVE_DIRECTORY");
            for (File file : actualLibraries)
                if (file.getName().endsWith(".so") && !nativeNames.contains(file.getName()))
                    throw new SecurityException("UNLISTED_NATIVE_LIBRARY");
        }
    }
}
