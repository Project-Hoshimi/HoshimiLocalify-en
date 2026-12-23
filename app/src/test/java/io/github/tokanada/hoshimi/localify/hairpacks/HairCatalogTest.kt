package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.catalog
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File


class HairCatalogTest {
    @Test
    fun targetsListStylesBeforeCostumesWithoutAccessories() {
        assertEquals(
            listOf("tst-hair-00", "tst-hair-10", "tst-hair-20", "tst-hair-30", "tst-hair-31", "tst-cost-00", "tst-hair-21"),
            catalog.targets("tst").map { it.asset }
        )
        assertNull(catalog.target("tst", "tst-hair-11"))
        assertNull(catalog.target("tst", "abc-hair-00"))
        assertNotNull(catalog.target("tst", "tst-cost-00"))
    }

    @Test
    fun labelsFallBackAndShowTheAssetForRepeatedNames() {
        assertEquals("Fancy", catalog.label("tst-hair-10"))
        assertEquals("Same (tst-hair-20)", catalog.label("tst-hair-20"))
        assertEquals("Same (tst-hair-21)", catalog.label("tst-hair-21"))
        assertEquals("日本語", catalog.label("tst-hair-30"))
        assertEquals("tst-hair-31", catalog.label("tst-hair-31"))
        // The same name for another character is not a repeat.
        assertEquals("Plain", catalog.label("tst-hair-00"))
        assertEquals("エー", catalog.characterName("abc"))
    }

    @Test
    fun shippedCatalogIsUsable() {
        val file = File("src/main/assets/${HairCatalog.ASSET_FILE}")
        val shipped = HairCatalog.parse(file.readText())
        assertTrue(shipped.hasCharacter("smr"))
        assertFalse(shipped.hasCharacter("zzz"))
        assertEquals(listOf("smr-hair-21", "smr-hair-22", "smr-hair-23"),
            shipped.accessories("smr-hair-20").map { it.asset })

        // Every asset must give paths that the game side accepts, and labels must be unambiguous.
        val assets = Regex("\"asset\": ?\"([^\"]*)\"").findAll(file.readText()).map { it.groupValues[1] }.toList()
        assertTrue(assets.size > 900)
        val entries = assets.flatMap { listOf(HairPackFileList.modelPath(it), HairPackFileList.iconPath(it)) }
            .map { HairPackFileEntry(it, "0".repeat(64), 1, "content://a/x") }
        val parsedTotal = entries.chunked(200).sumOf { chunk ->
            HairPackFileList.parse(HairPackFileList(files = chunk).toJson(), "a").files.size
        }
        assertEquals(entries.size, parsedTotal)
        val characters = assets.map { it.substringBefore('-') }.toSet()
        for (character in characters) {
            val labels = shipped.targets(character).map { shipped.label(it.asset) }
            assertEquals(labels.size, labels.toSet().size)
        }
    }
}
