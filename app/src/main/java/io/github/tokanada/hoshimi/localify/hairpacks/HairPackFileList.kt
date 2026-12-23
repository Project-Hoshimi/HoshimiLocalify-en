package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.mainUtils.json
import kotlinx.serialization.Serializable


@Serializable
data class HairPackFileEntry(
    val path: String,
    val sha256: String,
    val size: Long,
    val uri: String
)

/**
 * The "hairPacks" launch extra: every file the game should use. An empty list removes everything.
 */
@Serializable
data class HairPackFileList(
    val formatVersion: Int = 1,
    val files: List<HairPackFileEntry> = emptyList()
) {
    /** What the list installs, regardless of order and of where the files are read from. */
    val contentKey: Map<String, String> get() = files.associate { it.path to it.sha256 }

    fun toJson(): String = json.encodeToString(serializer(), this)

    companion object {
        const val EXTRA_NAME = "hairPacks"

        private const val ASSET = "[a-z0-9]+(?:-[a-z0-9]+)*"
        private val MODEL_PATH = Regex("mdl_chr_${ASSET}_hair\\.unity3d")
        private val ICON_PATH = Regex("icons/img_hair_thumb_$ASSET\\.png")
        private val SHA256 = Regex("[0-9a-f]{64}")
        private const val MAX_PATH_LENGTH = 128
        const val MAX_FILES = 200

        fun modelPath(asset: String) = "mdl_chr_${asset}_hair.unity3d"
        fun iconPath(asset: String) = "icons/img_hair_thumb_$asset.png"

        /**
         * Parses the extra in the game process. The game activity is exported, so the content is
         * not trusted: only known file names, and only files served by [authority].
         *
         * @throws IllegalArgumentException when anything in the list is invalid.
         */
        fun parse(text: String, authority: String): HairPackFileList {
            val list = json.decodeFromString(serializer(), text)
            require(list.formatVersion == 1) { "unsupported version ${list.formatVersion}" }
            require(list.files.size <= MAX_FILES) { "too many files (max $MAX_FILES)" }
            for (entry in list.files) {
                val maxSize = when {
                    entry.path.length > MAX_PATH_LENGTH -> 0L
                    MODEL_PATH.matches(entry.path) -> HairPackReader.MAX_MODEL_BYTES
                    ICON_PATH.matches(entry.path) -> HairPackReader.MAX_ICON_BYTES
                    else -> 0L
                }
                require(maxSize > 0) { "invalid path" }
                require(entry.size in 1..maxSize) { "invalid size for ${entry.path}" }
                require(SHA256.matches(entry.sha256)) { "invalid hash for ${entry.path}" }
                require(entry.uri.startsWith("content://$authority/")) { "invalid URI for ${entry.path}" }
            }
            require(list.contentKey.size == list.files.size) { "duplicate path" }
            return list
        }

        /** Files of all enabled packs. [uriFor] returns the content URI of a file in the store. */
        fun build(
            packs: List<InstalledHairPack>,
            uriFor: (InstalledHairPack, HairPackFile) -> String
        ): HairPackFileList {
            val files = packs.filter { it.enabled }.flatMap { pack ->
                pack.slots.flatMap { (asset, modelId) ->
                    val model = pack.model(modelId)
                    listOfNotNull(
                        model?.file?.let { modelPath(asset) to it },
                        model?.icon?.let { iconPath(asset) to it }
                    ).map { (path, file) ->
                        HairPackFileEntry(path, file.sha256, file.size, uriFor(pack, file))
                    }
                }
            }
            return HairPackFileList(files = files)
        }
    }
}
