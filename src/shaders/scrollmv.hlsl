// bms-dlss: skutecne MV posouvanych textur ([upscale] ScrollFix=2, src/reactive.inl).
//
// PSScrlMv: draw dopravniku / reky (geometrie stoji, hra posouva jen souradnice textury) se zopakuje s VS hry (pozice,
// souradnice textury i jitter jako hra) do vlastniho cile SCRMV (A16B16G16R16F) s vlastni hloubkou (INTZ hladiny).
// Vstup = vystup VS se souradnicemi zakladni textury uv = T * (u, v, 0, 1) tohoto snimku (TEXCOORDn .xy nebo .zw;
// varianty preklada build.ps1 s SCRL_TC = n a SCRL_ZW = 0 / 1). Proxy posila posun souradnic proti minulemu snimku
// jako afinni zobrazeni d = D * (uv, 1) (D = I - T_prev * T_cur^-1, u ciste posunute textury jen konstanta).
//   d -= round(d)          TextureScroll posun zalamuje po celem opakovani textury (0.99 -> 0.00 neni skok)
//   J = [ddx(uvPrev) ddy(uvPrev)], uvPrev = uv - d   zmena souradnic minuleho snimku na pixel (+x doprava, +y dolu)
//   s = J^-1 * d           o kolik pixelu dal lezi bod plochy, ktery mel minule obsah, jaky je ted v tomto pixelu
// s je tedy MV posunu textury v konvenci helperu (aktualni + MV = minuly). Vystup RG = s, A = 1; J skoro singularni
// nebo |s|^2 > cLim.x -> A = 0 (pixel dostane jen MV kamery).
//
// PSScrlMvComp: na konci sceny (davka MV objektu, cil OBJMV s jeho D24S8, kde uz jsou pohyblive objekty) pres cely
// obraz: kde je v SCRMV posun, MV = MV kamery (stejny vypocet jako helper/mv.comp z hloubky) + s, B = hloubka plochy,
// A = 1. Hloubka fragmentu = hloubka plochy, test LESSEQUAL proti D24S8 OBJMV (blizsi pohyblivy objekt zustane).
// Helper bere OBJMV jen tam, kde B sedi s hloubkou sceny, takze plochu zakrytou pozdejsimi draw vynecha sam.

#ifndef SCRL_TC
#define SCRL_TC 0
#endif
#ifndef SCRL_ZW
#define SCRL_ZW 0
#endif
#define SCRL_CAT2(a, b) a##b
#define SCRL_CAT(a, b) SCRL_CAT2(a, b)

float4 cD0 : register(c0);   // d.x = dot((uv, 1), cD0.xyz)
float4 cD1 : register(c1);   // d.y = dot((uv, 1), cD1.xyz)
float4 cLim : register(c2);  // x = nejvetsi platne |s|^2 v pixelech

float4 PSScrlMv(float4 t : SCRL_CAT(TEXCOORD, SCRL_TC)) : COLOR0
{
#if SCRL_ZW
    float2 uv = t.zw;
#else
    float2 uv = t.xy;
#endif
    float2 d = float2(dot(float3(uv, 1.0), cD0.xyz), dot(float3(uv, 1.0), cD1.xyz));
    float2 up = uv - d;
    d -= floor(d + 0.5);
    float2 jx = ddx(up), jy = ddy(up);
    float det = jx.x * jy.y - jy.x * jx.y;
    float2 s = float2(jy.y * d.x - jy.x * d.y, jx.x * d.y - jx.y * d.x) / (abs(det) > 1e-20 ? det : 1.0);
    float ok = (abs(det) > 1e-20 && dot(s, s) <= cLim.x) ? 1.0 : 0.0;
    return float4(s * ok, 0.0, ok);
}

sampler2D sMv : register(s0);  // SCRMV
sampler2D sZ : register(s1);   // vlastni hloubka (INTZ)
float4 cR[4] : register(c0);   // radky clip -> clip minuleho snimku (prevCam * inverse(cam), jako helper)
float4 cS : register(c4);      // (sirka, vyska, jitter x, jitter y) v pixelech
float4 cL : register(c5);      // x = nejvetsi platne |MV|^2 v pixelech

struct CompOut {
    float4 color : COLOR0;
    float depth : DEPTH;
};

CompOut PSScrlMvComp(float2 uv : TEXCOORD0)
{
    float4 m = tex2D(sMv, uv);
    float z = tex2D(sZ, uv).r;
    clip(m.a - 0.5);
    clip(0.9999995 - z);
    float2 cur = floor(uv * cS.xy) - cS.zw;  // pixel bez jitteru (uv = (i + 0.5) / sirka)
    float4 c = float4(2.0 * cur.x / cS.x - 1.0, 1.0 - 2.0 * cur.y / cS.y, min(z, 0.999999), 1.0);
    float4 p = float4(dot(cR[0], c), dot(cR[1], c), dot(cR[2], c), dot(cR[3], c));
    clip(p.w - 1e-6);
    float2 ndc = p.xy / p.w;
    float2 mv = float2((ndc.x + 1.0) * 0.5 * cS.x, (1.0 - ndc.y) * 0.5 * cS.y) - cur + m.rg;
    clip(cL.x - dot(mv, mv));
    CompOut o;
    o.color = float4(mv, z, 1.0);
    o.depth = z;
    return o;
}
