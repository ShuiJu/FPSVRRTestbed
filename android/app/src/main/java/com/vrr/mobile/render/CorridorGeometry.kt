package com.vrr.mobile.render

import java.nio.ByteBuffer
import java.nio.ByteOrder

internal object CorridorGeometry {
    const val STRIDE = 36
    const val VERTEX_COUNT = 780

    fun build(): ByteBuffer {
        val vertices = ByteBuffer.allocateDirect(VERTEX_COUNT * STRIDE).order(ByteOrder.nativeOrder())
        val triangles = intArrayOf(0, 1, 2, 0, 2, 3)

        fun quad(material: Float, nx: Float, ny: Float, nz: Float, vararg corners: FloatArray) {
            for (i in triangles) {
                for (coordinate in corners[i]) vertices.putFloat(coordinate)
                vertices.putFloat(nx).putFloat(ny).putFloat(nz)
                vertices.putFloat(if (i == 1 || i == 2) 1f else 0f)
                vertices.putFloat(if (i >= 2) 1f else 0f)
                vertices.putFloat(material)
            }
        }

        fun point(x: Float, y: Float, z: Float) = floatArrayOf(x, y, z)

        fun front(material: Float, x0: Float, x1: Float, y0: Float, y1: Float, z: Float) =
            quad(material, 0f, 0f, -1f, point(x0, y0, z), point(x1, y0, z), point(x1, y1, z), point(x0, y1, z))

        fun box(material: Float, x0: Float, y0: Float, z0: Float, x1: Float, y1: Float, z1: Float) {
            val a = point(x0, y0, z0)
            val b = point(x1, y0, z0)
            val c = point(x1, y1, z0)
            val d = point(x0, y1, z0)
            val e = point(x0, y0, z1)
            val f = point(x1, y0, z1)
            val g = point(x1, y1, z1)
            val h = point(x0, y1, z1)
            quad(material, 0f, 0f, -1f, a, b, c, d)
            quad(material, -1f, 0f, 0f, e, a, d, h)
            quad(material, 1f, 0f, 0f, b, f, g, c)
            quad(material, 0f, 1f, 0f, h, g, c, d)
            quad(material, 0f, -1f, 0f, a, b, f, e)
        }

        quad(0f, 0f, 1f, 0f, point(-6f, 0f, 50f), point(6f, 0f, 50f), point(6f, 0f, 0f), point(-6f, 0f, 0f))
        quad(5f, 0f, -1f, 0f, point(-6f, 7f, 0f), point(6f, 7f, 0f), point(6f, 7f, 50f), point(-6f, 7f, 50f))
        quad(1f, 1f, 0f, 0f, point(-6f, 0f, 50f), point(-6f, 0f, 0f), point(-6f, 7f, 0f), point(-6f, 7f, 50f))
        quad(1f, -1f, 0f, 0f, point(6f, 0f, 0f), point(6f, 0f, 50f), point(6f, 7f, 50f), point(6f, 7f, 0f))
        front(6f, -6f, 6f, 0f, 7f, 50f)

        front(1f, -6f, -2.5f, 0f, 7f, 15f)
        front(1f, 2.5f, 6f, 0f, 7f, 15f)
        front(1f, -2.5f, 2.5f, 3f, 7f, 15f)
        front(2f, -2.5f, -0.05f, 0f, 3f, 14.98f)
        front(2f, 0.05f, 2.5f, 0f, 3f, 14.98f)

        box(8f, -2.7f, 3f, 14.9f, 2.7f, 3.35f, 15.05f)
        box(8f, -2.7f, 0f, 14.9f, -2.5f, 3f, 15.05f)
        box(8f, 2.5f, 0f, 14.9f, 2.7f, 3f, 15.05f)

        for (k in 1..9) {
            val z = (k * 5).toFloat()
            box(7f, -6f, 6.62f, z - 0.16f, 6f, 7f, z + 0.16f)
        }
        for (z in intArrayOf(5, 10, 15, 25, 35, 40)) {
            box(3f, -5.85f, 0f, z - 0.20f, -5.45f, 3.8f, z + 0.20f)
            box(3f, 5.45f, 0f, z - 0.20f, 5.85f, 3.8f, z + 0.20f)
        }
        check(vertices.position() == vertices.capacity())
        vertices.flip()
        return vertices
    }
}
