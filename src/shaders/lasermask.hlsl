// bms-dlss: maska laseru jen tam, kde paprsek opravdu sviti ([upscale] LaserMaskMin, src/reactive.inl).
// Draw paprsku (Sprite: souradnice textury ve vystupu VS TEXCOORD0.xy) se opakuje do masky s timto PS; textura paprsku
// zustava ve stage 0 (stav sampleru hry). Pixel jde do masky jen tam, kde je texel jasnejsi nez prah (max RGB * alfa);
// tmavy okraj a slaba zare pasu do masky nejdou - pozadi za nimi si drzi historii DLSS (bez obrysu sten za paprskem).
sampler2D sBeam : register(s0);
float4 cLas : register(c0);  // x = hodnota masky (LasValue), y = prah jasu texelu

float4 PSLasTex(float2 uv : TEXCOORD0) : COLOR0
{
    float4 t = tex2D(sBeam, uv);
    clip(max(max(t.r, t.g), t.b) * t.a - cLas.y);
    return cLas.xxxx;
}
