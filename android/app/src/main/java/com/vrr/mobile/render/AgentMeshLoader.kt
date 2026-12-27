package com.vrr.mobile.render

import android.content.res.AssetManager
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.opengl.GLES30 as GL
import android.opengl.GLUtils
import android.util.Log
import java.nio.ByteBuffer
import java.nio.ByteOrder

internal object AgentMeshLoader {
    const val STRIDE = 32
    private const val HEADER_SIZE = 48
    private const val TEXTURE_MAX_ANISOTROPY_EXT = 0x84FE
    private const val MAX_TEXTURE_MAX_ANISOTROPY_EXT = 0x84FF

    data class Mesh(
        val vertices: ByteBuffer,
        val indices: ByteBuffer,
        val vertexCount: Int,
        val indexCount: Int,
        val headCenterY: Double,
        val texture: Int = 0,
    )

    fun load(assets: AssetManager): Mesh = try {
        val mesh = assets.open("agents/ct_sas.vrrmesh").use { readMesh(it.readBytes()) }
        mesh.copy(texture = loadTexture(assets))
    } catch (failure: Exception) {
        Log.w("VrrRenderer", "CT SAS asset load failed, using procedural mesh", failure)
        proceduralHumanoid()
    }

    private fun readMesh(bytes: ByteArray): Mesh {
        require(bytes.size >= HEADER_SIZE && String(bytes, 0, 8, Charsets.US_ASCII) == "VRRMESH1")
        val data = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
        val vertexCount = data.getInt(8)
        val indexCount = data.getInt(12)
        val headCenterY = data.getFloat(16)
        require(vertexCount in 1..250_000 && indexCount in 1..750_000 && indexCount % 3 == 0)
        require(headCenterY.isFinite() && headCenterY > 0.5f && headCenterY < 5f)
        val vertexBytes = vertexCount * STRIDE
        val indexBytes = indexCount * Int.SIZE_BYTES
        require(bytes.size == HEADER_SIZE + vertexBytes + indexBytes)

        data.position(HEADER_SIZE)
        val vertices = direct(vertexBytes)
        repeat(vertexBytes / Float.SIZE_BYTES) {
            val value = data.getFloat()
            require(value.isFinite())
            vertices.putFloat(value)
        }
        val indices = direct(indexBytes)
        repeat(indexCount) {
            val index = data.getInt()
            require(index in 0 until vertexCount)
            indices.putInt(index)
        }
        vertices.flip()
        indices.flip()
        return Mesh(vertices, indices, vertexCount, indexCount, headCenterY.toDouble())
    }

    private fun loadTexture(assets: AssetManager): Int {
        val options = BitmapFactory.Options().apply {
            inPremultiplied = false
            inScaled = false
            inPreferredConfig = Bitmap.Config.ARGB_8888
        }
        val bitmap = assets.open("agents/ct_sas.png").use {
            checkNotNull(BitmapFactory.decodeStream(it, null, options))
        }
        val names = IntArray(1)
        try {
            check(bitmap.width == 2048 && bitmap.height == 2048 && bitmap.config == Bitmap.Config.ARGB_8888)
            GL.glGenTextures(1, names, 0)
            GL.glBindTexture(GL.GL_TEXTURE_2D, names[0])
            GLUtils.texImage2D(GL.GL_TEXTURE_2D, 0, GL.GL_RGBA, bitmap, GL.GL_UNSIGNED_BYTE, 0)
            GL.glGenerateMipmap(GL.GL_TEXTURE_2D)
            GL.glTexParameteri(GL.GL_TEXTURE_2D, GL.GL_TEXTURE_MIN_FILTER, GL.GL_LINEAR_MIPMAP_LINEAR)
            GL.glTexParameteri(GL.GL_TEXTURE_2D, GL.GL_TEXTURE_MAG_FILTER, GL.GL_LINEAR)
            GL.glTexParameteri(GL.GL_TEXTURE_2D, GL.GL_TEXTURE_WRAP_S, GL.GL_CLAMP_TO_EDGE)
            GL.glTexParameteri(GL.GL_TEXTURE_2D, GL.GL_TEXTURE_WRAP_T, GL.GL_CLAMP_TO_EDGE)
            val extensionCount = IntArray(1)
            GL.glGetIntegerv(GL.GL_NUM_EXTENSIONS, extensionCount, 0)
            val anisotropic = (0 until extensionCount[0]).any {
                GL.glGetStringi(GL.GL_EXTENSIONS, it) == "GL_EXT_texture_filter_anisotropic"
            }
            if (anisotropic) {
                val maximum = FloatArray(1)
                GL.glGetFloatv(MAX_TEXTURE_MAX_ANISOTROPY_EXT, maximum, 0)
                GL.glTexParameterf(GL.GL_TEXTURE_2D, TEXTURE_MAX_ANISOTROPY_EXT, minOf(8f, maximum[0]))
            }
            val error = GL.glGetError()
            check(error == GL.GL_NO_ERROR && names[0] != 0) { "CT texture upload: GL error ${error.toString(16)}" }
            return names[0]
        } catch (failure: Exception) {
            GL.glDeleteTextures(1, names, 0)
            throw failure
        } finally {
            bitmap.recycle()
        }
    }

