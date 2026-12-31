#version 450
// TEV, 2 stages (gxToGx2 tev_glsl 2)
layout(std140, binding = 1) uniform TevState
{
   vec4 tev_registers[4];
   vec4 tev_konst[4];
   vec4 tev_alpha_ref;
};
layout(binding = 0) uniform sampler2D tex0;
layout(binding = 1) uniform sampler2D tex1;
layout(location = 0) in vec4 color0;
layout(location = 1) in vec4 color1;
layout(location = 2) in vec3 coord0;
layout(location = 0) out vec4 frag_color;

// The low 8 bits of a whole number, and c + (c >> 7).
vec3 low8(vec3 v) { return v - floor(v * 0.00390625) * 256.0; }
float low8(float v) { return v - floor(v * 0.00390625) * 256.0; }
vec3 widen(vec3 c) { return c + step(128.0, c); }
float widen(float c) { return c + step(128.0, c); }

void main()
{
   vec4 prev = tev_registers[0];
   vec4 c0 = tev_registers[1];
   vec4 c1 = tev_registers[2];
   vec4 c2 = tev_registers[3];
   const vec3 comp24 = vec3(1.0, 256.0, 65536.0);
   vec4 rastemp, textemp, konsttemp, tevin_a, tevin_b, tevin_c, tevin_d;
   // stage 0
   rastemp = round(color0 * 255.0).rgba;
   textemp = round(255.0 * texture(tex0, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z)).rgba;
   konsttemp = vec4(vec3(255.0), 255.0);
   tevin_a.rgb = vec3(0.0);
   tevin_a.a = 0.0;
   tevin_b.rgb = textemp.rgb;
   tevin_b.a = textemp.a;
   tevin_c.rgb = rastemp.rgb;
   tevin_c.a = rastemp.a;
   tevin_d = vec4(vec3(0.0), 0.0);
   prev.rgb = clamp((tevin_d.rgb) + floor((tevin_b.rgb * widen(tevin_c.rgb) + 128.0) * 0.00390625), 0.0, 255.0);
   prev.a = clamp((tevin_d.a) + floor((tevin_b.a * widen(tevin_c.a) + 128.0) * 0.00390625), 0.0, 255.0);
   // stage 1
   rastemp = round(color0 * 255.0).rrrr;
   textemp = round(255.0 * texture(tex1, coord0.z == 0.0 ? coord0.xy : coord0.xy / coord0.z)).rgba;
   konsttemp = vec4(vec3(255.0), 255.0);
   tevin_a.rgb = prev.rgb;
   tevin_a.a = 0.0;
   tevin_b.rgb = vec3(255.0);
   tevin_b.a = textemp.a;
   tevin_c.rgb = textemp.rgb;
   tevin_c.a = prev.a;
   tevin_d = vec4(vec3(0.0), 0.0);
   prev.rgb = clamp((tevin_d.rgb) + floor(((tevin_a.rgb * 256.0 + (tevin_b.rgb - tevin_a.rgb) * widen(tevin_c.rgb)) + 128.0) * 0.00390625), 0.0, 255.0);
   prev.a = clamp((tevin_d.a) + floor((tevin_b.a * widen(tevin_c.a) + 128.0) * 0.00390625), 0.0, 255.0);
   // An alpha of 1 passes the alpha test but blends as 0.
   if (prev.a == 1.0) {
      prev.a = 0.0;
   }
   frag_color = prev / 255.0;
}
