#version 450
// Pass-through for gxToGx2 frames (clip-space positions), 2 coordinates
layout(location = 0) in vec4 in_position;
layout(location = 1) in vec4 in_color0;
layout(location = 2) in vec4 in_color1;
layout(location = 3) in vec3 in_coord0;
layout(location = 4) in vec3 in_coord1;
layout(location = 10) out vec4 clip;
layout(location = 0) out vec4 color0;
layout(location = 1) out vec4 color1;
layout(location = 2) out vec3 coord0;
layout(location = 3) out vec3 coord1;
void main()
{
   gl_Position = in_position;
   clip = in_position;
   color0 = in_color0;
   color1 = in_color1;
   coord0 = in_coord0;
   coord1 = in_coord1;
}
