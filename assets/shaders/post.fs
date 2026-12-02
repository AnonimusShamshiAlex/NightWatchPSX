#version 330
in vec2 fragTexCoord;
in vec4 fragColor;
uniform sampler2D texture0;
uniform vec2 res;
uniform float time;
uniform float glitch;
uniform float flash;
uniform vec3 tint;
out vec4 finalColor;

float hash(vec2 p){ return fract(sin(dot(p, vec2(12.9898, 78.233)))*43758.5453); }

const float bayer[16] = float[16](
     0.0/16.0,  8.0/16.0,  2.0/16.0, 10.0/16.0,
    12.0/16.0,  4.0/16.0, 14.0/16.0,  6.0/16.0,
     3.0/16.0, 11.0/16.0,  1.0/16.0,  9.0/16.0,
    15.0/16.0,  7.0/16.0, 13.0/16.0,  5.0/16.0);

void main()
{
    vec2 uv = fragTexCoord;
    if (glitch > 0.0)
    {
        float band = floor(uv.y*28.0);
        float h = hash(vec2(band, floor(time*14.0)));
        if (h > 0.82) uv.x += (h - 0.9)*glitch*0.35;
    }
    vec3 c = texture(texture0, uv).rgb;
    c.r = mix(c.r, texture(texture0, uv + vec2(0.006*glitch, 0.0)).r, glitch);
    c.b = mix(c.b, texture(texture0, uv - vec2(0.006*glitch, 0.0)).b, glitch);

    vec2 px = uv*res;
    int ix = int(mod(px.x, 4.0));
    int iy = int(mod(px.y, 4.0));
    float b = bayer[iy*4 + ix];

    float d = distance(uv, vec2(0.5));
    c *= 1.0 - pow(d*1.35, 2.3);
    c += (hash(px + vec2(time*37.0, time*11.0)) - 0.5)*0.045;
    c *= tint;
    c += vec3(flash);

    // 15-bit colour (5 bits per channel) with ordered dithering
    c = clamp(c, 0.0, 1.0);
    c = floor(c*31.0 + b)/31.0;
    finalColor = vec4(c, 1.0);
}
