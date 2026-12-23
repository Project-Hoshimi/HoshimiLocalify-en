package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.catalog
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.installed
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.installedChibi
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.installedOutfit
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
        val list = HairPackFileList.build(listOf(on, off), catalog) { pack, file ->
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
    fun duplicatePathKeepsFirstEnabledPackAndDropsTheLaterPack() {
        val first = installed("a", mapOf("tst-hair-10" to "main", "tst-hair-11" to "acc-1"), enabled = true)
        val second = installed("b", mapOf("tst-hair-10" to "main", "tst-hair-12" to "acc-2"), enabled = true)
        val uriPacks = ArrayList<String>()
        val list = HairPackFileList.build(listOf(first, second), catalog) { pack, file ->
            uriPacks += pack.id
            "content://$authority/files/hair_packs/${pack.dir}/${file.name}"
        }
        assertEquals(
            listOf("mdl_chr_tst-hair-10_hair.unity3d", "icons/img_hair_thumb_tst-hair-10.png",
                "mdl_chr_tst-hair-11_hair.unity3d"),
            list.files.map { it.path }
        )
        assertEquals(listOf("a", "a", "a"), uriPacks)
        assertTrue(list.files.none { it.path.contains("tst-hair-12") })
        assertEquals(list, HairPackFileList.parse(list.toJson(), authority))
    }

    @Test
    fun noEnabledPackGivesAnEmptyList() {
        val list = HairPackFileList.build(listOf(installed("a")), catalog) { _, _ -> "" }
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
            "mdl_chr_a/b_hair.unity3d", "icons/x.png",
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
    fun acceptsBodyChibiAndCostumeIconPaths() {
        val chibiAsset = "tst-hair-10"
        parse(
            valid.copy(path = "mdl_chr_tst-cost-00_body.unity3d"),
            valid.copy(path = "icons/img_cos_thumb_tst-cos-00.png"),
            valid.copy(path = "spi_sd_chr_hair_${chibiAsset}.unity3d"),
            valid.copy(path = "spi_sd_chr_hair_${chibiAsset}.atlas.unity3d"),
            valid.copy(path = "spi_sd_chr_hair_${chibiAsset}.skl.unity3d")
        )
        for (path in listOf(
            "spi_sd_chr_hair_tst-hair-10.atlas.unity3d",
            "spi_sd_chr_hair_tst-hair-10.skl.unity3d",
            "spi_sd_chr_hair_tst-hair-10.unity3d"
        )) {
            assertThrows(IllegalArgumentException::class.java) { parse(valid.copy(path = path)) }
        }
        // Every incomplete pair or single for an asset is rejected, alone or next to a complete one.
        val trio = listOf(
            "spi_sd_chr_hair_${chibiAsset}.unity3d",
            "spi_sd_chr_hair_${chibiAsset}.atlas.unity3d",
            "spi_sd_chr_hair_${chibiAsset}.skl.unity3d"
        ).map { valid.copy(path = it) }
        for (subset in listOf(trio.take(1), trio.drop(1), listOf(trio[0], trio[2]), trio)) {
            if (subset.size < 3) {
                assertThrows(IllegalArgumentException::class.java) { parse(*subset.toTypedArray()) }
            }
            else {
                parse(*subset.toTypedArray())
            }
        }
        val other = valid.copy(path = "spi_sd_chr_hair_tst-hair-00.unity3d")
        assertThrows(IllegalArgumentException::class.java) { parse(*(trio + other).toTypedArray()) }
        // Chibi files have the chibi limit.
        assertThrows(IllegalArgumentException::class.java) {
            parse(
                trio[0].copy(size = HairPackReader.MAX_CHIBI_BYTES + 1),
                trio[1], trio[2]
            )
        }
        parse(
            trio[0].copy(size = HairPackReader.MAX_CHIBI_BYTES),
            trio[1].copy(size = HairPackReader.MAX_CHIBI_BYTES),
            trio[2].copy(size = HairPackReader.MAX_CHIBI_BYTES)
        )
        assertThrows(IllegalArgumentException::class.java) {
            parse(valid.copy(path = "icons/img_cos_thumb_tst-cos-00.png", size = HairPackReader.MAX_ICON_BYTES + 1))
        }
        assertThrows(IllegalArgumentException::class.java) {
            parse(valid.copy(path = "mdl_chr_tst-cost-00_body.unity3d", size = HairPackReader.MAX_MODEL_BYTES + 1))
        }
    }

    @Test
    fun chibiIsOnlyListedWhenItsTargetIsChosen() {
        fun paths(pack: InstalledHairPack) =
            HairPackFileList.build(listOf(pack), catalog) { _, _ -> "content://$authority/x" }.files.map { it.path }

        val active = installedChibi("a", target = "tst-hair-10", chibiTarget = "tst-hair-10", enabled = true)
        assertEquals(
            listOf("mdl_chr_tst-hair-10_hair.unity3d", "icons/img_hair_thumb_tst-hair-10.png",
                "spi_sd_chr_hair_tst-hair-10.unity3d", "spi_sd_chr_hair_tst-hair-10.atlas.unity3d",
                "spi_sd_chr_hair_tst-hair-10.skl.unity3d"),
            paths(active)
        )
        val list = HairPackFileList.build(listOf(active), catalog) { _, _ -> "content://$authority/x" }
        val chibi = active.chibi!!
        assertEquals(
            listOf(chibi.texture.sha256, chibi.atlas.sha256, chibi.skeleton.sha256),
            list.files.takeLast(3).map { it.sha256 }
        )

        val inactive = installedChibi("b", target = "tst-hair-00", chibiTarget = "tst-hair-10", enabled = true)
        assertEquals(
            listOf("mdl_chr_tst-hair-00_hair.unity3d", "icons/img_hair_thumb_tst-hair-00.png"),
            paths(inactive)
        )
        val otherTarget = installedChibi("c", target = "tst-hair-10", chibiTarget = "tst-hair-00", enabled = true)
        assertEquals(
            listOf("mdl_chr_tst-hair-10_hair.unity3d", "icons/img_hair_thumb_tst-hair-10.png"),
            paths(otherTarget)
        )
    }

    @Test
    fun outfitListsBodyIconAndHairUnlessShared() {
        val shared = installedOutfit("a", target = "tst-cos-00", enabled = true)
        val sharedOut = HairPackFileList.outputs(shared, catalog)
        assertEquals(
            listOf("mdl_chr_tst-cost-00_body.unity3d", "icons/img_cos_thumb_tst-cos-00.png"),
            sharedOut.map { it.path }
        )
        assertEquals(listOf("tst-cost-00", "tst-cos-00"), sharedOut.map { it.asset })
        assertEquals(listOf("body.unity3d", "body.png"), sharedOut.map { it.file.name })

        val own = installedOutfit("b", target = "tst-cos-01", enabled = true)
        val ownOut = HairPackFileList.outputs(own, catalog)
        assertEquals(
            listOf("mdl_chr_tst-cost-00_body.unity3d", "icons/img_cos_thumb_tst-cos-icon-01.png",
                "mdl_chr_tst-hair-10_hair.unity3d"),
            ownOut.map { it.path }
        )
        assertEquals(listOf("tst-cost-00", "tst-cos-icon-01", "tst-hair-10"), ownOut.map { it.asset })
        assertEquals(listOf("body.unity3d", "body.png", "hair.unity3d"), ownOut.map { it.file.name })

        val noHair = installedOutfit("c", target = "tst-cos-01", enabled = true, hair = false)
        assertEquals(
            listOf("mdl_chr_tst-cost-00_body.unity3d", "icons/img_cos_thumb_tst-cos-icon-01.png"),
            HairPackFileList.outputs(noHair, catalog).map { it.path }
        )

        val list = HairPackFileList.build(listOf(shared), catalog) { _, _ -> "content://$authority/x" }
        assertEquals(1, list.formatVersion)
        assertEquals(list, HairPackFileList.parse(list.toJson(), authority))
        // Outfit files of a disabled pack are not listed.
        assertTrue(HairPackFileList.build(listOf(shared.copy(enabled = false)), catalog) { _, _ -> "" }.files.isEmpty())
    }

    @Test
    fun disabledAndInvalidPacksAreNotListed() {
        val invalid = installed("bad", mapOf("tst-hair-11" to "main"), enabled = true)
        val off = installed("off", mapOf("tst-hair-00" to "main"), enabled = false)
        assertTrue(HairPackFileList.build(listOf(invalid, off), catalog) { _, _ -> "x" }.files.isEmpty())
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

    @Test
    fun fileLimitCountsChibiAndOutfitFiles() {
        val letters = ('a'..'z').toList()
        val hairs = (0 until 198).map { i ->
            val asset = "tst-hair-${letters[i / 26]}${letters[i % 26]}"
            valid.copy(path = "mdl_chr_${asset}_hair.unity3d")
        }
        val chibi = listOf(
            valid.copy(path = "spi_sd_chr_hair_tst-hair-zz.unity3d"),
            valid.copy(path = "spi_sd_chr_hair_tst-hair-zz.atlas.unity3d"),
            valid.copy(path = "spi_sd_chr_hair_tst-hair-zz.skl.unity3d")
        )
        val exact = hairs.take(197) + chibi
        assertEquals(200, exact.size)
        parse(*exact.toTypedArray())
        assertThrows(IllegalArgumentException::class.java) { parse(*(hairs.take(198) + chibi).toTypedArray()) }
        // Incomplete chibi cannot be used to sneak in an extra file either.
        assertThrows(IllegalArgumentException::class.java) { parse(*(hairs.take(198) + chibi.take(2)).toTypedArray()) }
    }
}
