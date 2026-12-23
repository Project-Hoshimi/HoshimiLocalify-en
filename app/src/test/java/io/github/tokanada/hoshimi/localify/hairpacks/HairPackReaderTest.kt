package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.assertError
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.model
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.modelJson
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.packJson
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.png
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.reader
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.sha256
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.simplePack
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.zip
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File


class HairPackReaderTest {
    @get:Rule
    val temp = TemporaryFolder()

    private fun read(zip: ByteArray, reader: HairPackReader = reader()): StagedHairPack =
        reader.read(zip.inputStream(), temp.newFolder())

    /** pack.json plus one valid file for "models/main.unity3d". */
    private fun packWith(json: String, vararg more: Pair<String, ByteArray>) =
        zip("pack.json" to json.toByteArray(), "models/main.unity3d" to model("main"), *more)

    @Test
    fun readsAValidPack() {
        val staged = read(simplePack())
        val pack = staged.pack
        assertEquals("pack", pack.id)
        assertEquals("tst", pack.character)
        assertNull(pack.author)
        assertFalse(pack.enabled)
        assertNull(pack.target)
        assertEquals("main", pack.mainModel.id)
        assertEquals(listOf("acc-1", "acc-2"), pack.accessoryModels.map { it.id })
        assertEquals(sha256(model("pack main")), pack.mainModel.file.sha256)
        assertEquals(model("pack main").size.toLong(), pack.mainModel.file.size)
        assertArrayEquals(png(8, 8), File(staged.folder, pack.mainModel.icon!!.name).readBytes())
        assertEquals(setOf("main.unity3d", "main.png", "acc-1.unity3d", "acc-2.unity3d"),
            staged.folder.list()!!.toSet())
    }

    @Test
    fun acceptsFoldersAnyOrderAndUnknownFields() {
        val json = packJson(modelJson("main", "main")).replaceFirst("{", "{\"future\":[1,{}],")
        read(zip("models/" to ByteArray(0), "models/main.unity3d" to model("main"), "pack.json" to json.toByteArray()))
    }

    @Test
    fun rejectsFilesThatAreNotUsableZips() {
        assertError(HairPackError.NOT_A_ZIP) { read("not a zip".toByteArray()) }
        assertError(HairPackError.NOT_A_ZIP) { read(ByteArray(0)) }
        val valid = simplePack()
        assertError(HairPackError.DAMAGED_ZIP) { read(valid.copyOf(120)) }
    }

    @Test
    fun rejectsUnsafePaths() {
        for (path in listOf("../x", "models/../../x", "/etc/x", "models//x", "./x", "a\\..\\x", "C:/x", "a/\u0001")) {
            assertFalse(path, HairPackReader.isSafePath(path))
        }
        assertTrue(HairPackReader.isSafePath("models/some..name.unity3d"))
        val json = packJson(modelJson("main", "main"))
        assertError(HairPackError.UNSAFE_PATH, "../evil") { read(packWith(json, "../evil" to ByteArray(1))) }
        assertError(HairPackError.UNSAFE_PATH, "/evil") { read(packWith(json, "/evil" to ByteArray(1))) }
        assertError(HairPackError.UNSAFE_PATH, "../") { read(packWith(json, "../" to ByteArray(0))) }
    }

    @Test
    fun rejectsDuplicateEntriesAndFilesListedTwice() {
        // ZipOutputStream refuses duplicate names, so rename one afterwards.
        val duplicate = packWith(packJson(modelJson("main", "main")), "models/mai2.unity3d" to model("x"))
        val renamed = String(duplicate, Charsets.ISO_8859_1).replace("mai2", "main").toByteArray(Charsets.ISO_8859_1)
        assertError(HairPackError.DUPLICATE_FILE, "models/main.unity3d") { read(renamed) }

        assertError(HairPackError.DUPLICATE_FILE, "models/main.unity3d") {
            read(packWith(packJson(modelJson("main", "main"), modelJson("b", file = "models/main.unity3d"))))
        }
    }

    @Test
    fun rejectsMissingAndUnlistedFiles() {
        assertError(HairPackError.MANIFEST_MISSING) { read(zip("models/main.unity3d" to model("main"))) }
        assertError(HairPackError.FILE_MISSING, "models/b.unity3d") {
            read(packWith(packJson(modelJson("main", "main"), modelJson("b"))))
        }
        assertError(HairPackError.FILE_MISSING, "icons/main.png") {
            read(packWith(packJson(modelJson("main", "main", icon = true))))
        }
        assertError(HairPackError.UNLISTED_FILE, "readme.txt") {
            read(packWith(packJson(modelJson("main", "main")), "readme.txt" to ByteArray(1)))
        }
    }

