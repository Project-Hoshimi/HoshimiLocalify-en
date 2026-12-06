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

    /** Native callback when the in-game "Enter Link Password" sheet opens. */
    fun onLinkPasswordSheetOpened() {
        mainHandler.post {
            val activity = usableActivity() ?: return@post
            executor.execute {
                try {
                    val filesDir = activity.filesDir
                    val profileId = activeProfileId(filesDir)
                    val accounts = SavedAccountStore.list(filesDir, profileId)
                    if (accounts.isEmpty()) return@execute
                    val serverName = serverName(filesDir, profileId)
                    mainHandler.post {
                        if (!usable(activity)) return@post
                        try {
                            showPicker(activity, filesDir, profileId, serverName, accounts)
                        }
                        catch (t: Throwable) {
                            Log.e(TAG, "SavedAccountDialogs: cannot build the saved logins dialog", t)
                        }
                    }
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot load saved logins", t)
                }
            }
        }
    }

    /** Native callback after a successful login with link credentials. */
    fun onLinkPasswordMigrated(userId: String, password: String) {
        if (userId.isBlank() || password.isBlank()) return
        mainHandler.post {
            val activity = usableActivity() ?: return@post
            executor.execute {
                try {
                    val filesDir = activity.filesDir
                    val profileId = activeProfileId(filesDir)
                    if (SavedAccountStore.isSaved(filesDir, profileId, userId, password)) {
                        return@execute
                    }
                    val serverName = serverName(filesDir, profileId)
                    mainHandler.post {
                        if (!usable(activity)) return@post
                        try {
                            showSavePrompt(activity, filesDir, profileId, userId, password, serverName)
                        }
                        catch (t: Throwable) {
                            Log.e(TAG, "SavedAccountDialogs: cannot build the save-login dialog", t)
                        }
                    }
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot check the saved login", t)
                }
            }
        }
    }

    // ---- dialogs --------------------------------------------------------------------------

    private fun showPicker(
        activity: Activity,
        filesDir: File,
        profileId: String,
        serverName: String,
        accounts: List<SavedAccount>,
    ) {
        val labels = accountLabels(accounts)
        AlertDialog.Builder(activity)
            .setTitle("Saved logins ($serverName)")
            .setItems(labels) { _, which ->
                fillCredentials(activity, filesDir, accounts[which])
            }
            .setNegativeButton("Type manually") { dialog, _ -> dialog.dismiss() }
            .setNeutralButton("Delete…") { _, _ ->
                if (!usable(activity)) return@setNeutralButton
                try {
                    showDeleteList(activity, filesDir, profileId, serverName, accounts)
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot build the delete list", t)
                }
            }
            .show()
    }

    private fun fillCredentials(activity: Activity, filesDir: File, account: SavedAccount) {
        executor.execute {
            val password = try {
                SavedAccountStore.password(filesDir, account.profileId, account.userId)
            }
            catch (t: Throwable) {
                Log.e(TAG, "SavedAccountDialogs: cannot read a saved login", t)
                null
            }
            mainHandler.post {
                if (!usable(activity)) return@post
                if (password == null) {
                    Toast.makeText(
                        activity,
                        "Saved login could not be read and was removed",
                        Toast.LENGTH_LONG
                    ).show()
                    return@post
                }
                try {
                    HoshimiHookMain.fillLinkCredentials(account.userId, password)
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot fill the link credentials", t)
                }
            }
        }
    }

    private fun showDeleteList(
        activity: Activity,
        filesDir: File,
        profileId: String,
        serverName: String,
        accounts: List<SavedAccount>,
    ) {
        AlertDialog.Builder(activity)
            .setTitle("Saved logins ($serverName)")
            .setItems(accountLabels(accounts)) { _, which ->
                if (!usable(activity)) return@setItems
                try {
                    showDeleteConfirmation(activity, filesDir, accounts[which])
                }
                catch (t: Throwable) {
                    Log.e(TAG, "SavedAccountDialogs: cannot build the delete confirmation", t)
                }
            }
            .setNegativeButton("Cancel") { dialog, _ -> dialog.dismiss() }
            .show()
    }

    private fun showDeleteConfirmation(activity: Activity, filesDir: File, account: SavedAccount) {
        AlertDialog.Builder(activity)
            .setMessage("Delete the saved login for User ID ${account.userId}?")
            .setPositiveButton("Delete") { _, _ ->
                executor.execute {
                    try {
                        SavedAccountStore.remove(filesDir, account.profileId, account.userId)
                    }
                    catch (t: Throwable) {
                        Log.e(TAG, "SavedAccountDialogs: cannot delete a saved login", t)
                        return@execute
                    }
                    mainHandler.post {
                        if (!usable(activity)) return@post
                        Toast.makeText(activity, "Saved login deleted", Toast.LENGTH_SHORT).show()
                    }
                }
            }
            .setNegativeButton("Cancel") { dialog, _ -> dialog.dismiss() }
            .show()
    }

    private fun showSavePrompt(
        activity: Activity,
        filesDir: File,
        profileId: String,
        userId: String,
        password: String,
        serverName: String,
    ) {
        AlertDialog.Builder(activity)
            .setTitle("Save this login?")
            .setMessage(
                "Save User ID $userId and its link password on this device for $serverName? " +
                        "The password is encrypted with the Android Keystore. " +
                        "Next time the Enter Link Password sheet opens you can pick it instead of typing."
            )
            .setPositiveButton("Save") { _, _ ->
                executor.execute {
                    try {
                        SavedAccountStore.save(filesDir, profileId, userId, password)
                    }
                    catch (t: Throwable) {
                        Log.e(TAG, "SavedAccountDialogs: cannot save the login", t)
                        return@execute
                    }
                    mainHandler.post {
                        if (!usable(activity)) return@post
                        Toast.makeText(activity, "Login saved", Toast.LENGTH_SHORT).show()
                    }
                }
            }
            .setNegativeButton("Not now") { dialog, _ -> dialog.dismiss() }
            .show()
    }

    // ---- helpers --------------------------------------------------------------------------

    private fun usableActivity(): Activity? {
        val activity = ServerSwitchOverlay.currentActivity()
            ?.takeIf { !it.isFinishing && !it.isDestroyed }
        if (activity == null) {
            Log.w(TAG, "SavedAccountDialogs: no usable activity for the saved logins UI")
        }
        return activity
    }

    private fun usable(activity: Activity): Boolean {
        val usable = !activity.isFinishing && !activity.isDestroyed
        if (!usable) Log.w(TAG, "SavedAccountDialogs: activity is gone; skipping the saved logins UI")
        return usable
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
