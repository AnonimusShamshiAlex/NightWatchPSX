#version 330
in vec3 fragPos;
in vec4 fragColor;
uniform vec3 viewPos;
uniform vec3 lpos[5];
uniform vec3 lcol[5];
uniform float time;
uniform float lightning;
uniform vec3 ambient;
uniform float fogK;
uniform vec3 fogCol;
out vec4 finalColor;

float hash(vec2 p){ return fract(sin(dot(p, vec2(127.1, 311.7)))*43758.5453); }
float vnoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f*f*(3.0 - 2.0*f);
    float a = hash(i);
    float b = hash(i + vec2(1.0, 0.0));
    float c = hash(i + vec2(0.0, 1.0));
    float d = hash(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

void main()
{
    vec3 dx = dFdx(fragPos);
    vec3 dy = dFdy(fragPos);
    vec3 n = normalize(cross(dx, dy));
    float m = floor(fragColor.a*255.0 + 0.5);
    vec3 col = fragColor.rgb;

    vec2 uv;
    if (abs(n.y) > 0.5) uv = fragPos.xz;
    else if (abs(n.x) > 0.5) uv = vec2(fragPos.z, fragPos.y);
    else uv = vec2(fragPos.x, fragPos.y);

    float g = vnoise(uv*14.0)*0.5 + vnoise(uv*3.0)*0.5;

    // ---- emissive materials ----
    if (m < 205.0 && m > 195.0)
    {
        finalColor = vec4(col, 1.0);
        return;
    }
    if (m < 195.0 && m > 185.0)
    {
        // rainy night window
        float cx = floor(uv.x*28.0);
        float r = hash(vec2(cx, 3.0));
        float streak = step(0.93, fract(uv.y*2.5 + time*(0.8 + r*1.6) + r*9.0));
        streak *= step(0.35, hash(vec2(cx, 7.0)));
        vec3 w = col*(0.55 + 0.4*g) + vec3(0.18, 0.22, 0.32)*streak;
        w += vec3(0.55, 0.6, 0.8)*lightning;
        finalColor = vec4(w, 1.0);
        return;
    }

    // ---- procedural textures ----
    if (m > 247.5 && m < 252.5)
    {
        // checker floor
        vec2 t = floor(uv/0.45);
        float ch = mod(t.x + t.y, 2.0);
        vec2 f = fract(uv/0.45);
        float grout = step(0.04, f.x)*step(0.04, f.y);
        col *= mix(0.62, 1.05, ch)*mix(0.5, 1.0, grout);
        col *= 0.7 + 0.5*g;
    }
    else if (m > 238.0 && m < 245.0)
    {
        // wallpaper
        float y = fragPos.y;
        if (y < 1.0) { col *= 0.62; col *= 0.9 + 0.1*step(0.5, fract(uv.x*2.5)); }
        else
        {
            col *= 0.88 + 0.12*step(0.5, fract(uv.x*4.0));
            float fl = step(0.82, hash(floor(uv*vec2(4.0, 3.0))))*step(0.5, fract(uv.x*4.0));
            col *= 1.0 - 0.15*fl;
        }
        if (abs(y - 1.0) < 0.03) col *= 0.4;
        col *= 0.55 + 0.7*vnoise(uv*2.2 + 5.0);
        col *= mix(1.0, 0.55, smoothstep(1.9, 2.5, y));
    }
    else if (m > 232.0 && m < 238.0)
    {
        // bathroom tiles
        vec2 f = fract(uv/0.22);
        float line = step(0.07, f.x)*step(0.07, f.y);
        col *= mix(0.35, 1.0, line)*(0.75 + 0.4*g);
    }
    else if (m > 226.0 && m < 232.0)
    {
        // wood
        float w = vnoise(vec2(uv.x*55.0, uv.y*4.0));
        col *= 0.62 + 0.6*w;
    }
    else if (m > 216.0 && m < 226.0)
    {
        // stained ceiling
        col *= 0.45 + 0.5*vnoise(uv*1.3) + 0.15*g;
    }
    else if (m > 209.0 && m < 215.0)
    {
        // snow
        col *= 0.82 + 0.25*vnoise(uv*5.0);
        col += vec3(0.25)*step(0.985, hash(floor(uv*45.0)));
    }
    else if (m > 205.0 && m < 209.0)
    {
        // asphalt
        float c = smoothstep(0.47, 0.5, abs(vnoise(uv*1.6) - 0.5));
        col *= (0.6 + 0.6*g)*(0.65 + 0.35*c);
    }
    else if (m > 176.0 && m < 184.0)
    {
        // grass
        col *= 0.62 + 0.6*vnoise(uv*2.5);
        col += vec3(0.0, 0.07, 0.0)*step(0.88, hash(floor(uv*28.0)));
    }
    else if (m > 166.0 && m < 174.0)
    {
        // hedge leaves
        col *= 0.4 + 0.55*hash(floor(uv*9.0)) + 0.3*vnoise(uv*3.0);
    }
    else if (m > 156.0 && m < 164.0)
    {
        // stone bricks
        vec2 q = uv*vec2(1.25, 2.5);
        float row = floor(q.y);
        q.x += 0.5*mod(row, 2.0);
        vec2 f = fract(q);
        float mortar = step(0.06, f.x)*step(0.12, f.y);
        col *= mix(0.4, 1.0, mortar)*(0.65 + 0.5*hash(vec2(floor(q.x), row)));
    }
    else if (m > 146.0 && m < 154.0)
    {
        // dirt
        col *= 0.55 + 0.7*g;
    }
    else
    {
        col *= 0.8 + 0.35*g;
    }

    // ---- lighting ----
    vec3 light = ambient + vec3(0.12, 0.13, 0.18)*lightning*0.5;
    for (int i = 0; i < 5; i++)
    {
        vec3 L = lpos[i] - fragPos;
        float d = length(L);
        L /= max(d, 0.001);
        float att = 1.0/(1.0 + 0.45*d + 0.30*d*d);
        light += lcol[i]*att*(0.35 + 0.65*abs(dot(n, L)));
    }
    float dist = length(viewPos - fragPos);
    float fog = exp(-dist*fogK);
    vec3 lit = col*light;
    finalColor = vec4(mix(fogCol, lit, fog), 1.0);
}
