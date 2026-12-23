package io.github.tokanada.hoshimi.localify.hairpacks

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.security.MessageDigest
import java.util.zip.CRC32
import java.util.zip.Deflater
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream
import org.junit.Assert.assertEquals
import org.junit.Assert.fail


/** Made-up packs and hairs; nothing here comes from the game. */
internal object HairPackTestData {
    val catalog = HairCatalog.parse(
        """
        {"formatVersion":1,
         "characters":[{"code":"tst","nameEn":"Test Idol","nameJa":"テスト"},{"code":"abc","nameEn":"","nameJa":"エー"}],
         "hairs":[
          {"asset":"tst-cost-00","character":"tst","nameEn":"Costume","nameJa":"","kind":"costume"},
          {"asset":"tst-hair-00","character":"tst","nameEn":"Plain","nameJa":"","kind":"style"},
          {"asset":"tst-hair-10","character":"tst","nameEn":"Fancy","nameJa":"","kind":"style"},
          {"asset":"tst-hair-11","character":"tst","nameEn":"Hat","nameJa":"","kind":"accessory","parent":"tst-hair-10"},
          {"asset":"tst-hair-12","character":"tst","nameEn":"Bow","nameJa":"","kind":"accessory","parent":"tst-hair-10"},
          {"asset":"tst-hair-13","character":"tst","nameEn":"Pin","nameJa":"","kind":"accessory","parent":"tst-hair-10"},
          {"asset":"tst-hair-20","character":"tst","nameEn":"Same","nameJa":"","kind":"style"},
          {"asset":"tst-hair-21","character":"tst","nameEn":"Same","nameJa":"","kind":"costume"},
          {"asset":"tst-hair-30","character":"tst","nameEn":"","nameJa":"日本語","kind":"style"},
          {"asset":"tst-hair-31","character":"tst","nameEn":"","nameJa":"","kind":"style"},
          {"asset":"abc-hair-00","character":"abc","nameEn":"Plain","nameJa":"","kind":"style"}
         ]}
        """
    )

    fun reader(decodeIcon: Boolean = true) = HairPackReader(catalog) { decodeIcon }

    fun model(content: String): ByteArray = "UnityFS\u0000dummy $content".toByteArray()

    fun png(width: Int, height: Int): ByteArray {
        fun chunk(out: DataOutputStream, type: String, data: ByteArray) {
            val body = type.toByteArray() + data
            out.writeInt(data.size)
            out.write(body)
            out.writeInt(CRC32().apply { update(body) }.value.toInt())
        }

        val header = ByteArrayOutputStream()
        DataOutputStream(header).run {
            writeInt(width)
            writeInt(height)
            write(byteArrayOf(8, 0, 0, 0, 0))  // 8-bit grey
        }
        val deflater = Deflater().apply { setInput(ByteArray((width + 1) * height)); finish() }
        val pixels = ByteArray(64 * 1024)
        val pixelBytes = deflater.deflate(pixels)

        val result = ByteArrayOutputStream()
        DataOutputStream(result).run {
            write(byteArrayOf(0x89.toByte(), 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A))
            chunk(this, "IHDR", header.toByteArray())
            chunk(this, "IDAT", pixels.copyOf(pixelBytes))
            chunk(this, "IEND", ByteArray(0))
        }
        return result.toByteArray()
    }

    fun modelJson(id: String, role: String = "accessory", icon: Boolean = false, file: String = "models/$id.unity3d") =
        """{"id":"$id","name":"Name $id","role":"$role","file":"$file"""" +
            (if (icon) ""","icon":"icons/$id.png"""" else "") + "}"

    fun packJson(vararg models: String, id: String = "pack", character: String = "tst", version: Int = 1,
                 name: String = "Pack $id") =
        """{"formatVersion":$version,"id":"$id","name":"$name","character":"$character","models":[${models.joinToString(",")}]}"""

    fun zip(vararg entries: Pair<String, ByteArray>): ByteArray {
        val out = ByteArrayOutputStream()
        ZipOutputStream(out).use { zip ->
            for ((name, data) in entries) {
                zip.putNextEntry(ZipEntry(name))
                zip.write(data)
                zip.closeEntry()
            }
        }
        return out.toByteArray()
    }

    /** A pack with a main model "main" and accessories "acc-1", "acc-2"; [content] makes the hashes unique. */
    fun simplePack(id: String = "pack", content: String = id, accessories: Int = 2, mainId: String = "main",
                   name: String = "Pack $id"): ByteArray {
        val accessoryIds = (1..accessories).map { "acc-$it" }
        val json = packJson(modelJson(mainId, "main", icon = true), *accessoryIds.map { modelJson(it) }.toTypedArray(),
            id = id, name = name)
        return zip(
            "pack.json" to json.toByteArray(),
            "models/$mainId.unity3d" to model("$content main"),
            "icons/$mainId.png" to png(8, 8),
            *accessoryIds.map { "models/$it.unity3d" to model("$content $it") }.toTypedArray()
        )
    }

    fun installed(id: String, slots: Map<String, String> = emptyMap(), target: String? = slots.keys.firstOrNull(),
                  enabled: Boolean = false, accessories: Int = 2): InstalledHairPack {
        fun file(model: String, extension: String) =
            HairPackFile("$model.$extension", sha256("$id/$model.$extension".toByteArray()), 10)
        val models = listOf(
            InstalledHairModel("main", "Main", HairModelRole.MAIN, file("main", "unity3d"), file("main", "png"))
        ) + (1..accessories).map {
            InstalledHairModel("acc-$it", "Accessory $it", HairModelRole.ACCESSORY, file("acc-$it", "unity3d"))
        }
        return InstalledHairPack(id, "Pack $id", null, "tst", "$id-folder", models, enabled, target, slots)
    }

    fun sha256(data: ByteArray): String = MessageDigest.getInstance("SHA-256").digest(data).toHex()

    fun assertError(error: HairPackError, vararg args: String, block: () -> Unit) {
        try {
            block()
        }
        catch (e: HairPackException) {
            assertEquals(error, e.error)
            if (args.isNotEmpty()) assertEquals(args.toList(), e.args.toList())
            return
        }
        fail("Expected $error")
    }
}
