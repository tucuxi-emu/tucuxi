#version 450
// TEV, 2 stages (gxToGx2 tev_glsl 1)
layout(std140, binding = 1) uniform TevState
{
   ivec4 tev_registers[4];
   ivec4 tev_konst[4];
   ivec4 tev_alpha_ref;
};
layout(binding = 0) uniform sampler2D tex0;
layout(binding = 1) uniform sampler2D tex1;
layout(location = 0) in vec4 color0;
layout(location = 1) in vec4 color1;
layout(location = 2) in vec3 coord0;
layout(location = 0) out vec4 frag_color;

int idot(ivec3 a, ivec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void main()
{
   ivec4 prev = tev_registers[0];
   ivec4 c0 = tev_registers[1];
   ivec4 c1 = tev_registers[2];
   ivec4 c2 = tev_registers[3];
   ivec3 comp16 = ivec3(1, 256, 0);
   ivec3 comp24 = ivec3(1, 256, 256 * 256);
   ivec4 rastemp, textemp, konsttemp, tevin_a, tevin_b, tevin_c, tevin_d;
   // stage 0
   rastemp = ivec4(round(color0 * 255.0)).rgba;
   textemp = ivec4(round(255.0 * texture(tex0, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z))).rgba;
   konsttemp = ivec4(ivec3(255, 255, 255), 255);
   tevin_a = ivec4(ivec3(0, 0, 0), 0) & ivec4(255, 255, 255, 255);
   tevin_b = ivec4(textemp.rgb, textemp.a) & ivec4(255, 255, 255, 255);
   tevin_c = ivec4(rastemp.rgb, rastemp.a) & ivec4(255, 255, 255, 255);
   tevin_d = ivec4(ivec3(0, 0, 0), 0);
   prev.rgb = clamp((((tevin_d.rgb)) + (((((tevin_a.rgb << 8) + (tevin_b.rgb - tevin_a.rgb) * (tevin_c.rgb + (tevin_c.rgb >> 7)))) + 128) >> 8)), ivec3(0, 0, 0), ivec3(255, 255, 255));
   prev.a = clamp((((tevin_d.a)) + (((((tevin_a.a << 8) + (tevin_b.a - tevin_a.a) * (tevin_c.a + (tevin_c.a >> 7)))) + 128) >> 8)), 0, 255);
   // stage 1
   rastemp = ivec4(round(color0 * 255.0)).rrrr;
   textemp = ivec4(round(255.0 * texture(tex1, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z))).rgba;
   konsttemp = ivec4(ivec3(255, 255, 255), 255);
   tevin_a = ivec4(prev.rgb, 0) & ivec4(255, 255, 255, 255);
   tevin_b = ivec4(ivec3(255, 255, 255), textemp.a) & ivec4(255, 255, 255, 255);
   tevin_c = ivec4(textemp.rgb, prev.a) & ivec4(255, 255, 255, 255);
   tevin_d = ivec4(ivec3(0, 0, 0), 0);
   prev.rgb = clamp((((tevin_d.rgb)) + (((((tevin_a.rgb << 8) + (tevin_b.rgb - tevin_a.rgb) * (tevin_c.rgb + (tevin_c.rgb >> 7)))) + 128) >> 8)), ivec3(0, 0, 0), ivec3(255, 255, 255));
   prev.a = clamp((((tevin_d.a)) + (((((tevin_a.a << 8) + (tevin_b.a - tevin_a.a) * (tevin_c.a + (tevin_c.a >> 7)))) + 128) >> 8)), 0, 255);
   prev = prev & ivec4(255, 255, 255, 255);
   // An alpha of 1 passes the alpha test but blends as 0.
   if (prev.a == 1) {
      prev.a = 0;
   }
   frag_color = vec4(prev) / 255.0;
}
