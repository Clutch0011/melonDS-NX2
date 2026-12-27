/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#pragma once

#include <memory>
#include <optional>
#include "OpenGLSupport.h"
#include "GPU2D.h"

namespace melonDS
{
class GLRenderer;

class GLRenderer2D : public Renderer2D
{
public:
    GLRenderer2D(melonDS::GPU2D& gpu2D, GLRenderer& parent);
    ~GLRenderer2D() override;
    bool Init() override;
    void Reset() override;

    bool InitShaders();
    bool InitShaders(GLRenderer2D& other);
    void DeleteShaders();

    void PostSavestate();

    void SetScaleFactor(int scale);

    void DrawScanline(u32 line) override;
    void DrawSprites(u32 line) override;
    void VBlank() override;
    void VBlankEnd() override;

    // Switch 2 (NX2): whether a layer is drawn from kept rows (see CanKeepRows)
    bool ShowsKeptRows() const { return (RowLayers | NextRowLayers) != 0; }

private:
    friend class GLRenderer;
    GLRenderer& Parent;

    int ScaleFactor {};
    int ScreenW {}, ScreenH {};

    GLuint LayerPreShader {};
    GLint LayerPreCurBGULoc {};

    GLuint ScanlineConfigUBO {};
    GLuint SpriteScanlineConfigUBO {};

    GLuint SpritePreShader {};
    GLuint SpritePreVtxBuffer {};
    GLuint SpritePreVtxArray {};
    u16* SpritePreVtxData {};

    GLuint SpriteShader {};
    GLint SpriteRenderTransULoc {};
    GLuint SpriteVtxBuffer {};
    GLuint SpriteVtxArray {};
    u16* SpriteVtxData {};

    GLuint CompositorShader {};
    GLuint CompositorConfigUBO {};
    GLint CompositorScaleULoc {};

    // base index for a BG layer within the BG texture arrays
    // based on BG type and size
    const u8 BGBaseIndex[4][4] = {
        {2, 10, 6, 14},     // text mode
        {0, 4, 16, 20},     // rotscale
        {0, 4, 12, 16},     // bitmap
        {18, 19, 12, 16},   // large bitmap
    };

    GLuint LayerConfigUBO {};
    GLuint SpriteConfigUBO {};

    GLuint VRAMTex_BG {};
    GLuint VRAMTex_OBJ {};
    GLuint PalTex_BG {};
    GLuint PalTex_OBJ {};

    GLuint MosaicTex {};

    GLuint AllBGLayerFB[22] {};
    GLuint AllBGLayerTex[22] {};

    GLuint BGLayerFB[4] {};
    GLuint BGLayerTex[4] {};

    GLuint SpriteFB {};
    GLuint SpriteTex {};

    GLuint OBJLayerFB {};
    GLuint OBJLayerTex {};
    GLuint OBJDepthTex {};

    GLuint OutputFB {};
    GLuint OutputTex {};

    // std140 compliant config struct for the layer shader
    struct sLayerConfig
    {
        u32 uVRAMMask;
        u32 __pad0[3];
        struct sBGConfig
        {
            u32 Size[2];
            u32 Type;
            u32 PalOffset;
            u32 TileOffset;
            u32 MapOffset;
            u32 Clamp;
            u32 __pad0[1];
        } uBGConfig[4];
    } LayerConfig {};

    struct sSpriteConfig
    {
        u32 uVRAMMask;
        u32 __pad0[3];
        s32 uRotscale[32][4];
        struct sOAM
        {
            s32 Position[2];
            s32 Flip[2];
            s32 Size[2];
            s32 BoundSize[2];
            u32 OBJMode;
            u32 Type;
            u32 PalOffset;
            u32 TileOffset;
            u32 TileStride;
            u32 Rotscale;
            u32 BGPrio;
            u32 Mosaic;
        } uOAM[128];
    } SpriteConfig {};
    int NumSprites {};
    bool SpriteUseMosaic {};

    struct sScanlineConfig
    {
        struct sScanline
        {
            s32 BGOffset[4][4];     // really [4][2]
            s32 BGRotscale[2][4];
            u32 BackColor;          // 96
            u32 WinRegs;            // 100
            u32 WinMask;            // 104
            u32 __pad0[1];
            s32 WinPos[4];
            u32 BGMosaicEnable[4];
            s32 MosaicSize[4];
        } uScanline[192];
    } ScanlineConfig {};

    struct sSpriteScanlineConfig
    {
        s32 uMosaicLine[192] {};
    } SpriteScanlineConfig {};

    struct sCompositorConfig
    {
        u32 uBGPrio[4] {};
        u32 uEnableOBJ {};
        u32 uEnable3D {};
        u32 uBlendCnt {};
        u32 uBlendEffect {};
        u32 uBlendCoef[4] {};
    } CompositorConfig {};

    int LastLine {};

    bool UnitEnabled {};

    u32 DispCnt {};
    u8 LayerEnable {};
    u8 OBJEnable {};
    u8 ForcedBlank {};
    u16 BGCnt[4] {};
    u16 BlendCnt {};
    u8 EVA {}, EVB {}, EVY {};

    u32 BGVRAMRange[4][4] {};

    bool LayerConfigDirty {};

    // Switch 2 (NX2): BG VRAM blocks (512 bytes, as bgDirty in UpdateAndRender)
    // changed but not uploaded yet, and this frame's redraws for VRAM writes
    // (see UpdateAndRender).
    u64 PendingBGDirty[1024 / 64] {};
    int VRAMRedraws {};

    // Switch 2 (NX2): work put off while a layer is off (see SpritesShown and
    // UpdateAndRender): BG layers to prerender once they are shown, and OBJ
    // VRAM blocks (512 bytes) changed but not uploaded yet.
    u8 StaleLayers {};
    u64 PendingOBJDirty[512 / 64] {};

    // Switch 2 (NX2): BG2/3 drawn from the bitmap row that each line read,
    // kept line by line (see CanKeepRows): the layers drawn so now, those to
    // start with at the top of the next frame, this frame's lines with a
    // write to them, the rows (RGBA8, as wide as the layer), and the VRAM
    // blocks (512 bytes, as bgDirty in UpdateAndRender) read for them.
    u8 RowLayers {};
    u8 NextRowLayers {};
    int RowWrites[2] {};
    u32 RowPixels[2][192 * 512] {};
    u64 RowBlocks[1024 / 64] {};

    int LastSpriteLine {};
    u16 OAM[512] {};

    u32 SpriteDispCnt {};
    bool SpriteConfigDirty {};
    bool SpriteDirty {};

    u16 TempPalBuffer[256 * (1 + (4*16))] {};

    bool IsScreenOn();

    bool LineReads(int layer, int line, const u64* blocks);
    void UpdateAndRender(int line);

    void UpdateScanlineConfig(int line);
    bool CanKeepRows(int layer);
    void KeepRow(int layer, int line);
    void UpdateLayerConfig();
    void UpdateOAM(int ystart, int yend);
    void UploadOBJVRAM();
    void UpdateCompositorConfig();

    void PrerenderSprites();
    void PrerenderLayer(int layer);

    void DoRenderSprites(int line);
    void RenderSprites(bool window, int ystart, int yend);

    void RenderScreen(int ystart, int yend);
};

}
