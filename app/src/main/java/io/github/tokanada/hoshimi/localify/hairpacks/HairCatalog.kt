package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.mainUtils.json
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable


@Serializable
enum class HairKind {
    @SerialName("style") STYLE,
    @SerialName("costume") COSTUME,
    @SerialName("accessory") ACCESSORY
}

@Serializable
data class HairCatalogCharacter(
    val code: String,
    val nameEn: String = "",
    val nameJa: String = ""
)

@Serializable
data class CatalogHair(
    val asset: String,
    val character: String,
    val nameEn: String = "",
    val nameJa: String = "",
    val kind: HairKind,
    val parent: String? = null
)

@Serializable
private data class HairCatalogFile(
    val formatVersion: Int,
    val characters: List<HairCatalogCharacter>,
    val hairs: List<CatalogHair>
)

/** The hairs of the game (assets/hair_catalog.json): names and IDs only. */
class HairCatalog(
    characters: List<HairCatalogCharacter>,
    hairs: List<CatalogHair>
) {
    private val charactersByCode = characters.associateBy { it.code }
    private val hairsByAsset = hairs.associateBy { it.asset }
    private val hairsByCharacter = hairs.groupBy { it.character }
    private val accessoriesByParent = hairs.filter { it.kind == HairKind.ACCESSORY }.groupBy { it.parent }

    private data class NameKey(val character: String, val accessory: Boolean, val name: String)
    private val nameCounts = hairs.groupingBy { it.nameKey() }.eachCount()

    private fun CatalogHair.nameKey() = NameKey(character, kind == HairKind.ACCESSORY, plainName(this))

    fun hasCharacter(code: String): Boolean = code in charactersByCode

    fun characterName(code: String): String {
        val character = charactersByCode[code] ?: return code
        return character.nameEn.ifBlank { character.nameJa }.ifBlank { code }
    }

    /** Hairs a pack of this character can replace: styles first, then costumes. */
    fun targets(character: String): List<CatalogHair> {
        val hairs = hairsByCharacter[character].orEmpty()
        return hairs.filter { it.kind == HairKind.STYLE } + hairs.filter { it.kind == HairKind.COSTUME }
    }

    fun target(character: String, asset: String?): CatalogHair? =
        hairsByAsset[asset]?.takeIf { it.character == character && it.kind != HairKind.ACCESSORY }

    fun accessories(target: String): List<CatalogHair> = accessoriesByParent[target].orEmpty()

    /** Display name; the asset ID is added when another hair of the same character shares the name. */
    fun label(asset: String): String {
        val hair = hairsByAsset[asset] ?: return asset
        val name = plainName(hair)
        return if (name != asset && (nameCounts[hair.nameKey()] ?: 0) > 1) "$name ($asset)" else name
    }

    private fun plainName(hair: CatalogHair): String =
        hair.nameEn.ifBlank { hair.nameJa }.ifBlank { hair.asset }

    companion object {
        const val ASSET_FILE = "hair_catalog.json"

        fun parse(text: String): HairCatalog {
            val file = json.decodeFromString<HairCatalogFile>(text)
            require(file.formatVersion == 1) { "Unsupported hair catalog version ${file.formatVersion}" }
            return HairCatalog(file.characters, file.hairs)
        }
    }
}
