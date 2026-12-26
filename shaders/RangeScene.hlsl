cbuffer SceneParams : register(b0) {
    row_major float4x4 g_ViewProj;
    float4 g_CamTime;        // xyz = camera world pos, w = time seconds
    float4 g_Params;         // lighting preset, faction (CT=0, T=1), textured agent, material override
    float4 g_LightDir;       // xyz = normalized direction toward light
    float4 g_InstanceOffset; // xyz = world foot offset, w = uniform scale
    float4 g_InstanceState; // x = practice hitMix, yzw = optional box extents
};
Texture2D g_CtTex : register(t0);
Texture2D g_TTex : register(t1);
SamplerState g_Sampler : register(s0);

struct VSInput {
    float3 pos    : POSITION;
    float3 normal : NORMAL;
    float2 uv     : TEXCOORD0;
    float  mat    : MATERIAL;
};

struct VSOutput {
    float4 pos     : SV_Position;
    float3 world   : WORLDPOS;
    float3 normal  : NORMAL;
    float2 uv      : TEXCOORD0;
    nointerpolation float mat : MATERIAL;
};

VSOutput VSMain(VSInput vin) {
    float3 scale = g_InstanceState.y > 0 ? g_InstanceState.yzw : g_InstanceOffset.www;
    float3 p = vin.pos * scale + g_InstanceOffset.xyz;
    VSOutput o;
    o.pos = mul(float4(p, 1.0), g_ViewProj);
    o.world = p;
    o.normal = vin.normal;
    o.uv = vin.uv;
    o.mat = (g_Params.w > 0.5) ? g_Params.w : vin.mat;
    return o;
}

