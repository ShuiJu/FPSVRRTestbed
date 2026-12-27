package com.vrr.mobile.render

import android.content.res.AssetManager
import android.opengl.GLES30 as GL
import com.vrr.mobile.core.CameraGuide
import com.vrr.mobile.core.GuideQuad
import com.vrr.mobile.core.Point3
import com.vrr.mobile.core.SceneMath
import com.vrr.mobile.core.SceneMode
import java.nio.ByteBuffer

internal class RangeRenderer(assets: AssetManager) {
    private val sceneProgram = program(RangeShaders.sceneVertex, RangeShaders.sceneFragment)
    private val guideProgram = program(RangeShaders.guideVertex, RangeShaders.guideFragment)
    private val crosshairProgram = program(RangeShaders.crosshairVertex, RangeShaders.crosshairFragment)
    private val viewProjLocation = GL.glGetUniformLocation(sceneProgram, "uViewProj")
    private val instanceLocation = GL.glGetUniformLocation(sceneProgram, "uInstanceOffset")
    private val guideRectLocation = GL.glGetUniformLocation(guideProgram, "uRect")
    private val guideColorLocation = GL.glGetUniformLocation(guideProgram, "uColor")
    private val viewportLocation = GL.glGetUniformLocation(crosshairProgram, "uViewport")

    private val vaos = IntArray(3)
    private val buffers = IntArray(3)
    private val agent = AgentMeshLoader.load(assets)
    private val viewProjection = FloatArray(16)
    private var projection = SceneMath.projection(1.0)
    private var viewportWidth = 1f
    private var viewportHeight = 1f
    private var guideQuads: List<GuideQuad> = emptyList()
    var horizontalFovDeg = SceneMath.horizontalFovDeg(1.0)
        private set

    val assetDescription: String
        get() = "ctAsset=${if (agent.texture != 0) "loaded" else "procedural"} " +
            "vertices=${agent.vertexCount} indices=${agent.indexCount}"

    init {
        GL.glClearColor(0.30f, 0.30f, 0.30f, 1f)
        GL.glDisable(GL.GL_CULL_FACE)
        GL.glDepthFunc(GL.GL_LESS)

        GL.glGenVertexArrays(vaos.size, vaos, 0)
        GL.glGenBuffers(buffers.size, buffers, 0)

        GL.glBindVertexArray(vaos[0])
        upload(GL.GL_ARRAY_BUFFER, buffers[0], CorridorGeometry.build())
        positionNormalUv(CorridorGeometry.STRIDE)
        attribute(3, 1, CorridorGeometry.STRIDE, 32)

        GL.glBindVertexArray(vaos[1])
        upload(GL.GL_ARRAY_BUFFER, buffers[1], agent.vertices)
        positionNormalUv(AgentMeshLoader.STRIDE)
        upload(GL.GL_ELEMENT_ARRAY_BUFFER, buffers[2], agent.indices)
        GL.glBindVertexArray(0)

        GL.glUseProgram(sceneProgram)
        GL.glUniform4f(GL.glGetUniformLocation(sceneProgram, "uLightDir"), 0.35f, 0.85f, -0.40f, 0f)
        GL.glUniform1i(GL.glGetUniformLocation(sceneProgram, "uCtTex"), 0)
        GL.glUniform1i(GL.glGetUniformLocation(sceneProgram, "uTextured"), if (agent.texture != 0) 1 else 0)
        GL.glActiveTexture(GL.GL_TEXTURE0)
        GL.glBindTexture(GL.GL_TEXTURE_2D, agent.texture)

        val error = GL.glGetError()
        check(error == GL.GL_NO_ERROR) { "Scene setup: GL error ${error.toString(16)}" }
    }

    fun resize(width: Int, height: Int, displayLandscape: Boolean) {
        viewportWidth = width.toFloat()
        viewportHeight = height.toFloat()
        val aspect = width.toDouble() / height
        projection = SceneMath.projection(aspect)
        horizontalFovDeg = SceneMath.horizontalFovDeg(aspect)
        guideQuads = CameraGuide.buildQuads(width.toDouble(), height.toDouble(), displayLandscape)
        GL.glViewport(0, 0, width, height)
        GL.glUseProgram(crosshairProgram)
        GL.glUniform2f(viewportLocation, viewportWidth, viewportHeight)
    }