    private fun proceduralHumanoid(): Mesh {
        val totalHeight = 1.80f
        val faces = arrayOf(
            intArrayOf(1, 0, 3, 2), intArrayOf(4, 5, 6, 7), intArrayOf(0, 4, 7, 3),
            intArrayOf(5, 1, 2, 6), intArrayOf(3, 7, 6, 2), intArrayOf(4, 0, 1, 5),
        )
        val normals = arrayOf(
            floatArrayOf(0f, 0f, -1f), floatArrayOf(0f, 0f, 1f), floatArrayOf(-1f, 0f, 0f),
            floatArrayOf(1f, 0f, 0f), floatArrayOf(0f, 1f, 0f), floatArrayOf(0f, -1f, 0f),
        )
        val triangles = intArrayOf(0, 1, 2, 0, 2, 3)
        val vertices = direct(18 * 24 * STRIDE)
        val indices = direct(18 * 36 * Int.SIZE_BYTES)

        fun box(x0: Float, y0: Float, z0: Float, x1: Float, y1: Float, z1: Float) {
            val corners = arrayOf(
                floatArrayOf(x0, y0, z0), floatArrayOf(x1, y0, z0), floatArrayOf(x1, y1, z0),
                floatArrayOf(x0, y1, z0), floatArrayOf(x0, y0, z1), floatArrayOf(x1, y0, z1),
                floatArrayOf(x1, y1, z1), floatArrayOf(x0, y1, z1),
            )
            for ((face, cornerIndices) in faces.withIndex()) {
                val first = vertices.position() / STRIDE
                for ((i, cornerIndex) in cornerIndices.withIndex()) {
                    val corner = corners[cornerIndex]
                    for (coordinate in corner) vertices.putFloat(coordinate)
                    for (coordinate in normals[face]) vertices.putFloat(coordinate)
                    vertices.putFloat(if (i == 1 || i == 2) 1f else 0f).putFloat(corner[1] / totalHeight)
                }
                for (index in triangles) indices.putInt(first + index)
            }
        }
        fun paired(inner: Float, outer: Float, y0: Float, y1: Float, z0: Float, z1: Float) {
            box(inner, y0, z0, outer, y1, z1)
            box(-outer, y0, z0, -inner, y1, z1)
        }

        paired(0.035f, 0.185f, 0f, 0.17f, -0.15f, 0.09f)
        paired(0.05f, 0.175f, 0.15f, 0.51f, -0.07f, 0.085f)
        paired(0.025f, 0.19f, 0.49f, 0.93f, -0.095f, 0.105f)
        box(-0.19f, 0.83f, -0.10f, 0.19f, 1.02f, 0.115f)
        box(-0.215f, 0.98f, -0.12f, 0.215f, 1.43f, 0.13f)
        box(-0.18f, 1.03f, -0.155f, 0.18f, 1.38f, -0.11f)
        paired(0.195f, 0.29f, 1.29f, 1.43f, -0.085f, 0.095f)
        paired(0.22f, 0.32f, 1.10f, 1.34f, -0.09f, 0.075f)
        paired(0.23f, 0.315f, 0.88f, 1.12f, -0.13f, 0.015f)
        box(-0.055f, 1.42f, -0.045f, 0.055f, 1.53f, 0.055f)
        box(-0.09f, 1.49f, -0.09f, 0.09f, 1.75f, 0.095f)
        box(-0.11f, 1.67f, -0.102f, 0.11f, totalHeight, 0.11f)
        val vertexCount = vertices.position() / STRIDE
        val indexCount = indices.position() / Int.SIZE_BYTES
        vertices.flip()
        indices.flip()
        return Mesh(vertices, indices, vertexCount, indexCount, 1.60f.toDouble())
    }

    private fun direct(size: Int) = ByteBuffer.allocateDirect(size).order(ByteOrder.nativeOrder())
}
