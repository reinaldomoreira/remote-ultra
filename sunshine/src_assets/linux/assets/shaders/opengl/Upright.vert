#version 300 es

#ifdef GL_ES
precision highp float;
#endif

// Where a point of the upright picture is in the captured one: right, down, origin
uniform vec2 turn[3];
uniform float width_i;

out vec2 tex;
out vec2 tex_left;

vec2 captured(float x, float y)
{
	return turn[0] * x + turn[1] * y + turn[2];
}

void main()
{
	float idHigh = float(gl_VertexID >> 1);
	float idLow = float(gl_VertexID & int(1));

	float u = idHigh * 2.0;
	float v = idLow * 2.0;

	gl_Position = vec4(idHigh * 4.0 - 1.0, idLow * 4.0 - 1.0, 0.0, 1.0);
	tex = captured(u, v);
	tex_left = captured(u - width_i, v);
}
