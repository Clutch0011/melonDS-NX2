#version 140

uniform usampler2DArray CurTexture;
uniform sampler2DArray Capture128Texture;
uniform sampler2DArray Capture256Texture;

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

uniform int uRenderMode; // 0=opaque 1=translucent 2=shadowmask
uniform sampler2D EqualDepthTexture; // copy of the depth buffer for the 'equal' depth test

smooth in vec4 fColor;
smooth in vec2 fTexcoord;
flat in ivec3 fPolygonAttr;
flat in vec4 fEdgeVertices;
flat in vec2 fEdgeLastVertex;

#ifdef WBuffer
smooth in float fZ;
#endif

out vec4 oColor;
out vec4 oAttr;

vec4 FinalColor()
{
    vec4 col;
    vec4 vcol = fColor;
    int blendmode = (fPolygonAttr.x >> 4) & 0x3;

    if (blendmode == 2)
    {
        if ((uDispCnt & (1<<1)) == 0)
        {
            // toon
            vec3 tooncolor = uToonColors[clamp(int(vcol.r * 31), 0, 31)].rgb;
            vcol.rgb = tooncolor;
        }
        else
        {
            // highlight
            vcol.rgb = vcol.rrr;
        }
    }

    if (fPolygonAttr.y == 0xFFFF)
    {
        // no texture
        col = vcol;
    }
    else
    {
        vec3 texcoord = vec3(fTexcoord, fPolygonAttr.y);
        vec4 tcol;
        if (fPolygonAttr.z == 0)
            tcol = vec4(texture(CurTexture, texcoord)) / vec4(63,63,63,31);
        else if (fPolygonAttr.z == 1)
            tcol = texture(Capture128Texture, texcoord);
        else
            tcol = texture(Capture256Texture, texcoord);

        if ((blendmode & 1) != 0)
        {
            // decal
            col.rgb = (tcol.rgb * tcol.a) + (vcol.rgb * (1.0-tcol.a));
            col.a = vcol.a;
        }
        else
        {
            // modulate
            col = vcol * tcol;
        }
    }

    if (blendmode == 2)
    {
        if ((uDispCnt & (1<<1)) != 0)
        {
            vec3 tooncolor = uToonColors[clamp(int(vcol.r * 31), 0, 31)].rgb;
            col.rgb = min(col.rgb + tooncolor, 1.0);
        }
    }

    return col.rgba;
}

// NX2: distance from this pixel to the line through a and b, along the line's
// minor axis: the DS flags the pixels of each span that touch a Y-major edge,
// and the pixels of each column that touch an X-major one
float EdgeDistance(vec2 a, vec2 b)
{
    vec2 d = b - a;
    float len = max(abs(d.x), abs(d.y));
    if (len == 0.0) return 1e9;
    vec2 p = gl_FragCoord.xy - a;
    return abs(d.x * p.y - d.y * p.x) / len;
}

// NX2: edge flag for edge marking: 1 for pixels closer than the outline width
// to a side of the triangle that is an edge of the polygon (the vertex
// attributes say which sides are). The width is one DS pixel at 1x and half a
// DS pixel above, in whole pixels rounded down: 1 pixel at 2x and at 3x (a third
// of a DS pixel there), 2 at 4x (as 3DFinalPassEdgeFS.glsl). A whole DS pixel
// gave thick gray outlines, doubled ones along polygons thinner than that, and
// broken arcs where objects meet (Rhythm Heaven's parts on the conveyor belt).
float EdgeFlag()
{
    if ((uDispCnt & (1<<5)) == 0) return 0.0;

    int edges = fPolygonAttr.x & 0xF;
    if ((edges & 0x8) != 0) return 1.0; // line

    float dist = 1e9;
    if ((edges & 0x1) != 0) dist = min(dist, EdgeDistance(fEdgeVertices.xy, fEdgeVertices.zw));
    if ((edges & 0x2) != 0) dist = min(dist, EdgeDistance(fEdgeVertices.zw, fEdgeLastVertex));
    if ((edges & 0x4) != 0) dist = min(dist, EdgeDistance(fEdgeLastVertex, fEdgeVertices.xy));

    return (dist < max(1.0, floor(uScreenSize.x / 512.0))) ? 1.0 : 0.0;
}

void main()
{
    if (uRenderMode != 2 && (fPolygonAttr.x & (1<<14)) != 0)
    {
        // DS 'equal' depth test: within 0xFF (W-buffer) or 0x200 (Z-buffer) of the
        // buffer's depth, in front or behind (see GLRenderer3D::BeginEqualDepthTest)
        float dstz = texelFetch(EqualDepthTexture, ivec2(gl_FragCoord.xy), 0).r;
#ifdef WBuffer
        if (abs(fZ - dstz) > (255.0 / 16777216.0)) discard;
#else
        if (abs(gl_FragCoord.z - dstz) > (512.0 / 16777216.0)) discard;
#endif
    }

    if (uRenderMode == 2)
    {
        oColor = vec4(0,0,0,1);
    }
    else
    {
        vec4 col = FinalColor();
        if (uRenderMode == 0)
        {
            // opaque pixels
            if (col.a < 30.5/31) discard;

            oAttr.r = float((fPolygonAttr.x >> 24) & 0x3F) / 63.0;
            oAttr.g = EdgeFlag();
            oAttr.b = float((fPolygonAttr.x >> 15) & 0x1);
            oAttr.a = 1;
        }
        else
        {
            // translucent pixels
            if (col.a < 0.5/31) discard;
            if (col.a >= 30.5/31) discard;

            oAttr.b = 0;
            oAttr.a = 1;
        }

        oColor = col;
    }

#ifdef WBuffer
    gl_FragDepth = fZ;
#endif
}
