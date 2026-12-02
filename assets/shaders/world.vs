#version 330
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec4 vertexColor;
uniform mat4 mvp;
uniform vec2 res;
out vec3 fragPos;
out vec4 fragColor;
void main()
{
    fragPos = vertexPosition;
    fragColor = vertexColor;
    vec4 p = mvp*vec4(vertexPosition, 1.0);
    // PS1 vertex snapping (wobble)
    vec2 grid = res*0.5;
    vec2 ndc = p.xy/p.w;
    ndc = floor(ndc*grid + 0.5)/grid;
    p.xy = ndc*p.w;
    gl_Position = p;
}
