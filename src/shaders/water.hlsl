// bms-dlss: vodni hladina v masce proxy (src/reactive.inl, [upscale] WaterReactive).
// PSKill: pruchod pres cely cil masky na konci sceny. Vlastni hloubka hladiny (INTZ, kreslena pri opakovani draw vody)
// se zapise jako hloubka fragmentu a zarizeni ji porovna s hloubkou sceny (ZFUNC = GREATER): kde je pred hladinou
// neco blize (svet, modely, zbran v ruce), maska se vynuluje. Pixely bez hladiny (hloubka 1) se zahazuji.
sampler2D sWaterZ : register(s0);
float4 cBias : register(c0);  // x = odstup hloubky (par kroku D24)

struct KillOut {
    float4 color : COLOR0;
    float depth : DEPTH;
};

KillOut PSKill(float2 uv : TEXCOORD0) {
    float w = tex2D(sWaterZ, uv).r;
    clip(0.9999995 - w);
    KillOut o;
    o.color = 0;
    o.depth = w - cBias.x;
    return o;
}
