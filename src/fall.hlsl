// Draws what falls in the weather effects, for FallEngine in weatherfx.cpp. build.cmd compiles it into obj\fall_vs.h
// and obj\fall_ps.h. A piece moves here, on the GPU: a frame needs nothing from the CPU but the time.

cbuffer Frame : register(b0) {
    float2 canvas;      // px
    float time;         // s since the pieces' places were last written
};
Texture2D atlas : register(t0);
SamplerState soft : register(s0);

// FallEngine::Sprite, one for each piece and copy.
struct Sprite {
    float4 move : MOVE;     // where its picture's top left corner is at time 0, and its speed, px and px/s
    float4 tile : TILE;     // the tile it wraps in, and which copy of the tile this is, px
    float4 size : SIZE;     // of the picture, px and in the atlas (0..1)
    float4 from : FROM;     // its place in the atlas (0..1), and the phases of its sway
    float4 sway : SWAY;     // two of them: px and rad/s
};
struct Corner {
    float4 at : SV_Position;
    float2 uv : TEXCOORD0;
};

Corner VsMain(Sprite s, uint id : SV_VertexID) {
    float2 p = s.move.xy + s.move.zw * time;
    p.x += s.sway.x * sin(s.sway.y * time + s.from.z) + s.sway.z * sin(s.sway.w * time + s.from.w);
    p -= s.tile.xy * floor((p + s.size.xy) / s.tile.xy);    // it leaves the tile whole before it comes back in
    const float2 corner = float2(id & 1, id >> 1);
    p += s.tile.zw + corner * s.size.xy;
    Corner o;
    o.at = float4(p.x / canvas.x * 2 - 1, 1 - p.y / canvas.y * 2, 0, 1);
    o.uv = s.from.xy + corner * s.size.zw;
    return o;
}

float4 PsMain(Corner c) : SV_Target {
    return atlas.Sample(soft, c.uv);
}
