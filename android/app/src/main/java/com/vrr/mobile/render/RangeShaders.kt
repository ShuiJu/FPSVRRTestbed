package com.vrr.mobile.render

internal object RangeShaders {
    val sceneVertex = """
        #version 300 es
        precision highp float;
        precision highp int;

        layout(location = 0) in vec3 aPosition;
        layout(location = 1) in vec3 aNormal;
        layout(location = 2) in vec2 aUv;
        layout(location = 3) in float aMat;
        uniform mat4 uViewProj;
        uniform vec4 uInstanceOffset;
        out vec3 vWorld;
        out vec3 vNormal;
        out vec2 vUv;
        flat out float vMat;

        void main() {
            vWorld = aPosition * uInstanceOffset.w + uInstanceOffset.xyz;
            gl_Position = uViewProj * vec4(vWorld, 1.0);
            vNormal = aNormal;
            vUv = aUv;
            vMat = aMat;
        }
    """.trimIndent()

    val sceneFragment = """
        #version 300 es
        precision highp float;
        precision highp int;

        in vec3 vWorld;
        in vec3 vNormal;
        in vec2 vUv;
        flat in float vMat;
        uniform sampler2D uCtTex;
        uniform bool uTextured;
        uniform vec4 uLightDir;
        out vec4 outColor;

        void main() {
            int mat = int(vMat + 0.5);
            vec3 wp = vWorld;
            vec3 base = vec3(0.5);

            if (mat == 0) {
                // Floor: checker tiles + 1 m grid + 5/15/40 m distance bands + center line.
                vec2 g = wp.xz;
                vec2 fw = max(fwidth(g), vec2(1e-5, 1e-5));
                vec2 cell = floor(g);
                float checker = mod(abs(cell.x + cell.y), 2.0);
                base = mix(vec3(0.46, 0.46, 0.48), vec3(0.54, 0.54, 0.56), checker);
                vec2 lineM = 0.5 - abs(fract(g) - 0.5);
                float lx = 1.0 - smoothstep(0.035, 0.035 + 1.5 * fw.x, lineM.x);
                float ly = 1.0 - smoothstep(0.035, 0.035 + 1.5 * fw.y, lineM.y);
                base = mix(base, vec3(0.74, 0.74, 0.76), max(lx, ly));
                float dz = min(min(abs(wp.z - 5.0), abs(wp.z - 15.0)), abs(wp.z - 40.0));
                float band = 1.0 - smoothstep(0.06, 0.06 + 1.5 * fw.y, dz);
                base = mix(base, vec3(0.86, 0.46, 0.10), band);
                float cl = 1.0 - smoothstep(0.025, 0.025 + 1.5 * fw.x, abs(wp.x));
                base = mix(base, vec3(0.82, 0.82, 0.84), cl * 0.9);
            } else if (mat == 1) {
                // Wall: brick pattern with mortar lines.
                float bx = wp.z;
                float by = wp.y;
                const float rowH = 0.32;
                const float brickW = 0.64;
                float row = floor(by / rowH);
                float xo = bx + mod(abs(row), 2.0) * (brickW * 0.5);
                vec2 q = vec2(xo / brickW, by / rowH);
                vec2 fr = fract(q);
                vec2 fw = max(fwidth(q), vec2(1e-5, 1e-5));
                vec2 dEdge = min(fr, 1.0 - fr);
                float mx = smoothstep(0.015, 0.015 + fw.x * 2.0, dEdge.x);
                float my = smoothstep(0.025, 0.025 + fw.y * 2.0, dEdge.y);
                float mort = 1.0 - min(mx, my);
                vec2 cellId = vec2(floor(xo / brickW), row);
                float tone = fract(sin(dot(cellId, vec2(12.9898, 78.233))) * 43758.5453);
                vec3 brick = mix(vec3(0.52, 0.47, 0.42), vec3(0.62, 0.56, 0.49), tone);
                base = mix(brick, vec3(0.26, 0.26, 0.28), mort * 0.95);
            } else if (mat == 2) {
                // Door panels: grooved metal with orange top trim and dark kick plate.
                float fwx = max(fwidth(wp.x) * 3.3333, 1e-5);
                float gx = fract(wp.x * 3.3333);
                float e = min(gx, 1.0 - gx);
                float gr = 1.0 - smoothstep(0.035, 0.035 + fwx * 2.0, e);
                float alt = step(0.5, fract(wp.x * 0.6667));
                base = mix(vec3(0.60, 0.62, 0.66), vec3(0.52, 0.54, 0.58), alt);
                base = mix(base, vec3(0.24, 0.24, 0.28), gr * 0.9);
                base = mix(base, vec3(0.30, 0.30, 0.33), step(wp.y, 0.22));
                float fwy = max(fwidth(wp.y), 1e-5);
                base = mix(base, vec3(0.80, 0.44, 0.10), smoothstep(2.86 - fwy, 2.86, wp.y));
            } else if (mat == 3) {
                // Ruler pillar: alternating black / white stripes every 0.12 m, orange band each 1 m.
                float y = wp.y;
                float fwy = max(fwidth(y), 1e-5);
                float s = 0.5 + 0.5 * sin(y * 3.14159265 / 0.12);
                float t = smoothstep(0.42, 0.58, s + (fwy / 0.12) * 0.15);
                vec3 col = mix(vec3(0.14, 0.14, 0.15), vec3(0.86, 0.86, 0.84), t);
                float ry = fract(y);
                float dring = min(ry, 1.0 - ry);
                float orange = 1.0 - smoothstep(0.035, 0.035 + fwy * 2.0, dring);
                base = mix(col, vec3(0.88, 0.44, 0.09), orange);
            } else if (mat == 4) {
                // Target board: white face, dark rings, orange bullseye, dark header.
                vec2 p = (vUv - 0.5) * 2.0;
                float r = length(p);
                base = vec3(0.84, 0.84, 0.82);
                float ring1 = smoothstep(0.60, 0.62, r) * (1.0 - smoothstep(0.68, 0.70, r));
                base = mix(base, vec3(0.10, 0.10, 0.11), ring1);
                float center = 1.0 - smoothstep(0.16, 0.18, r);
                base = mix(base, vec3(0.90, 0.30, 0.05), center);
                float ring2 = smoothstep(0.86, 0.88, r);
                base = mix(base, vec3(0.12, 0.12, 0.13), ring2);
                float head = smoothstep(0.80, 0.815, vUv.y) * (1.0 - smoothstep(0.90, 0.915, vUv.y));
                base = mix(base, vec3(0.14, 0.14, 0.15), head);
            } else if (mat == 5) {
                // Ceiling: large panels with grid seams.
                vec2 g = wp.xz / 2.0;
                vec2 fw = max(fwidth(g), vec2(1e-5, 1e-5));
                vec2 cell = floor(g);
                float c = mod(abs(cell.x + cell.y), 2.0);
                base = mix(vec3(0.62, 0.63, 0.66), vec3(0.68, 0.69, 0.72), c);
                vec2 lineM = 0.5 - abs(fract(g) - 0.5);
                float lx = 1.0 - smoothstep(0.02, 0.02 + fw.x * 2.0, lineM.x);
                float ly = 1.0 - smoothstep(0.02, 0.02 + fw.y * 2.0, lineM.y);
                base = mix(base, vec3(0.42, 0.43, 0.46), max(lx, ly));
            } else if (mat == 6) {
                // Back wall visible through the door gap: bright vertical bands.
                float s = fract(wp.x / 1.5);
                float fws = max(fwidth(wp.x) / 1.5, 1e-5);
                float e = min(s, 1.0 - s);
                float seam = 1.0 - smoothstep(0.0, 0.0 + fws * 2.0, e);
                base = mix(vec3(0.72, 0.72, 0.74), vec3(0.62, 0.64, 0.68), step(0.5, s));
                base = mix(base, vec3(0.30, 0.30, 0.32), seam);
            } else if (mat == 7) {
                // Ceiling beam: steel with vertical seams.
                float fwz = max(fwidth(wp.z) * 2.0, 1e-5);
                float s = fract(wp.z * 2.0);
                float e = min(s, 1.0 - s);
                float seam = 1.0 - smoothstep(0.06, 0.06 + fwz * 2.0, e);
                base = mix(vec3(0.56, 0.58, 0.62), vec3(0.34, 0.36, 0.40), seam);
            } else if (mat == 8) {
                // Door frame / trim.
                base = vec3(0.84, 0.47, 0.10);
            } else if (mat == 9) {
                if (uTextured) {
                    base = texture(uCtTex, vUv).rgb;
                } else {
                    float y = vUv.y;
                    base = y < 0.09 ? vec3(0.12, 0.14, 0.16) : y < 0.56 ? vec3(0.22, 0.28, 0.37) :
                           y < 0.83 ? vec3(0.16, 0.20, 0.26) : vec3(0.26, 0.30, 0.34);
                }
            }

            float lightDot = dot(normalize(vNormal), normalize(uLightDir.xyz));
            if (mat == 9) {
                float wrap = clamp(lightDot * 0.55 + 0.45, 0.0, 1.0);
                outColor = vec4(clamp(base * (0.48 + 0.52 * wrap), 0.0, 1.0), 1.0);
            } else {
                float ndl = clamp(lightDot, 0.0, 1.0);
                vec3 lit = base * (vec3(0.60) + 0.40 * ndl);
                outColor = vec4(clamp(lit, 0.0, 1.0), 1.0);
            }
        }
    """.trimIndent()

