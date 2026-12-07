package io.github.tokanada.hoshimi.localify

import android.app.Activity
import android.app.AlertDialog
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.widget.Toast
import io.github.tokanada.hoshimi.localify.SavedAccountStore.SavedAccount
import java.io.File
import java.util.concurrent.Executors

/**
 * UI for the saved-logins feature. Native reports the link-password sheet from a background
 * thread, so every entry point hops to the main looper first. All store and file work runs on the
 * single-thread executor; dialogs are always built and shown on the main thread.
 */
object SavedAccountDialogs {
    private val mainHandler = Handler(Looper.getMainLooper())
    private val executor = Executors.newSingleThreadExecutor { runnable ->
        Thread(runnable, "hoshimi-saved-accounts").apply { isDaemon = true }
    }

    /** Main-thread only: the picker currently on screen, so duplicate native calls are ignored. */
    private var pickerDialog: AlertDialog? = null

    /**
     * Main-thread only: the activity that owns the picker. AlertDialog wraps its context in a
     * ContextThemeWrapper, so the owner must be tracked separately from dialog.context.
     */
    private var pickerOwner: Activity? = null

    /** Native callback when the in-game "Enter Link Password" sheet opens. */
    fun onLinkPasswordSheetOpened() {
        mainHandler.post {
            if (pickerShowing()) return@post
            val filesDir = usableActivity()?.filesDir ?: return@post
            executor.execute {
                try {
                    val profileId = activeProfileId(filesDir)
                    val accounts = SavedAccountStore.list(filesDir, profileId)
                    Log.i(TAG, "SavedAccountDialogs: link sheet opened, ${accounts.size} saved login(s) for this server")
                    if (accounts.isEmpty()) return@execute
                    val serverName = serverName(filesDir, profileId)
                    mainHandler.post {
                        showPicker(filesDir, profileId, serverName, accounts)
                    }
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot load saved logins (${t.javaClass.simpleName})")
                }
            }
        }
    }

    /** Native callback after a successful login with link credentials. */
    fun onLinkPasswordMigrated(userId: String, password: String) {
        Log.i(TAG, "SavedAccountDialogs: login credentials received from native")
        if (userId.isBlank() || password.isBlank()) return
        mainHandler.post {
            val filesDir = usableActivity()?.filesDir ?: return@post
            executor.execute {
                try {
                    val profileId = activeProfileId(filesDir)
                    if (SavedAccountStore.isSaved(filesDir, profileId, userId, password)) {
                        return@execute
                    }
                    val serverName = serverName(filesDir, profileId)
                    mainHandler.post {
                        showSavePrompt(filesDir, profileId, userId, password, serverName)
                    }
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot check the saved login (${t.javaClass.simpleName})")
                }
            }
        }
    }

    // ---- dialogs --------------------------------------------------------------------------

    private fun showPicker(
        filesDir: File,
        profileId: String,
        serverName: String,
        accounts: List<SavedAccount>,
    ) {
        if (pickerShowing()) return
        val activity = usableActivity() ?: return
        try {
            val dialog = AlertDialog.Builder(activity)
                .setTitle("Saved logins ($serverName)")
                .setItems(accountLabels(accounts)) { _, which ->
                    fillCredentials(filesDir, accounts[which])
                }
                .setNegativeButton("Type manually") { dialog, _ -> dialog.dismiss() }
                .setNeutralButton("Delete…") { dialog, _ ->
                    dialog.dismiss()
                    showDeleteList(filesDir, profileId, serverName, accounts)
                }
                .create()
            dialog.setOnDismissListener {
                if (pickerDialog === dialog) {
                    pickerDialog = null
                    pickerOwner = null
                }
            }
            pickerDialog = dialog
            pickerOwner = activity
            dialog.show()
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountDialogs: cannot build the saved logins dialog (${t.javaClass.simpleName})")
        }
    }

