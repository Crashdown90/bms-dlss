// bms-dlss: obraz bez HUD pro generator snimku, kdyz pred modem bezi ReShade pro Direct3D 9 (src/reshade.inl,
// [fg] HudLessReShade=2). ReShade kresli efekty az do hotoveho obrazu (po HUD), kopie sceny pred HUD je bez nich.
// PSCompose: F - H + S, kde S = scena pred HUD, H = backbuffer tesne pred kreslenim ReShade (scena + HUD),
// F = backbuffer po ReShade. Mimo HUD je H = S a vysledek je presne F (obraz s efekty); v pixelech HUD se od F
// odecte prispevek HUD.
sampler2D sScene : register(s0);
sampler2D sPre : register(s1);
sampler2D sFinal : register(s2);

float4 PSCompose(float2 uv : TEXCOORD0) : COLOR0 {
    return tex2D(sFinal, uv) - tex2D(sPre, uv) + tex2D(sScene, uv);
}