float4 PSMain(VSOutput i) : SV_Target {
    int mat = (int)(i.mat + 0.5);
    if (mat == 11) return float4(96.0/255.0, 96.0/255.0, 96.0/255.0, 1.0);
    if (mat == 12) return float4(lerp(float3(0.94, 0.39, 0.10), float3(1, 1, 1), g_InstanceState.x), 1.0);
    float3 wp = i.world;
    float3 base = float3(0.5, 0.5, 0.5);

    if (mat == 0) {
        // Floor: checker tiles + 1 m grid + 5/15/40 m distance bands + center line.
        float2 g = wp.xz;
        float2 fw = max(fwidth(g), float2(1e-5, 1e-5));
        float2 cell = floor(g);
        float checker = fmod(abs(cell.x + cell.y), 2.0);
        base = lerp(float3(0.46, 0.46, 0.48), float3(0.54, 0.54, 0.56), checker);
        float2 lineM = 0.5 - abs(frac(g) - 0.5);
        float lx = 1.0 - smoothstep(0.035, 0.035 + 1.5 * fw.x, lineM.x);
        float ly = 1.0 - smoothstep(0.035, 0.035 + 1.5 * fw.y, lineM.y);
        base = lerp(base, float3(0.74, 0.74, 0.76), max(lx, ly));
        float dz = min(min(abs(wp.z - 5.0), abs(wp.z - 15.0)), abs(wp.z - 40.0));
        float band = 1.0 - smoothstep(0.06, 0.06 + 1.5 * fw.y, dz);
        base = lerp(base, float3(0.86, 0.46, 0.10), band);
        float cl = 1.0 - smoothstep(0.025, 0.025 + 1.5 * fw.x, abs(wp.x));
        base = lerp(base, float3(0.82, 0.82, 0.84), cl * 0.9);
    } else if (mat == 1) {
        // Wall: brick pattern with mortar lines.
        float bx = wp.z;
        float by = wp.y;
        const float rowH = 0.32;
        const float brickW = 0.64;
        float row = floor(by / rowH);
        float xo = bx + fmod(abs(row), 2.0) * (brickW * 0.5);
        float2 q = float2(xo / brickW, by / rowH);
        float2 fr = frac(q);
        float2 fw = max(fwidth(q), float2(1e-5, 1e-5));
        float2 dEdge = min(fr, 1.0 - fr);
        float mx = smoothstep(0.015, 0.015 + fw.x * 2.0, dEdge.x);
        float my = smoothstep(0.025, 0.025 + fw.y * 2.0, dEdge.y);
        float mort = 1.0 - min(mx, my);
        float2 cellId = float2(floor(xo / brickW), row);
        float tone = frac(sin(dot(cellId, float2(12.9898, 78.233))) * 43758.5453);
        float3 brick = lerp(float3(0.52, 0.47, 0.42), float3(0.62, 0.56, 0.49), tone);
        base = lerp(brick, float3(0.26, 0.26, 0.28), mort * 0.95);
    } else if (mat == 2) {
        // Door panels: grooved metal with orange top trim and dark kick plate.
        float fwx = max(fwidth(wp.x) * 3.3333, 1e-5);
        float gx = frac(wp.x * 3.3333);
        float e = min(gx, 1.0 - gx);
        float gr = 1.0 - smoothstep(0.035, 0.035 + fwx * 2.0, e);
        float alt = step(0.5, frac(wp.x * 0.6667));
        base = lerp(float3(0.60, 0.62, 0.66), float3(0.52, 0.54, 0.58), alt);
        base = lerp(base, float3(0.24, 0.24, 0.28), gr * 0.9);
        base = lerp(base, float3(0.30, 0.30, 0.33), step(wp.y, 0.22));
        float fwy = max(fwidth(wp.y), 1e-5);
        base = lerp(base, float3(0.80, 0.44, 0.10), smoothstep(2.86 - fwy, 2.86, wp.y));
    } else if (mat == 3) {
        // Ruler pillar: alternating black / white stripes every 0.12 m, orange band each 1 m.
        float y = wp.y;
        float fwy = max(fwidth(y), 1e-5);
        float s = 0.5 + 0.5 * sin(y * 3.14159265 / 0.12);
        float t = smoothstep(0.42, 0.58, s + (fwy / 0.12) * 0.15);
        float3 col = lerp(float3(0.14, 0.14, 0.15), float3(0.86, 0.86, 0.84), t);
        float ry = frac(y);
        float dring = min(ry, 1.0 - ry);
        float orange = 1.0 - smoothstep(0.035, 0.035 + fwy * 2.0, dring);
        base = lerp(col, float3(0.88, 0.44, 0.09), orange);
    } else if (mat == 4) {
        // Target board: white face, dark rings, orange bullseye, dark header.
        float2 p = (i.uv - 0.5) * 2.0;
        float r = length(p);
        base = float3(0.84, 0.84, 0.82);
        float ring1 = smoothstep(0.60, 0.62, r) * (1.0 - smoothstep(0.68, 0.70, r));
        base = lerp(base, float3(0.10, 0.10, 0.11), ring1);
        float center = 1.0 - smoothstep(0.16, 0.18, r);
        base = lerp(base, float3(0.90, 0.30, 0.05), center);
        float ring2 = smoothstep(0.86, 0.88, r);
        base = lerp(base, float3(0.12, 0.12, 0.13), ring2);
        float head = smoothstep(0.80, 0.815, i.uv.y) * (1.0 - smoothstep(0.90, 0.915, i.uv.y));
        base = lerp(base, float3(0.14, 0.14, 0.15), head);
    } else if (mat == 5) {
        // Ceiling: large panels with grid seams.
        float2 g = wp.xz / 2.0;
        float2 fw = max(fwidth(g), float2(1e-5, 1e-5));
        float2 cell = floor(g);
        float c = fmod(abs(cell.x + cell.y), 2.0);
        base = lerp(float3(0.62, 0.63, 0.66), float3(0.68, 0.69, 0.72), c);
        float2 lineM = 0.5 - abs(frac(g) - 0.5);
        float lx = 1.0 - smoothstep(0.02, 0.02 + fw.x * 2.0, lineM.x);
        float ly = 1.0 - smoothstep(0.02, 0.02 + fw.y * 2.0, lineM.y);
        base = lerp(base, float3(0.42, 0.43, 0.46), max(lx, ly));
    } else if (mat == 6) {
        // Back wall visible through the door gap: bright vertical bands.
        float s = frac(wp.x / 1.5);
        float fws = max(fwidth(wp.x) / 1.5, 1e-5);
        float e = min(s, 1.0 - s);
        float seam = 1.0 - smoothstep(0.0, 0.0 + fws * 2.0, e);
        base = lerp(float3(0.72, 0.72, 0.74), float3(0.62, 0.64, 0.68), step(0.5, s));
        base = lerp(base, float3(0.30, 0.30, 0.32), seam);
    } else if (mat == 7) {
        // Ceiling beam: steel with vertical seams.
        float fwz = max(fwidth(wp.z) * 2.0, 1e-5);
        float s = frac(wp.z * 2.0);
        float e = min(s, 1.0 - s);
        float seam = 1.0 - smoothstep(0.06, 0.06 + fwz * 2.0, e);
        base = lerp(float3(0.56, 0.58, 0.62), float3(0.34, 0.36, 0.40), seam);
    } else if (mat == 8) {
        // Door frame / trim.
        base = float3(0.84, 0.47, 0.10);
    } else if (mat == 9 || mat == 10) {
        if (g_Params.z > 0.5) {
            base = mat == 9 ? g_CtTex.Sample(g_Sampler, i.uv).rgb : g_TTex.Sample(g_Sampler, i.uv).rgb;
        } else {
            // Fallback UV.y stores height from sole to helmet.
            float y = i.uv.y;
            if (mat == 9) {
                base = y < 0.09 ? float3(0.12, 0.14, 0.16) : y < 0.56 ? float3(0.22, 0.28, 0.37) :
                       y < 0.83 ? float3(0.16, 0.20, 0.26) : float3(0.26, 0.30, 0.34);
            } else {
                base = y < 0.09 ? float3(0.21, 0.19, 0.15) : y < 0.56 ? float3(0.37, 0.41, 0.28) :
                       y < 0.83 ? float3(0.50, 0.43, 0.31) : float3(0.61, 0.52, 0.38);
            }
        }
    }

    // The SDR calibration field bypasses this shader; do not apply its OETF to scene materials.
    float dim = 1.0;
    if (g_Params.x > 0.5) {
        if (mat == 9 || mat == 10) dim = 0.58;
        else if (mat == 4) dim = 0.50;
        else if (mat == 3) dim = 0.38;
        else if (mat == 8) dim = 0.30;
        else dim = 0.20;
    }
    base *= dim;

    float3 n = normalize(i.normal);
    float lightDot = dot(n, normalize(g_LightDir.xyz));
    if (mat == 9 || mat == 10) {
        float wrap = saturate(lightDot * 0.55 + 0.45);
        return float4(saturate(lerp(base * (0.48 + 0.52 * wrap), 1.0, g_InstanceState.x * 0.35)), 1.0);
    }
    float ndl = saturate(lightDot);
    float3 amb = float3(0.60, 0.60, 0.60);
    float3 lit = base * (amb + 0.40 * ndl);
    return float4(saturate(lit), 1.0);
}

// Reflection fixture: force all six b0 members to survive FXC optimization.
float4 ReflectSceneLayout(float4 p : POSITION) : SV_Position {
    return mul(p, g_ViewProj) + g_CamTime + g_Params + g_LightDir + g_InstanceOffset + g_InstanceState;
}

// Hidden readback fixtures only. Same vertex/depth/raster path as the color pair.
float4 PSFixtureId(VSOutput i) : SV_Target {
    int mat = (int)(i.mat + 0.5);
    if (mat == 12) return float4(1, 0, 0, 1); // red ID: far agent or practice head sphere
    if (mat == 11 && g_InstanceState.y == 0) return float4(1, 1, 1, 1); // white ID: near/mid agent, not the practice wall
    return float4(0, 0, 0, 1); // corridor still writes depth
}