    @Test
    fun rejectsInvalidManifests() {
        val main = modelJson("main", "main")
        fun check(error: HairPackError, json: String) = assertError(error) { read(packWith(json)) }
        check(HairPackError.MANIFEST_INVALID, "{")
        check(HairPackError.MANIFEST_INVALID, """{"formatVersion":1,"id":"pack"}""")
        check(HairPackError.MANIFEST_INVALID, packJson(modelJson("main", "other")))
        check(HairPackError.UNSUPPORTED_VERSION, """{"formatVersion":2}""")
        check(HairPackError.BAD_ID, packJson(main, id = "Pack"))
        check(HairPackError.BAD_ID, packJson(main, id = "a".repeat(65)))
        check(HairPackError.BAD_ID, packJson(modelJson("../main", "main")))
        check(HairPackError.DUPLICATE_ID, packJson(main, modelJson("main")))
        check(HairPackError.EMPTY_NAME, packJson(main, name = " "))
        check(HairPackError.BAD_CHARACTER, packJson(main, character = "T"))
        check(HairPackError.UNKNOWN_CHARACTER, packJson(main, character = "zzz"))
        check(HairPackError.MAIN_MODEL_COUNT, packJson(modelJson("main")))
        check(HairPackError.MAIN_MODEL_COUNT, packJson(main, modelJson("b", "main")))
        check(HairPackError.MAIN_MODEL_COUNT, packJson())
    }

    @Test
    fun rejectsInvalidModelsAndIcons() {
        assertError(HairPackError.NOT_A_MODEL, "models/main.unity3d") {
            read(zip("pack.json" to packJson(modelJson("main", "main")).toByteArray(),
                "models/main.unity3d" to "UnityF".toByteArray()))
        }
        assertError(HairPackError.SAME_MODEL_TWICE, "models/b.unity3d") {
            read(packWith(packJson(modelJson("main", "main"), modelJson("b")), "models/b.unity3d" to model("main")))
        }

        val withIcon = packJson(modelJson("main", "main", icon = true))
        fun icon(data: ByteArray) = packWith(withIcon, "icons/main.png" to data)
        read(icon(png(1024, 1024)))
        for (bad in listOf(png(1025, 1), png(1, 1025), "JPEG".toByteArray(), ByteArray(100))) {
            assertError(HairPackError.BAD_ICON, "icons/main.png") { read(icon(bad)) }
        }
        assertError(HairPackError.BAD_ICON) { read(icon(png(8, 8)), reader(decodeIcon = false)) }
        assertError(HairPackError.FILE_TOO_LARGE, "icons/main.png") {
            read(icon(png(8, 8) + ByteArray(HairPackReader.MAX_ICON_BYTES.toInt())))
        }
    }

    @Test
    fun enforcesLimitsWhileReading() {
        val json = packJson(modelJson("main", "main"))
        val limit = HairPackReader.MAX_MODEL_BYTES.toInt()
        val largest = model("main").copyOf(limit)
        read(zip("pack.json" to json.toByteArray(), "models/main.unity3d" to largest))
        assertError(HairPackError.FILE_TOO_LARGE, "models/main.unity3d") {
            read(zip("pack.json" to json.toByteArray(), "models/main.unity3d" to largest.copyOf(limit + 1)))
        }
        assertError(HairPackError.PACK_TOO_LARGE) {
            read(zip(*(1..7).map { "models/$it" to largest }.toTypedArray()))
        }
        assertError(HairPackError.TOO_MANY_ENTRIES) {
            read(zip(*(1..65).map { "f$it" to ByteArray(0) }.toTypedArray()))
        }
        assertError(HairPackError.FILE_TOO_LARGE, "pack.json") {
            read(zip("pack.json" to ByteArray(HairPackReader.MAX_MANIFEST_BYTES.toInt() + 1)))
        }
    }

    @Test
    fun doesNotTrustSizesInTheZipHeaders() {
        val json = packJson(modelJson("main", "main"))
        val zip = zip("models/main.unity3d" to model("main").copyOf(HairPackReader.MAX_MODEL_BYTES.toInt() + 1),
            "pack.json" to json.toByteArray())
        // Claim 16 bytes in the first local header (flags without data descriptor, then the size).
        zip[6] = 0
        for ((offset, value) in listOf(18 to 40_000, 22 to 16)) {
            for (i in 0..3) zip[offset + i] = (value shr (8 * i)).toByte()
        }
        assertError(HairPackError.FILE_TOO_LARGE, "models/main.unity3d") { read(zip) }
    }
}
