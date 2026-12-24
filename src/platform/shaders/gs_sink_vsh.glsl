#version 460
// Sink deko3d (tarefa B): vertice do plano GS -> NDC da regiao
// semeada (bbox). uTransform = (2/w, -2/h, -(2*bx0/w+1), 2*by0/h+1)
// p/ device OriginUpperLeft/DepthZeroToOne (defaults do present);
// o sink ajusta sinais p/ outras flags de device. z01 = z/2^24
// exato p/ Z24, interpolado afim (w=1) como no raster CPU.
layout(location = 0) in vec2 inPos;    // pixels GS
layout(location = 1) in uint inColor;  // 0xAABBGGRR
layout(location = 2) in vec4 inZuvf;   // z01, u(texel), v(texel), fog/255

layout(std140, binding = 0) uniform Params {
  vec4 uTransform;  // xy: escala NDC, zw: offset NDC
  vec4 uTex;        // xy: tex w/h, z: wrap_u, w: wrap_v
  uvec4 uState;
  vec4 uPad;
  ivec4 uSprU;
  ivec4 uSprV0;
  ivec4 uSprV1;
  ivec4 uSprOrg;
};

layout(location = 0) out vec4 outColor;  // rgba/255 interpolado
layout(location = 1) out vec4 outZuvf;   // z01, u, v, fog
layout(location = 2) out vec2 outPx;     // pixel GS (sprite exato)

void main() {
  gl_Position = vec4(inPos * uTransform.xy + uTransform.zw,
                     inZuvf.x, 1.0);
  outColor = vec4(float(inColor & 0xFFu),
                  float((inColor >> 8) & 0xFFu),
                  float((inColor >> 16) & 0xFFu),
                  float((inColor >> 24) & 0xFFu)) / 255.0;
  outZuvf = inZuvf;
  outPx = inPos;
}
