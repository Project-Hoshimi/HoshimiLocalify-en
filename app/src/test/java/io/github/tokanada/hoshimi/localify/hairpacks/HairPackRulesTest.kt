package io.github.tokanada.hoshimi.localify.hairpacks

import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.catalog
import io.github.tokanada.hoshimi.localify.hairpacks.HairPackTestData.installed
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test


class HairPackRulesTest {
    private val fancy = "tst-hair-10"

    @Test
    fun prefillsAccessoriesInOrder() {
        assertEquals(mapOf(fancy to "main", "tst-hair-11" to "acc-1", "tst-hair-12" to "acc-2"),
            HairPackRules.defaultSlots(installed("a"), fancy, catalog))
        // More models than accessory hairs: the rest is unused.
        assertEquals(setOf("main", "acc-1", "acc-2", "acc-3"),
            HairPackRules.defaultSlots(installed("a", accessories = 4), fancy, catalog).values.toSet())
        assertEquals(mapOf("tst-hair-00" to "main"),
            HairPackRules.defaultSlots(installed("a"), "tst-hair-00", catalog))
    }

    @Test
    fun aModelHasOneTargetAtMost() {
        val slots = HairPackRules.defaultSlots(installed("a"), fancy, catalog)
        assertEquals(mapOf(fancy to "main", "tst-hair-12" to "acc-1"),
            HairPackRules.withSlot(slots, "tst-hair-12", "acc-1"))
        assertEquals(mapOf(fancy to "main", "tst-hair-12" to "acc-2"),
            HairPackRules.withSlot(slots, "tst-hair-11", null))
    }

    @Test
    fun validatesAssignments() {
        val pack = installed("a")
        fun valid(target: String?, vararg slots: Pair<String, String>) =
            HairPackRules.isValid(pack, target, mapOf(*slots), catalog)
        assertTrue(valid(fancy, fancy to "main"))
        assertTrue(valid(fancy, fancy to "main", "tst-hair-13" to "acc-2"))
        assertTrue(valid("tst-hair-00", "tst-hair-00" to "acc-1"))
        assertTrue(valid("tst-cost-00", "tst-cost-00" to "main"))

        assertFalse(valid(null))
        assertFalse(valid(fancy))
        assertFalse(valid(fancy, fancy to "acc-1"))
        assertFalse(valid(fancy, fancy to "main", "tst-hair-11" to "main"))
        assertFalse(valid(fancy, fancy to "main", "tst-hair-00" to "acc-1"))
        assertFalse(valid("tst-hair-00", "tst-hair-00" to "missing"))
        assertFalse(valid("tst-hair-11", "tst-hair-11" to "acc-1"))
        assertFalse(valid("abc-hair-00", "abc-hair-00" to "main"))
    }

    @Test
    fun findsConflictsWithEnabledPacksOnly() {
        val pack = installed("a", mapOf(fancy to "main", "tst-hair-11" to "acc-1"))
        val off = installed("b", mapOf(fancy to "main"))
        val other = installed("c", mapOf("tst-hair-00" to "main"), enabled = true)
        assertNull(HairPackRules.findConflict(pack, listOf(pack.copy(enabled = true), off, other)))

        val on = off.copy(enabled = true)
        assertEquals(HairPackRules.Conflict(fancy, on), HairPackRules.findConflict(pack, listOf(pack, other, on)))
    }

    @Test
    fun carriesOverWhatIsStillValid() {
        val old = installed("a", mapOf(fancy to "main", "tst-hair-11" to "acc-1", "tst-hair-12" to "acc-2"), enabled = true)
        val fewer = HairPackRules.carryOver(old, installed("a", accessories = 1), catalog)
        assertEquals(mapOf(fancy to "main", "tst-hair-11" to "acc-1"), fewer.slots)
        assertEquals(fancy, fewer.target)
        assertTrue(fewer.enabled)

        val otherCharacter = HairPackRules.carryOver(old, installed("a").copy(character = "abc"), catalog)
        assertNull(otherCharacter.target)
        assertTrue(otherCharacter.slots.isEmpty())
        assertFalse(otherCharacter.enabled)
    }
}
