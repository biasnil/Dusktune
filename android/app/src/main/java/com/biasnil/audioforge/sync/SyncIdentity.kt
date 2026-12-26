package com.biasnil.audioforge.sync

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.math.BigInteger
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.PrivateKey
import java.security.cert.X509Certificate
import java.security.spec.ECGenParameterSpec
import java.util.Calendar
import javax.security.auth.x500.X500Principal

/** This device's key and certificate (docs/sync/SYNC_PROTOCOL.md, 4.1). */
class SyncIdentity(val key: PrivateKey, val certificate: X509Certificate) {
    val fingerprint: ByteArray = SyncPairing.fingerprint(certificate.encoded)
}

/** Where [SyncIdentity] is kept. Slow: not for the main thread. */
interface SyncIdentitySource {
    /** Null when none was made yet. Throws when the store can't be read at the moment. */
    fun load(): SyncIdentity?
    fun make(): SyncIdentity
}

/** The key lives in the Android Keystore and can't be copied out of the phone, by a backup or otherwise. */
class KeystoreIdentity : SyncIdentitySource {
    override fun load(): SyncIdentity? {
        val store = KeyStore.getInstance(STORE).apply { load(null) }
        val key = store.getKey(ALIAS, null) as? PrivateKey ?: return null
        val certificate = store.getCertificate(ALIAS) as? X509Certificate ?: return null
        return SyncIdentity(key, certificate)
    }

    override fun make(): SyncIdentity {
        val start = Calendar.getInstance().apply { add(Calendar.DAY_OF_YEAR, -1) } // a clock that is a little behind over there
        val end = Calendar.getInstance().apply { add(Calendar.YEAR, 25) }
        val spec = KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_SIGN)
            .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
            // TLS hashes by itself and signs with NONEwithECDSA: without DIGEST_NONE every handshake fails.
            .setDigests(KeyProperties.DIGEST_NONE, KeyProperties.DIGEST_SHA256)
            .setCertificateSubject(X500Principal("CN=AudioForge"))
            .setCertificateSerialNumber(BigInteger.valueOf(System.currentTimeMillis()))
            .setCertificateNotBefore(start.time)
            .setCertificateNotAfter(end.time)
            .build()
        KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC, STORE).apply { initialize(spec) }.generateKeyPair()
        return load() ?: throw java.security.KeyStoreException("The new key is missing")
    }

    private companion object {
        const val STORE = "AndroidKeyStore"
        const val ALIAS = "audioforge-sync"
    }
}
