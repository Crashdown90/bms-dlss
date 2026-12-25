// bms-dlss: vodni hladina v masce proxy (src/reactive.inl, [upscale] WaterReactive).
// PSKill: pruchod pres cely cil masky na konci sceny. Vlastni hloubka hladiny (INTZ, kreslena pri opakovani draw vody)
// se zapise jako hloubka fragmentu a zarizeni ji porovna s hloubkou sceny (ZFUNC = GREATER): kde je pred hladinou
// neco blize (svet, modely, zbran v ruce), maska se vynuluje. Pixely bez hladiny (hloubka 1) se zahazuji.
// Bez kopie masky (sMask) zaloha za PSKillKeep.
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

// PSEdgeN ([upscale] WaterEdge = N px): po zakryti zuzit hladinu v masce kolem toho, co ji zakryva (trava, vetve, breh).
// Tenka stebla a hrany se s jitterem v kazde fazi kresli do jinych pixelu, takze by jejich okraj stridave byl a nebyl
// v masce (bez historie / s historii) a trasl se. Pixel hladiny (hodnota = cWater.z) se vynuluje, kdyz je do N px od
// nej pixel bez masky (0). Jine hodnoty (zive obrazovky, castice) se nemeni a hladinu nezuzuji.
// sMask = kopie masky po zakryti; cWater.xy = velikost pixelu v uv, cWater.z = hodnota hladiny v masce.
sampler2D sMask : register(s1);
float4 cWater : register(c1);

// PSKillKeep: jako PSKill, ale castice, vyboje a zive obrazovky pred zdi, za kterou je schovana voda, v masce zustanou.
// Hladina a posouvana textura maji ve vsech slozkach stejnou hodnotu (cWater.z, cBias.y); castice pridaly jen RGB nebo
// jen A, takze po odecteni nejmensi slozky zbude jen jejich podil. Vyboj (0,97) a obrazovka (1) se nemeni.
KillOut PSKillKeep(float2 uv : TEXCOORD0) {
    float w = tex2D(sWaterZ, uv).r;
    float4 m = tex2D(sMask, uv);
    float lo = min(min(m.r, m.g), min(m.b, m.a));
    clip(float3(0.9999995 - w, lo - min(cWater.z, cBias.y) + 0.006, max(0.955 - lo, 0.006 - abs(lo - cWater.z))));
    KillOut o;
    o.color = m - lo;
    o.depth = w - cBias.x;
    return o;
}

float4 WaterEdge(float2 uv, int r) {
    float4 c = tex2D(sMask, uv);
    if (abs(c.a - cWater.z) > 0.006) return c;  // +-1,5 kroku 8 bitu (zaokrouhleni zapisu)
    float e = 1.0;
    [unroll] for (int y = -r; y <= r; ++y)
        [unroll] for (int x = -r; x <= r; ++x)
            e = min(e, tex2Dlod(sMask, float4(uv + float2(x, y) * cWater.xy, 0, 0)).a);
    return e < 0.002 ? 0 : c;
}
// ps_3_0 potrebuje vs_3_0: ctyruhelnik pres cely cil uz v prostoru orezu (posun o pul pixelu dela proxy ve vrcholech)
struct EdgeVsOut {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
};
EdgeVsOut VSEdge(float4 pos : POSITION, float2 uv : TEXCOORD0) {
    EdgeVsOut o;
    o.pos = pos;
    o.uv = uv;
    return o;
}
float4 PSEdge1(float2 uv : TEXCOORD0) : COLOR0 { return WaterEdge(uv, 1); }
float4 PSEdge2(float2 uv : TEXCOORD0) : COLOR0 { return WaterEdge(uv, 2); }
float4 PSEdge3(float2 uv : TEXCOORD0) : COLOR0 { return WaterEdge(uv, 3); }
