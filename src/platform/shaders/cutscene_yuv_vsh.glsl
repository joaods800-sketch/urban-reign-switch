#version 460
// rt69 frente C: triangulo fullscreen do filme (sem vertex buffer:
// posicao/uv de gl_VertexID). Viewport = retangulo aspect-fit,
// entao o triangulo cobre exatamente o filme e o clear cobre as
// barras. UV com origem em cima (planos YUV linha 0 = topo).
layout(location = 0) out vec2 outUv;

void main() {
  vec2 p = vec2(float((gl_VertexID << 1) & 2),
                float(gl_VertexID & 2));
  outUv = p;
  // Device OriginUpperLeft (default do present): NDC y=+1 e o topo,
  // como no transform do sink GS. uv.y=0 (topo do filme) em cima.
  gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);
}
