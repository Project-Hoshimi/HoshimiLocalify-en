package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.assertError
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.catalog
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.model
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.reader
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.simplePack
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File


class HairPackStoreTest {
    @get:Rule
    val temp = TemporaryFolder()

    private lateinit var root: File
    private lateinit var store: HairPackStore

    @Before
    fun setUp() {
        root = File(temp.root, "hair_packs")
        store = HairPackStore(root)
    }

    private fun stage(zip: ByteArray) = store.stage(zip.inputStream(), reader())
    private fun install(zip: ByteArray) = store.install(stage(zip), catalog)
    private fun folders() = root.listFiles { f -> f.isDirectory }!!.map { it.name }

    @Test
    fun newPacksAreInstalledOffAndSurviveAReload() {
        val pack = install(simplePack())
        assertFalse(pack.enabled)
        assertNull(pack.target)
        assertEquals(listOf(pack), HairPackStore(root).packs())
        assertArrayEquals(model("pack main"), store.file(pack, pack.mainModel.file).readBytes())
        assertEquals(listOf(pack.dir), folders())
    }

    @Test
    fun failedAndDiscardedImportsLeaveNothingBehind() {
        assertError(HairPackError.DAMAGED_ZIP) { stage(simplePack().copyOf(200)) }
        store.discard(stage(simplePack()))
        assertTrue(folders().isEmpty())
        assertTrue(store.packs().isEmpty())
    }

    @Test
    fun leftoversAreRemovedByTheNextImport() {
        val first = install(simplePack())
        File(root, "import-old.tmp").mkdirs()
        val second = install(simplePack("other"))
        assertEquals(setOf(first.dir, second.dir), folders().toSet())
    }

    @Test
    fun rejectsAModelInstalledWithAnotherPack() {
        install(simplePack("first", content = "same"))
        assertError(HairPackError.MODEL_IN_OTHER_PACK, "Name main", "Pack first") {
            stage(simplePack("second", content = "same"))
        }
        // The same pack again is a replacement, not a second copy.
        install(simplePack("first", content = "same"))
        assertEquals(1, store.packs().size)
    }

    @Test
    fun replacingKeepsValidAssignments() {
        val old = install(simplePack())
        store.assign("pack", "tst-hair-10", HairPackRules.defaultSlots(old, "tst-hair-10", catalog), catalog)
        store.setEnabled("pack", true, catalog)

        val new = install(simplePack(content = "v2", accessories = 1, name = "New"))
        assertEquals("New", new.name)
        assertTrue(new.enabled)
        assertEquals(mapOf("tst-hair-10" to "main", "tst-hair-11" to "acc-1"), new.slots)
        assertEquals(listOf(new.dir), folders())

        val otherMain = install(simplePack(content = "v3", mainId = "other"))
        assertFalse(otherMain.enabled)
        assertNull(otherMain.target)
    }

    @Test
    fun enablingNeedsAFreeTarget() {
        install(simplePack("a"))
        install(simplePack("b"))
        assertError(HairPackError.NO_TARGET) { store.setEnabled("a", true, catalog) }

        store.assign("a", "tst-hair-00", mapOf("tst-hair-00" to "main"), catalog)
        store.assign("b", "tst-hair-00", mapOf("tst-hair-00" to "acc-1"), catalog)
        store.setEnabled("a", true, catalog)
        assertError(HairPackError.TARGET_IN_USE, "tst-hair-00", "Pack a") { store.setEnabled("b", true, catalog) }
        assertFalse(store.packs().first { it.id == "b" }.enabled)

        store.setEnabled("a", false, catalog)
        store.setEnabled("b", true, catalog)
        assertTrue(store.packs().first { it.id == "b" }.enabled)
    }

    @Test
    fun changingToATakenTargetSwitchesThePackOff() {
        install(simplePack("a"))
        install(simplePack("b"))
        store.assign("a", "tst-hair-00", mapOf("tst-hair-00" to "main"), catalog)
        store.assign("b", "tst-cost-00", mapOf("tst-cost-00" to "main"), catalog)
        store.setEnabled("a", true, catalog)
        store.setEnabled("b", true, catalog)

        val conflict = store.assign("b", "tst-hair-00", mapOf("tst-hair-00" to "main"), catalog)
        assertEquals("a", conflict?.pack?.id)
        val b = store.packs().first { it.id == "b" }
        assertFalse(b.enabled)
        assertEquals("tst-hair-00", b.target)
        assertError(HairPackError.BAD_ASSIGNMENT) {
            store.assign("b", "tst-hair-11", mapOf("tst-hair-11" to "main"), catalog)
        }
    }

    @Test
    fun removeDeletesThePack() {
        install(simplePack("a"))
        val b = install(simplePack("b"))
        store.remove("a")
        assertEquals(listOf(b), store.packs())
        assertEquals(listOf(b.dir), folders())
        assertError(HairPackError.PACK_NOT_FOUND) { store.setEnabled("a", false, catalog) }
    }

    @Test
    fun anUnreadableIndexIsReset() {
        install(simplePack())
        assertFalse(store.resetIfUnreadable())
        File(root, "index.json").writeText("{broken")
        assertTrue(store.resetIfUnreadable())
        assertTrue(store.packs().isEmpty())
        install(simplePack())
    }
}
