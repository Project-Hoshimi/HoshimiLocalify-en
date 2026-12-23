package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.sha256
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException


class HairPackMirrorTest {
    @get:Rule
    val temp = TemporaryFolder()

    private lateinit var folder: File
    private val sources = HashMap<String, ByteArray>()
    private val opened = ArrayList<String>()
    private val errors = ArrayList<String>()

    private val pathA = "mdl_chr_a_hair.unity3d"
    private val pathB = "mdl_chr_b_hair.unity3d"
    private val iconA = "icons/img_hair_thumb_a.png"

    @Before
    fun setUp() {
        folder = File(temp.root, "hoshimi-local/models")
    }

    /** Lists [content] at [path]; the "URI" is the path plus the content. */
    private fun entry(path: String, content: String): HairPackFileEntry {
        val data = content.toByteArray()
        sources["$path=$content"] = data
        return HairPackFileEntry(path, sha256(data), data.size.toLong(), "$path=$content")
    }

    private fun apply(vararg entries: HairPackFileEntry): HairPackMirror.Result {
        opened.clear()
        errors.clear()
        return HairPackMirror(
            folder,
            open = { opened += it; (sources[it] ?: throw IOException("missing")).inputStream() },
            logError = { message, _ -> errors += message }
        ).apply(HairPackFileList(files = entries.toList()))
    }

    private fun contents(): Map<String, String> = folder.walk().filter { it.isFile && it.name != HairPackMirror.INDEX_NAME }
        .associate { it.relativeTo(folder).invariantSeparatorsPath to it.readText() }

    @Test
    fun copiesOnlyWhatChanged() {
        assertEquals(HairPackMirror.Result(3, 0, 0, 0), apply(entry(pathA, "one"), entry(iconA, "icon"), entry(pathB, "two")))
        assertEquals(mapOf(pathA to "one", iconA to "icon", pathB to "two"), contents())

        assertEquals(HairPackMirror.Result(0, 3, 0, 0), apply(entry(pathA, "one"), entry(iconA, "icon"), entry(pathB, "two")))
        assertTrue(opened.isEmpty())

        apply(entry(pathA, "ONE"), entry(iconA, "icon"), entry(pathB, "two"))
        assertEquals(listOf("$pathA=ONE"), opened)
        assertEquals(mapOf(pathA to "ONE", iconA to "icon", pathB to "two"), contents())
    }

    @Test
    fun deletesEverythingThatIsNotListed() {
        apply(entry(pathA, "one"), entry(iconA, "icon"))
        File(folder, "old_hair.unity3d").writeText("from an older version")
        File(folder, ".incoming").mkdirs()
        File(folder, ".incoming/0.tmp").writeText("interrupted")

        apply(entry(pathA, "one"))
        assertEquals(mapOf(pathA to "one"), contents())
        assertFalse(File(folder, "icons").exists())

        assertEquals(HairPackMirror.Result(0, 0, 1, 0), apply())
        assertTrue(contents().isEmpty())
    }

    @Test
    fun filesWithWrongSizeOrHashAreNotInstalled() {
        val good = entry(pathA, "good")
        for (bad in listOf(good.copy(size = 3), good.copy(size = 5), good.copy(sha256 = "0".repeat(64)), good.copy(uri = "none"))) {
            val result = apply(bad, entry(pathB, "two"))
            assertEquals(1, result.failed)
            assertEquals(1, errors.size)
            assertEquals(mapOf(pathB to "two"), contents())
        }
        // The next start tries again.
        assertEquals(0, apply(good, entry(pathB, "two")).failed)
        assertEquals(mapOf(pathA to "good", pathB to "two"), contents())
    }

    @Test
    fun aFailedSwapNeverLeavesTheSameModelTwice() {
        apply(entry(pathA, "one"), entry(pathB, "two"))
        val swappedA = entry(pathA, "two")
        sources.remove("$pathA=two")
        apply(swappedA, entry(pathB, "one"))
        assertEquals(mapOf(pathB to "one"), contents())
    }

    @Test
    fun repairsDamagedFilesAndIndex() {
        apply(entry(pathA, "one"), entry(pathB, "two"))
        File(folder, pathA).delete()
        File(folder, pathB).writeText("cut")
        File(folder, pathB).appendText("longer")
        assertEquals(2, apply(entry(pathA, "one"), entry(pathB, "two")).copied)

        File(folder, HairPackMirror.INDEX_NAME).writeText("{broken")
        assertEquals(2, apply(entry(pathA, "one"), entry(pathB, "two")).copied)
        assertEquals(mapOf(pathA to "one", pathB to "two"), contents())
    }

    @Test
    fun emptyListDoesNotCreateFolder() {
        assertFalse(folder.parentFile!!.exists())
        val result = apply()
        assertEquals(HairPackMirror.Result(0, 0, 0, 0), result)
        assertFalse(folder.parentFile!!.exists())
    }
}