    private fun fillCredentials(filesDir: File, account: SavedAccount) {
        executor.execute {
            val result = try {
                SavedAccountStore.password(filesDir, account.profileId, account.userId)
            }
            catch (t: Throwable) {
                Log.e(TAG, "SavedAccountDialogs: cannot read a saved login (${t.javaClass.simpleName})")
                null
            }
            mainHandler.post {
                val activity = usableActivity() ?: return@post
                when (result) {
                    is SavedAccountStore.PasswordResult.Found ->
                        try {
                            HoshimiHookMain.fillLinkCredentials(account.userId, result.password)
                        }
                        catch (t: Throwable) {
                            Log.e(TAG, "SavedAccountDialogs: cannot fill the link credentials (${t.javaClass.simpleName})")
                        }
                    SavedAccountStore.PasswordResult.Missing ->
                        Toast.makeText(activity, "Saved login not found", Toast.LENGTH_LONG).show()
                    SavedAccountStore.PasswordResult.Removed ->
                        Toast.makeText(activity, "Saved login could not be read and was removed", Toast.LENGTH_LONG).show()
                    SavedAccountStore.PasswordResult.Unreadable,
                    null ->
                        Toast.makeText(activity, "Saved login could not be read", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    private fun showDeleteList(
        filesDir: File,
        profileId: String,
        serverName: String,
        accounts: List<SavedAccount>,
    ) {
        val activity = usableActivity() ?: return
        try {
            AlertDialog.Builder(activity)
                .setTitle("Saved logins ($serverName)")
                .setItems(accountLabels(accounts)) { dialog, which ->
                    // Close the stale list before the confirmation opens; nothing reopens it later.
                    dialog.dismiss()
                    showDeleteConfirmation(filesDir, accounts[which])
                }
                .setNegativeButton("Cancel") { dialog, _ -> dialog.dismiss() }
                .show()
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountDialogs: cannot build the delete list (${t.javaClass.simpleName})")
        }
    }

    private fun showDeleteConfirmation(filesDir: File, account: SavedAccount) {
        val activity = usableActivity() ?: return
        try {
            AlertDialog.Builder(activity)
                .setMessage("Delete the saved login for User ID ${account.userId}?")
                .setPositiveButton("Delete") { _, _ ->
                    executor.execute {
                        val removed = try {
                            SavedAccountStore.remove(filesDir, account.profileId, account.userId)
                        }
                        catch (t: Throwable) {
                            Log.e(TAG, "SavedAccountDialogs: cannot delete a saved login (${t.javaClass.simpleName})")
                            false
                        }
                        mainHandler.post {
                            val activity = usableActivity() ?: return@post
                            val message = if (removed) "Saved login deleted" else "Could not delete the saved login"
                            Toast.makeText(activity, message, Toast.LENGTH_SHORT).show()
                        }
                    }
                }
                .setNegativeButton("Cancel") { dialog, _ -> dialog.dismiss() }
                .show()
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountDialogs: cannot build the delete confirmation (${t.javaClass.simpleName})")
        }
    }

    private fun showSavePrompt(
        filesDir: File,
        profileId: String,
        userId: String,
        password: String,
        serverName: String,
    ) {
        val activity = usableActivity() ?: return
        try {
            AlertDialog.Builder(activity)
                .setTitle("Save this login?")
                .setMessage(
                    "Save User ID $userId and its link password on this device for $serverName? " +
                            "The password is encrypted with the Android Keystore. " +
                            "Next time the Enter Link Password sheet opens you can pick it instead of typing."
                )
                .setPositiveButton("Save") { _, _ ->
                    executor.execute {
                        val saved = try {
                            SavedAccountStore.save(filesDir, profileId, userId, password)
                        }
                        catch (t: Throwable) {
                            Log.e(TAG, "SavedAccountDialogs: cannot save the login (${t.javaClass.simpleName})")
                            false
                        }
                        mainHandler.post {
                            val activity = usableActivity() ?: return@post
                            val message = if (saved) "Login saved" else "Could not save the login"
                            Toast.makeText(activity, message, Toast.LENGTH_SHORT).show()
                        }
                    }
                }
                .setNegativeButton("Not now") { dialog, _ -> dialog.dismiss() }
                .show()
        }
        catch (t: Throwable) {
            Log.e(TAG, "SavedAccountDialogs: cannot build the save-login dialog (${t.javaClass.simpleName})")
        }
    }

    // ---- helpers --------------------------------------------------------------------------

    /** Called only on the main thread. */
    private fun pickerShowing(): Boolean {
        val dialog = pickerDialog ?: return false
        // Validate the owning activity before the dedupe check so a picker tied to a dead
        // activity never suppresses a fresh request. dialog.context is a ContextThemeWrapper,
        // so the owner is tracked explicitly when the picker is built.
        val owner = pickerOwner
        val ownerGone = owner == null || owner.isFinishing || owner.isDestroyed
        if (ownerGone || owner !== usableActivity()) {
            runCatching { dialog.dismiss() }
            pickerDialog = null
            pickerOwner = null
            return false
        }
        val showing = dialog.isShowing
        if (showing) {
            Log.d(TAG, "SavedAccountDialogs: saved logins picker is already showing; ignoring the request")
        }
        return showing
    }

    private fun usableActivity(): Activity? {
        val activity = ServerSwitchOverlay.currentActivity()
            ?.takeIf { !it.isFinishing && !it.isDestroyed }
        if (activity == null) {
            Log.w(TAG, "SavedAccountDialogs: no usable activity for the saved logins UI")
        }
        return activity
    }

    private fun activeProfileId(filesDir: File): String =
        ServerProfileStore.readActiveId(filesDir) ?: ServerProfile.OFFICIAL_ID

    /** Runs on the executor; falls back to the id when the profile has no label. */
    private fun serverName(filesDir: File, profileId: String): String {
        val profile = ServerProfileStore.loadProfiles(filesDir).firstOrNull { it.id == profileId }
        return profile?.label?.takeIf { it.isNotBlank() } ?: profileId
    }

    private fun accountLabels(accounts: List<SavedAccount>): Array<CharSequence> =
        accounts.map { "User ID ${it.userId}" as CharSequence }.toTypedArray()
}