    val crosshairVertex = """
        #version 300 es
        precision highp float;
        precision highp int;

        uniform vec2 uViewport;

        void main() {
            vec2 corner = vec2((gl_VertexID & 1) == 0 ? -1.0 : 1.0,
                               (gl_VertexID & 2) == 0 ? -1.0 : 1.0);
            gl_Position = vec4(corner * 18.0 / uViewport, 0.0, 1.0);
        }
    """.trimIndent()

    val crosshairFragment = """
        #version 300 es
        precision highp float;
        precision highp int;

        uniform vec2 uViewport;
        out vec4 outColor;

        bool arm(vec2 p, float outline) {
            float halfThickness = 1.0 + outline;
            bool narrow = p.y >= -halfThickness && p.y < halfThickness;
            bool left = p.x >= -8.0 - outline && p.x < -3.0 + outline;
            bool right = p.x >= 3.0 - outline && p.x < 8.0 + outline;
            return narrow && (left || right);
        }

        void main() {
            vec2 p = gl_FragCoord.xy - uViewport * 0.5;
            if (arm(p, 0.0) || arm(p.yx, 0.0)) {
                outColor = vec4(0.0, 1.0, 96.0 / 255.0, 1.0);
            } else if (arm(p, 1.0) || arm(p.yx, 1.0)) {
                outColor = vec4(0.0, 0.0, 0.0, 1.0);
            } else {
                discard;
            }
        }
    """.trimIndent()

    val guideVertex = """
        #version 300 es
        precision highp float;
        precision highp int;

        uniform vec4 uRect;

        void main() {
            vec2 uv = vec2((gl_VertexID & 1) == 0 ? 0.0 : 1.0,
                           (gl_VertexID & 2) == 0 ? 0.0 : 1.0);
            gl_Position = vec4(mix(uRect.xy, uRect.zw, uv), 0.0, 1.0);
        }
    """.trimIndent()

    val guideFragment = """
        #version 300 es
        precision highp float;
        precision highp int;

        uniform vec4 uColor;
        out vec4 outColor;

        void main() {
            outColor = uColor;
        }
    """.trimIndent()
}