    fun draw(mode: SceneMode, timeSec: Double, cameraGuide: Boolean) {
        val near = SceneMath.nearMoving(timeSec)
        val camera = SceneMath.camera(mode, near)
        SceneMath.viewProjection(projection, camera, viewProjection)

        GL.glClear(GL.GL_COLOR_BUFFER_BIT or GL.GL_DEPTH_BUFFER_BIT)
        GL.glEnable(GL.GL_DEPTH_TEST)
        GL.glUseProgram(sceneProgram)
        GL.glUniformMatrix4fv(viewProjLocation, 1, false, viewProjection, 0)
        GL.glUniform4f(instanceLocation, 0f, 0f, 0f, 1f)
        GL.glBindVertexArray(vaos[0])
        GL.glDrawArrays(GL.GL_TRIANGLES, 0, CorridorGeometry.VERTEX_COUNT)

        GL.glBindVertexArray(vaos[1])
        // The corridor draw can leave its enabled attribute 3 with an unspecified current value.
        GL.glVertexAttrib1f(3, 9f)
        drawAgent(SceneMath.nearStatic)
        drawAgent(SceneMath.midStatic)
        drawAgent(near)
        drawAgent(SceneMath.midMoving(timeSec))

        GL.glDisable(GL.GL_DEPTH_TEST)
        GL.glBindVertexArray(vaos[2])
        if (cameraGuide && guideQuads.isNotEmpty()) {
            GL.glUseProgram(guideProgram)
            for (q in guideQuads) {
                val x0 = (q.x0 / viewportWidth) * 2f - 1f
                val x1 = (q.x1 / viewportWidth) * 2f - 1f
                val y0 = 1f - (q.y0 / viewportHeight) * 2f
                val y1 = 1f - (q.y1 / viewportHeight) * 2f
                GL.glUniform4f(guideRectLocation, x0, y0, x1, y1)
                GL.glUniform4f(guideColorLocation, q.r, q.g, q.b, q.a)
                GL.glDrawArrays(GL.GL_TRIANGLE_STRIP, 0, 4)
            }
        }
        GL.glUseProgram(crosshairProgram)
        GL.glDrawArrays(GL.GL_TRIANGLE_STRIP, 0, 4)
    }

    private fun drawAgent(head: Point3) {
        val scale = SceneMath.agentScale(head, agent.headCenterY).toFloat()
        GL.glUniform4f(instanceLocation, head.x.toFloat(), 0f, head.z.toFloat(), scale)
        GL.glDrawElements(GL.GL_TRIANGLES, agent.indexCount, GL.GL_UNSIGNED_INT, 0)
    }

    private fun upload(target: Int, name: Int, data: ByteBuffer) {
        GL.glBindBuffer(target, name)
        GL.glBufferData(target, data.remaining(), data, GL.GL_STATIC_DRAW)
    }

    private fun positionNormalUv(stride: Int) {
        attribute(0, 3, stride, 0)
        attribute(1, 3, stride, 12)
        attribute(2, 2, stride, 24)
    }

    private fun attribute(index: Int, components: Int, stride: Int, offset: Int) {
        GL.glEnableVertexAttribArray(index)
        GL.glVertexAttribPointer(index, components, GL.GL_FLOAT, false, stride, offset)
    }

    private fun compile(type: Int, source: String): Int {
        val shader = GL.glCreateShader(type)
        GL.glShaderSource(shader, source)
        GL.glCompileShader(shader)
        val status = IntArray(1)
        GL.glGetShaderiv(shader, GL.GL_COMPILE_STATUS, status, 0)
        check(status[0] == GL.GL_TRUE) { GL.glGetShaderInfoLog(shader) }
        return shader
    }

    private fun program(vertex: String, fragment: String): Int {
        val vs = compile(GL.GL_VERTEX_SHADER, vertex)
        val fs = compile(GL.GL_FRAGMENT_SHADER, fragment)
        val program = GL.glCreateProgram()
        GL.glAttachShader(program, vs)
        GL.glAttachShader(program, fs)
        GL.glLinkProgram(program)
        GL.glDeleteShader(vs)
        GL.glDeleteShader(fs)
        val status = IntArray(1)
        GL.glGetProgramiv(program, GL.GL_LINK_STATUS, status, 0)
        check(status[0] == GL.GL_TRUE) { GL.glGetProgramInfoLog(program) }
        return program
    }
}
