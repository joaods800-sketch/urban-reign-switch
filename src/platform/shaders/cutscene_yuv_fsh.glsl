#version 460
// rt69 frente C: CSC YUV420 planar -> RGB no shader, fundindo o
// upload (3 imagens R8) com a conversao que o guest fazia na CPU
// por MB (cmd_csc) + upload de tiles p/ VRAM + quad GS.
// Coeficientes = fracoes exatas do CSC emulado (ps2_ipu.c
// csc_pixel/csc_combine): Y 149/128, R 204/128 Cr, G -50/128 Cb
// -104/128 Cr, B 258/128 Cb, BT.601 limited. Paridade com o
// inteiro do guest: +-1 LSB (prova host test_cutscene_ring).
// Chroma 4:2:0 amostrado no mesmo UV (filtro linear faz o upscale
// do chroma e do filme). Alpha 1: filme opaco (legenda overlay GS
// e fatia separada; ver relatorio rt69).
layout(location = 0) in vec2 inUv;
layout(binding = 0) uniform sampler2D uY;
layout(binding = 1) uniform sampler2D uU;
layout(binding = 2) uniform sampler2D uV;
layout(location = 0) out vec4 outColor;

void main() {
  float y = texture(uY, inUv).r * 255.0;
  float cb = texture(uU, inUv).r * 255.0 - 128.0;
  float cr = texture(uV, inUv).r * 255.0 - 128.0;
  float yy = (149.0 / 128.0) * (y - 16.0);
  vec3 rgb = vec3(yy + (204.0 / 128.0) * cr,
                  yy - (50.0 / 128.0) * cb - (104.0 / 128.0) * cr,
                  yy + (258.0 / 128.0) * cb) / 255.0;
  outColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
