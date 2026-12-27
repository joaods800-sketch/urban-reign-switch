#version 460
// Sink deko3d FS single-output (sem dual-source): caminho sem
// blend ou dst_factor Zero/One. Dual com blend desligado matou
// o 1o submit da gpu5 (log zemb) e envenenou o present.
// - Textura: texelFetch nearest (UV em texels, floor) sobre RGBA8
//   decodificado da VRAM (CLUT/TEXA assados no upload); wrap
//   manual 4 modos do CLAMP (gpu_wrap_axis == WrapAxis CPU):
//   0 REPEAT v&(size-1), 1 CLAMP, 2 REGION_CLAMP
//   max(MIN,min(MAX,v)), 3 REGION_REPEAT (v&MIN)|MAX.
//   MIN/MAX: uState.w = MINU|MAXU<<10, uPad.y = MINV|MAXV<<10.
//   Filtro linear (TEX1) fora: core amostra
//   nearest, sink idem.
// - TFX inteiro identico ao apply_tfx do core (modulate/decal/
//   highlight/highlight2, TCC). Cor do vertice interpolada em
//   float e arredondada p/ byte: pode diferir +-1 do interp
//   inteiro CPU (gate A mede).
// - Fog: lerp F/255 (forma padrao, NAO provada contra GS; core
//   ignora fog hoje, default OFF no plano).
// - Blend: dual-source. out0.rgb = Src*(base+k*C/128), out0.a=As,
//   out1.a = C/128 p/ o fator de beta (gpu_blend_state). Sem
//   blend, out0 = Src e o estado de blend fica desligado.
// - gl_FragDepth = z01 interpolado (z/2^24): comparacao
//   GEQUAL/GREATER/ALWAYS do estado de profundidade, readback
//   ZF32 -> round(f*2^24) recupera o Z24.
layout(location = 0) in vec4 inColor;
layout(location = 1) in vec4 inZuvf;
layout(location = 2) in vec2 inPx;

layout(std140, binding = 0) uniform Params {
  vec4 uTransform;
  vec4 uTex;
  uvec4 uState;
  vec4 uPad;      // atest, clamp_v, crop_x, crop_y
  ivec4 uSprU;    // acc, step, lo, hi
  ivec4 uSprV0;   // v0, q0, r0, q
  ivec4 uSprV1;   // r, fh, lo, hi
  ivec4 uSprOrg;  // x0, y0, exact, 0
};
layout(binding = 0) uniform sampler2D uSampler;
layout(binding = 1) uniform sampler2D uDst;  // rt67 feedback RT

layout(location = 0) out vec4 out0;

int wrap_axis(int v, int mode, int mn, int mx, int size) {
  if (mode == 1) return clamp(v, 0, size - 1);
  if (mode == 2) return max(mn, min(mx, v));
  if (mode == 3) return (v & mn) | mx;
  return v & (size - 1);
}

uvec4 unpack_rgba(uint c) {
  return uvec4(c & 0xFFu, (c >> 8) & 0xFFu, (c >> 16) & 0xFFu,
               (c >> 24) & 0xFFu);
}

