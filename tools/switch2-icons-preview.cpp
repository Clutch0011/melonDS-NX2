// Draws the frontend's icons (src/frontend/switch2/UiIcons.cpp: the Switch's
// buttons and the arrows of the button layout) on a PC, into a PGM image
// (the g++ lines are one command):
//
//   g++ -O2 -std=c++17 -I src/frontend/switch2 -o build/icons-preview
//       tools/switch2-icons-preview.cpp src/frontend/switch2/UiIcons.cpp
//   build/icons-preview out.pgm
//
// A row per size: 30 and 46 px (the two pictures of the buttons, 1x) and the
// same at 1.5x (the 1080p screen), light on dark and dark on light.

#include "UiIcons.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "third_party/stb_truetype.h"

#include <stdio.h>
#include <vector>

using namespace Switch2;

int main(int argc, char** argv)
{
    if (argc < 2)
    {
        fprintf(stderr, "usage: %s OUT.pgm\n", argv[0]);
        return 1;
    }
    const int sizes[] = {30, 45, 46, 69};
    const int count = UiIcons::End - UiIcons::A;
    const int width = count * 72;
    std::vector<unsigned char> image;
    for (int light = 0; light < 2; light++)
        for (int px : sizes)
        {
            const int top = (int)(image.size() / width), height = px + 8;
            const float paper = light ? 0.96f : 0.12f, ink = light ? 0.12f : 0.96f;
            image.resize((size_t)width * (top + height), (unsigned char)(paper * 255));
            for (int i = 0; i < count; i++)
            {
                const uint32_t icon = UiIcons::A + i;
                const UiIcons::Box b = UiIcons::Measure(icon, px);
                std::vector<uint8_t> mask((size_t)b.W * b.H);
                UiIcons::Render(icon, px, mask.data());
                // The icon's middle in the middle of its place.
                const int x0 = i * 72 + 36 - (int)(UiIcons::kMiddleX * px) + b.X0;
                const int y0 = top + height / 2 - (int)(UiIcons::kMiddleY * px) + b.Y0;
                for (int y = 0; y < b.H; y++)
                    for (int x = 0; x < b.W; x++)
                    {
                        const float a = mask[(size_t)y * b.W + x] / 255.f;
                        image[(size_t)(y0 + y) * width + x0 + x] = (unsigned char)((paper * (1 - a) + ink * a) * 255);
                    }
            }
        }

    FILE* f = fopen(argv[1], "wb");
    if (!f)
    {
        fprintf(stderr, "cannot write %s\n", argv[1]);
        return 1;
    }
    fprintf(f, "P5\n%d %d\n255\n", width, (int)(image.size() / width));
    const bool ok = fwrite(image.data(), 1, image.size(), f) == image.size();
    fclose(f);
    return ok ? 0 : 1;
}
