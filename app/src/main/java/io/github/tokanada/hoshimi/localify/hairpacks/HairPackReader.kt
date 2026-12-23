package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.mainUtils.json
import kotlinx.serialization.Serializable
import kotlinx.serialization.SerializationException
import java.io.DataInputStream
import java.io.EOFException
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.ByteBuffer
import java.security.MessageDigest
import java.util.zip.ZipException
import java.util.zip.ZipInputStream


/** A validated pack in a temporary folder, not installed yet. */
class StagedHairPack(val folder: File, val pack: InstalledHairPack)

/**
 * Unpacks and validates a hair pack zip. All limits are enforced on the bytes actually read; sizes
 * in the zip headers are ignored. Files are stored under names built from the model IDs, so names
 * from the zip never reach the file system.
 *
 * @param decodeIcon must fully decode the PNG file and return false when it cannot.
 */
class HairPackReader(
    private val catalog: HairCatalog,
    private val decodeIcon: (File) -> Boolean
) {
    private class Unpacked(val file: File, val sha256: String, val size: Long)

    @Serializable
    private data class ManifestVersion(val formatVersion: Int)

    /** Fills [folder], which must be empty. The caller deletes it when this throws. */
    fun read(input: InputStream, folder: File): StagedHairPack {
        val files = try {
            unpack(input, folder)
        }
        catch (_: ZipException) {
            throw HairPackException(HairPackError.DAMAGED_ZIP)
        }
        catch (_: EOFException) {
            throw HairPackException(HairPackError.DAMAGED_ZIP)
        }
        catch (_: IllegalArgumentException) {  // entry name is not valid UTF-8
            throw HairPackException(HairPackError.DAMAGED_ZIP)
        }

        val manifestFile = files.remove(MANIFEST_NAME)
            ?: throw HairPackException(HairPackError.MANIFEST_MISSING)
        val manifest = parseManifest(manifestFile.file.readText())
        manifestFile.file.delete()
        validateManifest(manifest)

        val seenFiles = HashSet<String>()
        val seenModels = HashSet<String>()
        val models = manifest.models.map { model ->
            for (name in listOfNotNull(model.file, model.icon)) {
                if (!seenFiles.add(name)) throw HairPackException(HairPackError.DUPLICATE_FILE, name)
            }

            val modelFile = files.remove(model.file)
                ?: throw HairPackException(HairPackError.FILE_MISSING, model.file)
            if (!startsWith(modelFile.file, MODEL_MAGIC)) {
                throw HairPackException(HairPackError.NOT_A_MODEL, model.file)
            }
            // Unity cannot open the same bundle twice.
            if (!seenModels.add(modelFile.sha256)) {
                throw HairPackException(HairPackError.SAME_MODEL_TWICE, model.file)
            }

            val iconFile = model.icon?.let { icon ->
                val file = files.remove(icon) ?: throw HairPackException(HairPackError.FILE_MISSING, icon)
                if (file.size > MAX_ICON_BYTES) throw HairPackException(HairPackError.FILE_TOO_LARGE, icon)
                if (!isSmallPng(file.file) || !decodeIcon(file.file)) {
                    throw HairPackException(HairPackError.BAD_ICON, icon)
                }
                file
            }

            InstalledHairModel(
                id = model.id,
                name = model.name.trim(),
                role = model.role,
                file = store(modelFile, folder, "${model.id}.unity3d"),
                icon = iconFile?.let { store(it, folder, "${model.id}.png") }
            )
        }
        files.keys.firstOrNull()?.let { throw HairPackException(HairPackError.UNLISTED_FILE, it) }

        return StagedHairPack(
            folder,
            InstalledHairPack(
                id = manifest.id,
                name = manifest.name.trim(),
                author = manifest.author?.trim()?.ifEmpty { null },
                character = manifest.character,
                dir = folder.name,
                models = models
            )
        )
    }

    private fun unpack(input: InputStream, folder: File): MutableMap<String, Unpacked> {
        val files = LinkedHashMap<String, Unpacked>()
        val zip = ZipInputStream(input)
        var entryCount = 0
        var totalBytes = 0L

        while (true) {
            val entry = zip.nextEntry ?: break
            if (++entryCount > MAX_ENTRIES) throw HairPackException(HairPackError.TOO_MANY_ENTRIES)
            val name = entry.name
            if (!isSafePath(name.removeSuffix("/"))) throw HairPackException(HairPackError.UNSAFE_PATH, name)
            if (name in files) throw HairPackException(HairPackError.DUPLICATE_FILE, name)

            val maxBytes = when {
                entry.isDirectory -> 0L
                name == MANIFEST_NAME -> MAX_MANIFEST_BYTES
                else -> MAX_MODEL_BYTES
            }
            val target = File(folder, "entry-$entryCount")
            val digest = MessageDigest.getInstance("SHA-256")
            var size = 0L
            target.outputStream().use { output ->
                val buffer = ByteArray(64 * 1024)
                while (true) {
                    val count = zip.read(buffer)
                    if (count < 0) break
                    size += count
                    totalBytes += count
                    if (size > maxBytes) throw HairPackException(HairPackError.FILE_TOO_LARGE, name)
                    if (totalBytes > MAX_TOTAL_BYTES) throw HairPackException(HairPackError.PACK_TOO_LARGE)
                    digest.update(buffer, 0, count)
                    output.write(buffer, 0, count)
                }
            }
            if (entry.isDirectory) target.delete()
            else files[name] = Unpacked(target, digest.digest().toHex(), size)
        }

        if (entryCount == 0) throw HairPackException(HairPackError.NOT_A_ZIP)
        return files
    }

    private fun parseManifest(text: String): HairPackManifest {
        try {
            val content = text.removePrefix("﻿")
            // Checked on its own first: a newer format may not decode at all.
            if (json.decodeFromString<ManifestVersion>(content).formatVersion != 1) {
                throw HairPackException(HairPackError.UNSUPPORTED_VERSION)
            }
            return json.decodeFromString<HairPackManifest>(content)
        }
        catch (_: SerializationException) {
            throw HairPackException(HairPackError.MANIFEST_INVALID)
        }
    }

    private fun validateManifest(manifest: HairPackManifest) {
        val modelIds = HashSet<String>()
        if (!ID_REGEX.matches(manifest.id)) throw HairPackException(HairPackError.BAD_ID, manifest.id)
        for (model in manifest.models) {
            if (!ID_REGEX.matches(model.id)) throw HairPackException(HairPackError.BAD_ID, model.id)
            if (!modelIds.add(model.id)) throw HairPackException(HairPackError.DUPLICATE_ID, model.id)
        }
        if (manifest.name.isBlank() || manifest.models.any { it.name.isBlank() }) {
            throw HairPackException(HairPackError.EMPTY_NAME)
        }
        if (!CHARACTER_REGEX.matches(manifest.character)) {
            throw HairPackException(HairPackError.BAD_CHARACTER, manifest.character)
        }
        if (!catalog.hasCharacter(manifest.character)) {
            throw HairPackException(HairPackError.UNKNOWN_CHARACTER, manifest.character)
        }
        if (manifest.models.count { it.role == HairModelRole.MAIN } != 1) {
            throw HairPackException(HairPackError.MAIN_MODEL_COUNT)
        }
    }

    private fun store(unpacked: Unpacked, folder: File, name: String): HairPackFile {
        if (!unpacked.file.renameTo(File(folder, name))) {
            throw IOException("Cannot store $name")
        }
        return HairPackFile(name, unpacked.sha256, unpacked.size)
    }

    companion object {
        const val MANIFEST_NAME = "pack.json"
        const val MAX_ENTRIES = 64
        const val MAX_MANIFEST_BYTES = 1024L * 1024
        const val MAX_MODEL_BYTES = 32L * 1024 * 1024
        const val MAX_ICON_BYTES = 2L * 1024 * 1024
        const val MAX_ICON_PIXELS = 1024
        const val MAX_TOTAL_BYTES = 200L * 1024 * 1024

        private val ID_REGEX = Regex("[a-z0-9-]{1,64}")
        private val CHARACTER_REGEX = Regex("[a-z]{2,8}")
        private val MODEL_MAGIC = "UnityFS".toByteArray()
        private val PNG_HEADER = byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
            0, 0, 0, 13, 0x49, 0x48, 0x44, 0x52)  // signature, then the IHDR chunk header

        /** Relative path with plain segments only: no "..", no absolute path, no backslash or drive. */
        internal fun isSafePath(path: String): Boolean =
            path.isNotEmpty() &&
                path.none { it == '\\' || it == ':' || it.isISOControl() } &&
                path.split('/').none { it.isEmpty() || it == "." || it == ".." }

        private fun startsWith(file: File, prefix: ByteArray): Boolean =
            readStart(file, prefix.size)?.contentEquals(prefix) == true

        /** Checks the signature and the size before anything decodes the pixels. */
        private fun isSmallPng(file: File): Boolean {
            val start = readStart(file, PNG_HEADER.size + 8) ?: return false
            if (!start.copyOf(PNG_HEADER.size).contentEquals(PNG_HEADER)) return false
            val size = ByteBuffer.wrap(start, PNG_HEADER.size, 8)
            return size.int in 1..MAX_ICON_PIXELS && size.int in 1..MAX_ICON_PIXELS
        }

        private fun readStart(file: File, count: Int): ByteArray? {
            if (file.length() < count) return null
            val bytes = ByteArray(count)
            DataInputStream(file.inputStream()).use { it.readFully(bytes) }
            return bytes
        }
    }
}

internal fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it) }
