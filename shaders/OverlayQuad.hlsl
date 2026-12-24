cbuffer OverlayParams : register(b0) {
    float4 g_Rect;   // x0 (left), y0 (top), x1 (right), y1 (bottom) in NDC
    float4 g_Color;  // rgba
};

struct VSOut {
    float4 pos : SV_Position;
};

VSOut VSMain(uint vid : SV_VertexID) {
    float2 uv;
    uv.x = (vid == 1 || vid == 3 || vid == 4) ? 1.0 : 0.0;
    uv.y = (vid == 2 || vid == 4 || vid == 5) ? 1.0 : 0.0;
    float2 ndc;
    ndc.x = lerp(g_Rect.x, g_Rect.z, uv.x);
    ndc.y = lerp(g_Rect.y, g_Rect.w, uv.y);
    VSOut o;
    o.pos = float4(ndc, 0.0, 1.0);
    return o;
}

float4 PSMain(VSOut i) : SV_Target {
    return g_Color;
}
