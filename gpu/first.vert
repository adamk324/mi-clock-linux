#version 450
layout(location = 0) out vec3 colour;
void main()
{
	const vec2 at[3] = vec2[](vec2(0.0, -0.8), vec2(0.8, 0.8), vec2(-0.8, 0.8));
	const vec3 c[3] = vec3[](vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1));

	gl_Position = vec4(at[gl_VertexIndex], 0.0, 1.0);
	colour = c[gl_VertexIndex];
}
