import java.nio.file.*;
import java.security.*;
import java.security.cert.Certificate;
import java.util.*;

/** Build host only. Password values are read from environment, never argv. */
public final class MikanSigningTool {
    private static char[] password(String environment) {
        String value = System.getenv(environment);
        if (value == null) throw new IllegalArgumentException("Missing signing password environment variable: " + environment);
        return value.toCharArray();
    }
    public static void main(String[] args) throws Exception {
        if (args.length < 6) throw new IllegalArgumentException("Expected mode, keystore, alias, password env names and output");
        KeyStore store = KeyStore.getInstance(Path.of(args[1]).toFile(), password(args[3]));
        Certificate cert = store.getCertificate(args[2]);
        if (cert == null) throw new IllegalArgumentException("Signing alias has no certificate");
        String algorithm = cert.getPublicKey().getAlgorithm();
        if (!(algorithm.equals("RSA") || algorithm.equals("EC"))) throw new IllegalArgumentException("Use RSA or EC signing key");
        String signing = algorithm.equals("RSA") ? "SHA256withRSA" : "SHA256withECDSA";
        Path output = Path.of(args[5]); Files.createDirectories(output.toAbsolutePath().getParent());
        if (args[0].equals("identity")) {
            String fingerprint = HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(cert.getEncoded()));
            String json = "{\"signerSha256\":\"" + fingerprint + "\",\"keyAlgorithm\":\"" + algorithm +
                "\",\"signatureAlgorithm\":\"" + signing + "\",\"publicKey\":\"" +
                Base64.getEncoder().encodeToString(cert.getPublicKey().getEncoded()) + "\",\"certificate\":\"" +
                Base64.getEncoder().encodeToString(cert.getEncoded()) + "\"}\n";
            Files.writeString(output, json);
        } else if (args[0].equals("sign") && args.length == 7) {
            Signature signer = Signature.getInstance(signing);
            signer.initSign((PrivateKey)store.getKey(args[2], password(args[4])));
            signer.update(Files.readAllBytes(Path.of(args[6]))); Files.write(output, signer.sign());
        } else throw new IllegalArgumentException("Invalid signing operation");
    }
}
