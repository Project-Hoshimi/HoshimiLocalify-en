package io.github.tokanada.hoshimi.localify

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import android.util.Log
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * Saved link passwords, scoped to the active server profile.
 *
 * Only the password is encrypted; the key never leaves the Android Keystore. The store lives in
 * the game's own sandbox (`files/hoshimi-profiles/saved_accounts.json`) so it survives a module
 * update and works in LSPatch integrated mode, where the companion app is not installed.
 */
object SavedAccountStore {
    /** A saved account as shown in the UI. The password is deliberately not exposed here. */
    data class SavedAccount(val profileId: String, val userId: String, val savedAt: Long)

    /**
     * Outcome of reading a saved password. The decrypted secret is held by [Found] but deliberately
     * kept out of logs and [toString]; the three failure cases let the UI tell a missing entry, a
     * corrupt entry that was removed, and a corrupt entry whose removal write failed apart.
     */
    sealed class PasswordResult {
        /** Decrypted password; the secret is never rendered by [toString]. */
        class Found(val password: String) : PasswordResult() {
            override fun toString(): String = "PasswordResult.Found"
        }

        /** No saved entry exists for this profile/user. */
        object Missing : PasswordResult()

        /** The entry was unreadable and was removed from the store. */
        object Removed : PasswordResult()

        /** The entry was unreadable and the removal write failed. */
        object Unreadable : PasswordResult()
    }

    private data class Entry(
        val profileId: String,
        val userId: String,
        val iv: ByteArray,
        val ciphertext: ByteArray,
        val savedAt: Long,
    )

    private const val FILE_NAME = "saved_accounts.json"
    private const val TEMP_SUFFIX = ".tmp"
    private const val VERSION = 1
    private const val KEY_ALIAS = "hoshimi_saved_accounts_v1"
    private const val ANDROID_KEYSTORE = "AndroidKeyStore"
    private const val TAG_LENGTH_BITS = 128

    /** Synchronises all file and keystore access; callers may run on any thread. */
    private val lock = Any()

    // ---- public API -----------------------------------------------------------------------

    /** Saved accounts for [profileId], newest first. */
    fun list(filesDir: File, profileId: String): List<SavedAccount> {
        synchronized(lock) {
            return readEntriesLocked(filesDir)
                .filter { it.profileId == profileId }
                .sortedByDescending { it.savedAt }
                .map { SavedAccount(it.profileId, it.userId, it.savedAt) }
        }
    }

    /** Adds or refreshes one login; the password is encrypted with a fresh IV each time. */
    fun save(filesDir: File, profileId: String, userId: String, password: String): Boolean {
        synchronized(lock) {
            val encrypted = try {
                encrypt(password)
            }
            catch (t: Throwable) {
                Log.e(TAG, "SavedAccountStore: cannot encrypt a login password (${t.javaClass.simpleName})")
                return false
            }
            val entries = readEntriesLocked(filesDir)
            val index = entries.indexOfFirst {
                it.profileId == profileId && it.userId == userId
            }
            val updated = Entry(profileId, userId, encrypted.first, encrypted.second, System.currentTimeMillis())
            if (index >= 0) entries[index] = updated else entries.add(updated)
            return writeEntriesLocked(filesDir, entries)
        }
    }

    /** True only when an entry exists and its decrypted password matches. */
    fun isSaved(filesDir: File, profileId: String, userId: String, password: String): Boolean {
        synchronized(lock) {
            val entry = findEntryLocked(filesDir, profileId, userId) ?: return false
            return try {
                decrypt(entry.iv, entry.ciphertext) == password
            }
            catch (t: Throwable) {
                Log.w(TAG, "SavedAccountStore: cannot decrypt a saved login for comparison (${t.javaClass.simpleName})")
                false
            }
        }
    }

    /**
     * Decrypts the saved password. A corrupt entry is removed; the result distinguishes a missing
     * entry, a corrupt entry that was removed, and a corrupt entry whose removal write failed.
     */
    fun password(filesDir: File, profileId: String, userId: String): PasswordResult {
        synchronized(lock) {
            val entries = readEntriesLocked(filesDir)
            val entry = entries.firstOrNull {
                it.profileId == profileId && it.userId == userId
            } ?: return PasswordResult.Missing
            val decrypted = try {
                decrypt(entry.iv, entry.ciphertext)
            }
            catch (t: Throwable) {
                Log.w(TAG, "SavedAccountStore: dropping an unreadable saved login (${t.javaClass.simpleName})")
                entries.remove(entry)
                val written = writeEntriesLocked(filesDir, entries)
                return if (written) PasswordResult.Removed else PasswordResult.Unreadable
            }
            return PasswordResult.Found(decrypted)
        }
    }

    /** Removes one login, if present. True only when the change was written successfully. */
    fun remove(filesDir: File, profileId: String, userId: String): Boolean {
        synchronized(lock) {
            val entries = readEntriesLocked(filesDir)
            val removed = entries.removeAll {
                it.profileId == profileId && it.userId == userId
            }
            return removed && writeEntriesLocked(filesDir, entries)
        }
    }

