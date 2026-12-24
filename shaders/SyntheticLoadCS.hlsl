cbuffer LoadParams : register(b0) {
    uint g_Iterations;
    uint g_Seed;
    float g_ConstA;
    float g_ConstB;
};

RWStructuredBuffer<uint> g_Output : register(u0);

[numthreads(256, 1, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID) {
    uint i = dtid.x;
    float v0 = asfloat((i * 747796405u + g_Seed * 2891336453u) | 0x3f800000u);
    float v1 = g_ConstA + (float)(i & 255u) * 1e-4f;
    float v2 = g_ConstB + (float)(i >> 8) * 1e-3f;
    float v3 = v0 * 0.5f + v1;
    float v4 = v0 * 0.25f + v2;
    uint acc = i ^ g_Seed;

    for (uint k = 0; k < g_Iterations; ++k) {
        v0 = v0 * 1.000013f + v1;
        v1 = v1 * 0.9999917f + v2;
        v2 = v2 * 1.000007f + v3;
        v3 = v3 * 0.9999933f + v4;
        v4 = v4 * 1.000009f + v0;
        v0 = v0 * 1.000004f + v1;
        v1 = v1 * 0.9999950f + v2;
        v2 = v2 * 1.000002f + v3;
        uint bits = asuint(v0) ^ (asuint(v1) << 13) ^ (asuint(v2) >> 7);
        bits = (bits << 5) | (bits >> 27);
        acc ^= bits;
        v0 = asfloat(asuint(v0) ^ (bits & 0x0000ffffu));
        v3 = asfloat(asuint(v3) ^ ((bits >> 8) & 0x00ffffffu));
    }

    uint outIdx = i & 255u;
    g_Output[outIdx] = acc ^ asuint(v0 + v1 + v2 + v3 + v4);
}
