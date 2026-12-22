#version 140

uniform sampler2D DepthBuffer;
uniform sampler2D AttrBuffer;
uniform sampler2D ColorBuffer; // NX2: copy of the color buffer, with anti-aliasing only

layout(std140) uniform uConfig
{
    vec2 uScreenSize;
    int uDispCnt;
    vec4 uToonColors[32];
    vec4 uEdgeColors[8];
    vec4 uFogColor;
    float uFogDensity[34];
    int uFogOffset;
    int uFogShift;
};

uniform int uClearPolyID; // NX2: for pixels outside the screen
uniform float uClearDepth;
uniform vec4 uClearColor;

out vec4 oColor;

// NX2: rounded, as some polygon IDs stored in 8 bits come back 1 lower when truncated
int getpolyid(vec4 attr)
{
    return int(floor(attr.r * 63.0 + 0.5));
}

// make up for crapo zbuffer precision
bool isless(float a, float b)
{
    return a < b;

    // a < b
    float diff = a - b;
    return diff < (256.0 / 16777216.0);
}

bool isoutside(ivec2 coord)
{
    return any(lessThan(coord, ivec2(0))) || any(greaterThanEqual(coord, ivec2(uScreenSize)));
}

bool isgood(ivec2 coord, int refPolyID, float refDepth)
{
    int polyid;
    float depth;

    // NX2: pixels outside the screen count as the clear plane, as on the DS
    if (isoutside(coord))
    {
        polyid = uClearPolyID;
        depth = uClearDepth;
    }
    else
    {
        polyid = getpolyid(texelFetch(AttrBuffer, coord, 0));
        depth = texelFetch(DepthBuffer, coord, 0).r;
    }

    if (polyid != refPolyID && isless(refDepth, depth))
    return true;

    return false;
}

void main()
{
    ivec2 coord = ivec2(gl_FragCoord.xy);
    // NX2: neighbors at the outline width: one DS pixel at 1x, half a DS pixel
    // above (see EdgeFlag in 3DRenderFS.glsl)
    int scale = max(1, int(uScreenSize.x / 512.0));

    vec4 depth = texelFetch(DepthBuffer, coord, 0);
    vec4 attr = texelFetch(AttrBuffer, coord, 0);

    // NX2: only pixels on a polygon's edges (see 3DRenderFS.glsl)
    if (attr.g == 0) discard;

    int polyid = getpolyid(attr);

    // NX2: the neighbor behind this pixel, one inside the screen if there is one
    ivec2 offsets[4] = ivec2[4](ivec2(0,-scale), ivec2(0,scale), ivec2(-scale,0), ivec2(scale,0));
    ivec2 behind = ivec2(0);
    int found = 0; // 1: outside the screen, 2: inside
    for (int i = 0; i < 4; i++)
    {
        ivec2 c = coord + offsets[i];
        if (found < 2 && isgood(c, polyid, depth.r))
        {
            int kind = isoutside(c) ? 1 : 2;
            if (kind > found) { found = kind; behind = c; }
        }
    }
    if (found == 0) discard;

    // mark this pixel!
    vec3 edgecolor = uEdgeColors[polyid >> 3].rgb;

    if ((uDispCnt & (1<<4)) != 0)
    {
        // NX2: anti-aliasing blends an edge-marked pixel at a coverage of 17/32 with
        // the pixel under it (the color only if that one is not transparent), as
        // GPU3D_Soft.cpp does. GL keeps no pixel under it: take the neighbor behind,
        // which shows what this polygon covers here in nearly every case.
        vec4 top = texelFetch(ColorBuffer, coord, 0);
        vec4 bot = (found == 1) ? uClearColor : texelFetch(ColorBuffer, behind, 0);
        float cov = 17.0 / 32.0;

        oColor.rgb = (bot.a > (0.5 / 31.0)) ? mix(bot.rgb, edgecolor, cov) : edgecolor;
        oColor.a = mix(bot.a, top.a, cov);
    }
    else
    {
        oColor = vec4(edgecolor, 1.0);
    }
}
