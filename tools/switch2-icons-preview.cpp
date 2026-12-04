// Draws the frontend's icon characters (src/frontend/switch2/UiIcons.cpp)
// on a PC, next to text at the sizes the menus use, into a PGM image (the g++ lines are one command):
//
//   g++ -O2 -std=c++17 -I src/frontend/switch2 -o build/icons-preview
//       tools/switch2-icons-preview.cpp src/frontend/switch2/UiIcons.cpp
//   build/icons-preview res/switch2/fonts out.pgm
//
// Rows: 16, 17 and 19 px (the settings list, 1x) and the same at 1.5x (the
// 1080p screen), dark on light and light on dark, then 96 px.

#include "UiIcons.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

using namespace Switch2;

static std::vector<unsigned char> ReadFile(const std::string& path)
{
    std::vector<unsigned char> data;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        fprintf(stderr, "cannot read %s\n", path.c_str());
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    data.resize(ftell(f));
    fseek(f, 0, SEEK_SET);
    const bool ok = fread(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    if (!ok)
    {
        fprintf(stderr, "cannot read %s\n", path.c_str());
        exit(1);
    }
    return data;
}

struct Canvas
{
    int W, H;
    std::vector<float> Px; // 0 black .. 1 white
    void Fill(int y0, int y1, float v)
    {
        for (int y = y0; y < y1 && y < H; y++)
            for (int x = 0; x < W; x++)
                Px[(size_t)y * W + x] = v;
    }
    void Blend(int x, int y, float alpha, float ink)
    {
        if (x < 0 || y < 0 || x >= W || y >= H)
            return;
        float& p = Px[(size_t)y * W + x];
        p = p * (1 - alpha) + ink * alpha;
    }
};

// Text with the icons in it, at an em of px pixels, baseline at y.
static void DrawText(Canvas& c, const stbtt_fontinfo& regular, const stbtt_fontinfo& medium, const char* text,
                     float x, int baseline, int px, float ink)
{
    const float scale = stbtt_ScaleForMappingEmToPixels(&regular, (float)px);
    for (const unsigned char* s = (const unsigned char*)text; *s;)
    {
        uint32_t cp = *s++;
        if (cp >= 0xE0)
        {
            cp = ((cp & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F);
            s += 2;
        }
        if (UiIcons::Has(cp))
        {
            const UiIcons::Box b = UiIcons::Measure(cp, px);
            std::vector<uint8_t> mask((size_t)b.W * b.H);
            UiIcons::Render(cp, px, medium, mask.data());
            for (int j = 0; j < b.H; j++)
                for (int i = 0; i < b.W; i++)
                    c.Blend((int)x + b.X0 + i, baseline + b.Y0 + j, mask[(size_t)j * b.W + i] / 255.f, ink);
            x += b.Advance;
            continue;
        }
        int adv = 0, lsb = 0, x0, y0, x1, y1;
        stbtt_GetCodepointHMetrics(&regular, cp, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&regular, cp, scale, scale, &x0, &y0, &x1, &y1);
        const int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0)
        {
            std::vector<uint8_t> g((size_t)w * h);
            stbtt_MakeCodepointBitmap(&regular, g.data(), w, h, w, scale, scale, cp);
            for (int j = 0; j < h; j++)
                for (int i = 0; i < w; i++)
                    c.Blend((int)x + x0 + i, baseline + y0 + j, g[(size_t)j * w + i] / 255.f, ink);
        }
        x += adv * scale;
    }
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: %s FONTDIR OUT.pgm\n", argv[0]);
        return 1;
    }
    const std::string dir = argv[1];
    std::vector<unsigned char> regularData = ReadFile(dir + "/NotoSans-Regular.ttf");
    std::vector<unsigned char> mediumData = ReadFile(dir + "/NotoSans-Medium.ttf");
    stbtt_fontinfo regular, medium;
    stbtt_InitFont(&regular, regularData.data(), 0);
    stbtt_InitFont(&medium, mediumData.data(), 0);

    const char* line = "Blow into the mic  " SWITCH2_ICON_STICK_L_PRESS "   Swap large screen  "
                       SWITCH2_ICON_STICK_R_PRESS "   ZL + " SWITCH2_ICON_STICK_L_PRESS;
    const int sizes[] = {16, 17, 19, 24, 26, 29};
    Canvas c {900, 0, {}};
    const int rowH = 46;
    c.H = rowH * 6 * 2 + 140;
    c.Px.assign((size_t)c.W * c.H, 1.f);
    int y = 0;
    for (int dark = 0; dark < 2; dark++)
    {
        c.Fill(y, y + rowH * 6, dark ? 0.12f : 0.97f);
        for (int px : sizes)
        {
            DrawText(c, regular, medium, line, 12, y + 32, px, dark ? 0.95f : 0.10f);
            y += rowH;
        }
    }
    DrawText(c, regular, medium, "L3 " SWITCH2_ICON_STICK_L_PRESS "  R3 " SWITCH2_ICON_STICK_R_PRESS, 12, y + 110, 96,
             0.10f);

    FILE* f = fopen(argv[2], "wb");
    fprintf(f, "P5\n%d %d\n255\n", c.W, c.H);
    for (float v : c.Px)
        fputc((int)(v * 255.f + 0.5f), f);
    fclose(f);
    return 0;
}
