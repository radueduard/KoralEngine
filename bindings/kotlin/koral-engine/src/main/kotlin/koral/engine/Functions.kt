// Functions: what a ScriptFunction node of the graph calls, written in a script.

package koral.engine

import koral.Mat4
import koral.Vec2
import koral.Vec3
import koral.Vec4
import java.lang.foreign.MemorySegment
import java.lang.foreign.ValueLayout.JAVA_DOUBLE

/**
 * A class of functions for the graph: each a ScriptFunction node can call, named in its `function` as `<Class>.<function>`.
 * One is a function marked [GraphFunction] — in the class's `companion object`, `@JvmStatic`, or in an `object` — whose
 * arguments are the node's inputs, by name, and whose result is the node's `out`. Each is a number, a Boolean, a vector or a
 * [Mat4], or an array of them (a FloatArray, an `Array<Mat4>`: a light's six cameras), a list to the graph. Wired from a loop — a Grid, a ForEach — it is called once an element. It is to read nothing but its arguments: it is
 * called again only when one of them changes. An argument's default is not seen by the engine: it starts at zero.
 * ```
 * object Field : GraphFunctions() {
 *     @GraphFunction @JvmStatic
 *     fun post(index: Int, spacing: Float): Mat4 = translation(Vec3(index * spacing, 0f, 0f))
 * }
 * ```
 */
abstract class GraphFunctions

/** Marks a [GraphFunctions] class's function one a ScriptFunction node can call. */
@Target(AnnotationTarget.FUNCTION)
@Retention(AnnotationRetention.RUNTIME)
annotation class GraphFunction

/** What goes between a graph's function and the engine: each value as its numbers. */
internal object FunctionValues {
    /** What an argument or a result of [type] is to the engine, and how many numbers; null for what it cannot be. */
    fun of(type: Class<*>): Pair<String, Int>? = when (type) {
        java.lang.Float.TYPE -> "Float" to 1
        java.lang.Double.TYPE -> "Double" to 1
        java.lang.Integer.TYPE -> "Int" to 1
        java.lang.Boolean.TYPE -> "Bool" to 1
        Vec2::class.java -> "Vec2" to 2
        Vec3::class.java -> "Vec3" to 3
        Vec4::class.java -> "Vec4" to 4
        Mat4::class.java -> "Mat4" to 16
        else -> type.componentType?.takeIf { !it.isArray }?.let(::of)?.let { "${it.first}[]" to it.second }
    }

    /** An argument of [type] of the [length] numbers from [at]. */
    fun from(numbers: MemorySegment, at: Int, type: Class<*>, length: Int): Any {
        val of = type.componentType ?: return from(numbers, at, type)
        val width = of(of)!!.second
        val all = java.lang.reflect.Array.newInstance(of, length / width)
        for (i in 0 until length / width) java.lang.reflect.Array.set(all, i, from(numbers, at + i * width, of))
        return all
    }

    private fun from(numbers: MemorySegment, at: Int, type: Class<*>): Any {
        fun n(i: Int): Double = numbers.getAtIndex(JAVA_DOUBLE, (at + i).toLong())
        return when (type) {
            java.lang.Float.TYPE -> n(0).toFloat()
            java.lang.Integer.TYPE -> n(0).toInt()
            java.lang.Boolean.TYPE -> n(0) != 0.0
            Vec2::class.java -> Vec2(n(0).toFloat(), n(1).toFloat())
            Vec3::class.java -> Vec3(n(0).toFloat(), n(1).toFloat(), n(2).toFloat())
            Vec4::class.java -> Vec4(n(0).toFloat(), n(1).toFloat(), n(2).toFloat(), n(3).toFloat())
            Mat4::class.java -> Mat4(FloatArray(16) { n(it).toFloat() })
            else -> n(0)
        }
    }

    fun into(value: Any?, numbers: MemorySegment, at: Int = 0) {
        fun n(i: Int, v: Double) = numbers.setAtIndex(JAVA_DOUBLE, (at + i).toLong(), v)
        when (value) {
            is Boolean -> n(0, if (value) 1.0 else 0.0)
            is Number -> n(0, value.toDouble())
            is Vec2 -> { n(0, value.x.toDouble()); n(1, value.y.toDouble()) }
            is Vec3 -> { n(0, value.x.toDouble()); n(1, value.y.toDouble()); n(2, value.z.toDouble()) }
            is Vec4 -> { n(0, value.x.toDouble()); n(1, value.y.toDouble()); n(2, value.z.toDouble()); n(3, value.w.toDouble()) }
            is Mat4 -> for (i in 0 until 16) n(i, value[i / 4, i % 4].toDouble())
        }
    }
}