    // ---- crypto ---------------------------------------------------------------------------

    private fun secretKey(): SecretKey {
        val keyStore = KeyStore.getInstance(ANDROID_KEYSTORE)
        keyStore.load(null)
        val existing = keyStore.getEntry(KEY_ALIAS, null) as? KeyStore.SecretKeyEntry
        if (existing != null) return existing.secretKey
        val spec = KeyGenParameterSpec.Builder(
            KEY_ALIAS,
            KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT
        )
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
            .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
            .setKeySize(256)
            .setUserAuthenticationRequired(false)
            .build()
        val generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, ANDROID_KEYSTORE)
        generator.init(spec)
        return generator.generateKey()
    }

    /** Returns (iv, ciphertext), with a fresh IV from the cipher on every call. */
    private fun encrypt(password: String): Pair<ByteArray, ByteArray> {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, secretKey())
        val iv = cipher.iv
        val ciphertext = cipher.doFinal(password.toByteArray(Charsets.UTF_8))
        return iv to ciphertext
    }

    private fun decrypt(iv: ByteArray, ciphertext: ByteArray): String {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.DECRYPT_MODE, secretKey(), GCMParameterSpec(TAG_LENGTH_BITS, iv))
        return String(cipher.doFinal(ciphertext), Charsets.UTF_8)
    }

    // ---- persistence ----------------------------------------------------------------------

    private fun file(filesDir: File): File = File(ServerProfileStore.profilesDir(filesDir), FILE_NAME)

    private fun findEntryLocked(filesDir: File, profileId: String, userId: String): Entry? =
        readEntriesLocked(filesDir).firstOrNull {
            it.profileId == profileId && it.userId == userId
        }

    /** A missing, corrupt or unreadable file is treated as empty. */
    private fun readEntriesLocked(filesDir: File): MutableList<Entry> {
        val target = file(filesDir)
        if (!target.isFile) return ArrayList()
        val root = try {
            JSONObject(target.readText())
        }
        catch (t: Throwable) {
            Log.w(TAG, "SavedAccountStore: cannot read saved_accounts.json; treating it as empty (${t.javaClass.simpleName})")
            return ArrayList()
        }
        if (root.optInt("version", -1) != VERSION) {
            Log.w(TAG, "SavedAccountStore: unsupported saved_accounts.json version; treating it as empty")
            return ArrayList()
        }
        val array = root.optJSONArray("entries") ?: return ArrayList()
        val entries = ArrayList<Entry>(array.length())
        for (i in 0 until array.length()) {
            val item = array.optJSONObject(i) ?: continue
            val entry = try {
                Entry(
                    profileId = item.getString("profileId"),
                    userId = item.getString("userId"),
                    iv = Base64.decode(item.getString("iv"), Base64.NO_WRAP),
                    ciphertext = Base64.decode(item.getString("ciphertext"), Base64.NO_WRAP),
                    savedAt = item.getLong("savedAt"),
                )
            }
            catch (t: Throwable) {
                Log.w(TAG, "SavedAccountStore: skipping a malformed saved_accounts.json entry (${t.javaClass.simpleName})")
                null
            }
            if (entry != null && entry.profileId.isNotEmpty() && entry.userId.isNotEmpty()) {
                entries.add(entry)
            }
        }
        return entries
    }

    /** True only when the new file is in place. */
    private fun writeEntriesLocked(filesDir: File, entries: List<Entry>): Boolean {
        val array = JSONArray()
        for (entry in entries) {
            array.put(
                JSONObject()
                    .put("profileId", entry.profileId)
                    .put("userId", entry.userId)
                    .put("iv", Base64.encodeToString(entry.iv, Base64.NO_WRAP))
                    .put("ciphertext", Base64.encodeToString(entry.ciphertext, Base64.NO_WRAP))
                    .put("savedAt", entry.savedAt)
            )
        }
        val text = JSONObject()
            .put("version", VERSION)
            .put("entries", array)
            .toString()
        return try {
            writeAtomically(file(filesDir), text)
            true
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountStore: cannot write saved_accounts.json (${t.javaClass.simpleName})")
            false
        }
    }

    /** Same temp-file + rename approach as ServerProfileStore's private writeAtomically. */
    private fun writeAtomically(target: File, text: String) {
        target.parentFile?.mkdirs()
        val temp = File(target.parentFile, target.name + TEMP_SUFFIX)
        try {
            FileOutputStream(temp).use { out ->
                out.write(text.toByteArray(Charsets.UTF_8))
                out.flush()
                out.fd.sync()
            }
            if (!temp.renameTo(target)) {
                // renameTo does not replace on every filesystem; fall back to delete + rename.
                if (target.exists() && !target.delete()) {
                    throw IOException("cannot replace saved_accounts.json")
                }
                if (!temp.renameTo(target)) {
                    throw IOException("cannot rename saved_accounts.json into place")
                }
            }
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountStore: cannot write saved_accounts.json atomically (${t.javaClass.simpleName})")
            try {
                temp.delete()
            }
            catch (ignored: Throwable) {
            }
            throw t
        }
    }
}
