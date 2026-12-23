package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.installed
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test


class HairPackFileListTest {
    private val authority = "test.fileprovider"
    private val valid = HairPackFileEntry("mdl_chr_tst-hair-00_hair.unity3d", "a".repeat(64), 10, "content://$authority/f")

    private fun parse(vararg files: HairPackFileEntry) =
        HairPackFileList.parse(HairPackFileList(files = files.toList()).toJson(), authority)

    @Test
    fun listsModelsAndIconsOfEnabledPacks() {
        val on = installed("a", mapOf("tst-hair-10" to "main", "tst-hair-11" to "acc-1"), enabled = true)
        val off = installed("b", mapOf("tst-hair-00" to "main"))
        val list = HairPackFileList.build(listOf(on, off)) { pack, file ->
            "content://$authority/files/hair_packs/${pack.dir}/${file.name}"
        }
        assertEquals(
            listOf("mdl_chr_tst-hair-10_hair.unity3d", "icons/img_hair_thumb_tst-hair-10.png",
                "mdl_chr_tst-hair-11_hair.unity3d"),
            list.files.map { it.path }
        )
        assertEquals(on.mainModel.file.sha256, list.files[0].sha256)
        assertEquals(on.mainModel.file.size, list.files[0].size)
        assertEquals("content://$authority/files/hair_packs/a-folder/main.png", list.files[1].uri)
        assertEquals(list, HairPackFileList.parse(list.toJson(), authority))
    }

    @Test
    fun noEnabledPackGivesAnEmptyList() {
        val list = HairPackFileList.build(listOf(installed("a"))) { _, _ -> "" }
        assertEquals("""{"formatVersion":1,"files":[]}""", list.toJson())
        assertTrue(HairPackFileList.parse(list.toJson(), authority).files.isEmpty())
    }

    @Test
    fun contentKeyIgnoresOrderAndUris() {
        val icon = valid.copy(path = "icons/img_hair_thumb_tst-hair-00.png")
        assertEquals(parse(valid, icon).contentKey,
            parse(icon.copy(uri = "content://$authority/other"), valid).contentKey)
    }

    @Test
    fun rejectsAnythingUnexpected() {
        parse(valid)
        val badPaths = listOf("", "../${valid.path}", "/${valid.path}", "x/${valid.path}", "index.json",
            "mdl_chr_../../x_hair.unity3d", "mdl_chr_tst_hair.unity3d/", "mdl_chr__hair.unity3d",
            "mdl_chr_a/b_hair.unity3d", "mdl_chr_tst-hair-00_body.unity3d", "icons/x.png",
            "icons/../img_hair_thumb_a.png", "${valid.path}\n", "mdl_chr_${"a".repeat(200)}_hair.unity3d")
        val bad = badPaths.map { valid.copy(path = it) } + listOf(
            valid.copy(sha256 = "a".repeat(63)), valid.copy(sha256 = "A".repeat(64)),
            valid.copy(size = 0), valid.copy(size = -1), valid.copy(size = HairPackReader.MAX_MODEL_BYTES + 1),
            valid.copy(path = "icons/img_hair_thumb_a.png", size = HairPackReader.MAX_ICON_BYTES + 1),
            valid.copy(uri = "file:///data/x"), valid.copy(uri = "content://other/f"),
            valid.copy(uri = "content://$authority.evil/f")
        )
        for (entry in bad) {
            assertThrows(entry.toString(), IllegalArgumentException::class.java) { parse(entry) }
        }
        assertThrows(IllegalArgumentException::class.java) { parse(valid, valid) }
        assertThrows(IllegalArgumentException::class.java) { HairPackFileList.parse("nonsense", authority) }
        assertThrows(IllegalArgumentException::class.java) {
            HairPackFileList.parse("""{"formatVersion":2,"files":[]}""", authority)
        }
    }

    @Test
    fun rejectsMoreThan200Files() {
        // Generate 201 unique paths that all match the asset regex: [a-z0-9]+(?:-[a-z0-9]+)*
        // Use letter-based suffixes so digits don't appear in the asset name.
        val letters = ('a'..'z').toList()
        val tooMany = (0 until 201).map { i ->
            val prefix = letters[i / 26]
            val suffix = letters[i % 26]
            val asset = "tst-hair-$prefix$suffix"
            valid.copy(path = "mdl_chr_${asset}_hair.unity3d")
        }.distinctBy { it.path }
        assertEquals(201, tooMany.size)
        assertThrows(IllegalArgumentException::class.java) { parse(*tooMany.toTypedArray()) }
        val exact = tooMany.take(200)
        parse(*exact.toTypedArray())
    }
}