void main() {
  uvec4 vc = uvec4(round(clamp(inColor, 0.0, 1.0) * 255.0));
  uvec4 src = vc;
  uint tfx = uState.x & 0xFFu;
  bool tcc = ((uState.x >> 8) & 1u) != 0u;
  bool has_tex = ((uState.x >> 16) & 1u) != 0u;
  bool fog_on = ((uState.x >> 24) & 1u) != 0u;
  if (has_tex) {
    ivec2 ts = ivec2(uTex.xy);
    ivec2 tc = ivec2(floor(inZuvf.yz));
    if (uSprOrg.z != 0) {
      // Sprite: formula UV exata da CPU (passo truncado +
      // VSpanAcc fechado), int32 por pixel (rt7).
      ivec2 px = ivec2(floor(inPx));  // centro = x+0.5 exato
      int u16 = uSprU.x + (px.x - uSprOrg.x) * uSprU.y;
      if (uSprU.w > uSprU.z)
        u16 = clamp(u16, uSprU.z, uSprU.w - 1);
      int dy = px.y - uSprOrg.y;
      int num = uSprV0.z + dy * uSprV1.x;
      int qq = uSprV0.y + dy * uSprV0.w + num / uSprV1.y;
      int rr = num % uSprV1.y;
      int v16 = uSprV0.x + qq + ((qq < 0 && rr != 0) ? 1 : 0);
      if (uSprV1.w > uSprV1.z)
        v16 = clamp(v16, uSprV1.z, uSprV1.w - 1);
      tc = ivec2(u16 >> 16, v16 >> 16);
    }
    uint clamp_u = uState.w;
    uint clamp_v = uint(uPad.y);
    tc.x = wrap_axis(tc.x, int(uTex.z), int(clamp_u & 0x3FFu),
                     int((clamp_u >> 10) & 0x3FFu), ts.x);
    tc.y = wrap_axis(tc.y, int(uTex.w), int(clamp_v & 0x3FFu),
                     int((clamp_v >> 10) & 0x3FFu), ts.y);
    tc -= ivec2(uPad.zw);  // crop do decode/upload
    uvec4 tex = uvec4(round(texelFetch(uSampler, tc, 0) * 255.0));
    if (tfx == 1u) {           // DECAL
      src = uvec4(tex.rgb, tcc ? tex.a : vc.a);
    } else if (tfx == 2u) {    // HIGHLIGHT
      src.rgb = min(uvec3(255u), (tex.rgb * vc.a >> 7u) + vc.rgb);
      src.a = tcc ? min(255u, tex.a + vc.a) : vc.a;
    } else if (tfx == 3u) {    // HIGHLIGHT2
      src.rgb = min(uvec3(255u), (tex.rgb * vc.a >> 7u) + vc.rgb);
      src.a = tcc ? tex.a : vc.a;
    } else {                   // MODULATE
      src = min(uvec4(255u), tex * vc >> 7u);
      if (!tcc) src.a = vc.a;
    }
  }
  // Atest fail=Keep (uPad.x = func | ref<<8 | enable<<16): discard
  // deixa FB e Z intactos, igual ao pipe CPU.
  uint atest_pack = uint(uPad.x);
  if (((atest_pack >> 16) & 1u) != 0u) {
    uint afunc = atest_pack & 7u;
    uint aref = (atest_pack >> 8) & 0xFFu;
    bool pass = afunc == 1u || (afunc == 2u && src.a < aref) ||
                (afunc == 3u && src.a <= aref) ||
                (afunc == 4u && src.a == aref) ||
                (afunc == 5u && src.a >= aref) ||
                (afunc == 6u && src.a > aref) ||
                (afunc == 7u && src.a != aref);
    if (!pass) discard;
  }
  if (fog_on) {
    uvec4 fc = unpack_rgba(uState.y);
    uint f = uint(round(clamp(inZuvf.w, 0.0, 1.0) * 255.0));
    src.rgb = (src.rgb * f + fc.rgb * (255u - f)) / 255u;
  }
  // rt67 blend exato feedback: uSprOrg.w pack (bit16 enable,
  // A/B/C/D/FIX/PABE/COLCLAMP); dst = copia GPU da regiao do
  // RT residente; equacao inteira == gs_alpha_blend_eq,
  // blend fixed-function desligado neste seg.
  uint bpack = uint(uSprOrg.w);
  if ((bpack & (1u << 16)) != 0u) {
    uvec4 dst = uvec4(round(texelFetch(
        uDst, ivec2(floor(inPx)), 0) * 255.0));
    if ((bpack & (1u << 17)) != 0u && (src.a & 0x80u) == 0u) {
      out0 = vec4(src) / 255.0;
    } else {
      uint csel = (bpack >> 4) & 3u;
      int cv = csel == 0u ? int(src.a)
               : csel == 1u ? int(dst.a)
                            : int((bpack >> 8) & 0xFFu);
      ivec3 res;
      for (int ch = 0; ch < 3; ++ch) {
        int sv = int(src[ch]);
        int dv = int(dst[ch]);
        uint asel = bpack & 3u;
        uint bsel = (bpack >> 2) & 3u;
        uint dsel = (bpack >> 6) & 3u;
        int av = asel == 0u ? sv : asel == 1u ? dv : 0;
        int bv = bsel == 0u ? sv : bsel == 1u ? dv : 0;
        int dd = dsel == 0u ? sv : dsel == 1u ? dv : 0;
        int prod = (av - bv) * cv;
        int scaled = prod >> 7;  // aritmetico = floor /128
        int v = scaled + dd;
        res[ch] = (bpack & (1u << 18)) != 0u
                      ? clamp(v, 0, 255)
                      : int(uint(v) & 0xFFu);
      }
      out0 = vec4(vec3(res) / 255.0, float(src.a) / 255.0);
    }
    return;
  }
  float base = float(int(uState.z & 0xFFu) - 1);
  float k = float(int((uState.z >> 8) & 0xFFu) - 1);
  bool c_src_alpha = ((uState.z >> 16) & 1u) != 0u;
  float fix = float((uState.z >> 24) & 0xFFu);
  float c = (c_src_alpha ? float(src.a) : fix) / 128.0;
  out0 = vec4(vec3(src.rgb) * (base + k * c) / 255.0,
              float(src.a) / 255.0);
  // sem gl_FragDepth: VS ja emite z01 (w=1); FragDepth com depth
  // desligado e territorio nao provado (log zemb gpu5).
}
