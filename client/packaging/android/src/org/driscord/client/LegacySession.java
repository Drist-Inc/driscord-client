package org.driscord.client;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.util.Arrays;
import javax.crypto.Cipher;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.SecretKeySpec;

// Read-only migration of v1 accounts. The worker removes each alias after verifying v2.
public final class LegacySession {
    private static KeyStore store() throws GeneralSecurityException, IOException {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        return store;
    }

    public static byte[] read(String key, byte[] record) {
        try {
            ByteBuffer input = ByteBuffer.wrap(record);
            if (input.remaining() < 8 || input.getInt() != 0x514b4341) // QKCA
                return null;
            int size = input.getInt();
            if (size <= 0 || size > input.remaining() - 12 - 16)
                return null;
            Cipher unwrap = Cipher.getInstance("RSA/ECB/PKCS1Padding");
            unwrap.init(Cipher.DECRYPT_MODE, store().getKey("Driscord/" + key, null));
            byte[] secret = unwrap.doFinal(record, input.position(), size);
            try {
                Cipher payload = Cipher.getInstance("AES/GCM/NoPadding");
                int iv = input.position() + size;
                payload.init(Cipher.DECRYPT_MODE, new SecretKeySpec(secret, "AES"),
                        new GCMParameterSpec(128, record, iv, 12));
                return payload.doFinal(record, iv + 12, record.length - iv - 12);
            } finally {
                Arrays.fill(secret, (byte) 0);
            }
        } catch (GeneralSecurityException | IOException e) {
            return null;
        }
    }

    public static boolean remove(String key) {
        try {
            store().deleteEntry("Driscord/" + key);
            return true;
        } catch (GeneralSecurityException | IOException e) {
            return false;
        }
    }
}
