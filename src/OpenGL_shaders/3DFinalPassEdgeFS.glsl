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

// NX2: the clear plane, inside the screen
bool isclear(ivec2 coord)
{
    if (isoutside(coord)) return false;

    // the depth buffer has 24 bits
    return getpolyid(texelFetch(AttrBuffer, coord, 0)) == uClearPolyID &&
        abs(texelFetch(DepthBuffer, coord, 0).r - uClearDepth) < (1.5 / 16777216.0);
}

// NX2: above 1x, polygons that meet on the DS may leave a gap that shows the clear
// plane (a long side beside several short ones: the ground in the 4th generation of
// Pokemon). Lines on both sides of it would make it several times as wide. The DS has
// no gap narrower than one of its pixels, and marks no edge between equal polygon IDs.
bool isgap(ivec2 coord, int refPolyID)
{
    int dspixel = int(uScreenSize.x / 256.0);
    if (dspixel < 2 || !isclear(coord)) return false;

    for (int i = 0; i < 2; i++)
    {
        ivec2 dir = (i == 0) ? ivec2(1,0) : ivec2(0,1);
        ivec2 a = coord - dir;
        ivec2 b = coord + dir;
        int width = 1;
        while (width < dspixel && isclear(a)) { a -= dir; width++; }
        while (width < dspixel && isclear(b)) { b += dir; width++; }

        if (width < dspixel && !isoutside(a) && !isoutside(b) &&
            getpolyid(texelFetch(AttrBuffer, a, 0)) == refPolyID &&
            getpolyid(texelFetch(AttrBuffer, b, 0)) == refPolyID)
            return true;
    }

    return false;
}

void main()
{
    ivec2 coord = ivec2(gl_FragCoord.xy);
    // NX2: neighbors at the outline width: 1 pixel up to 3x, 2 pixels at 4x
    // (see EdgeFlag in 3DRenderFS.glsl)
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
        if (found < 2 && isgood(c, polyid, depth.r) && !isgap(c, polyid))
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
