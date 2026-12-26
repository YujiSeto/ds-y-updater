#include "CoverImage.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#endif
#include "thirdparty/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace net
{
    namespace
    {
        // Static EWRAM scratch buffers (0 bytes on stack, reused across covers!)
        uint8_t  gResizedRgb[kPicoBmpVisibleW * kPicoBmpHeight * 3];
        uint16_t gHistCounts[32768];
        uint8_t  gColorLut[32768];

        struct ColorBin
        {
            uint16_t key;   // 15-bit RGB555 key: (r5<<10)|(g5<<5)|b5
            uint16_t count;
            uint8_t  r5, g5, b5;
        };

        struct Box
        {
            int start;
            int end; // exclusive
            uint32_t totalPixels;
            uint8_t rMin, rMax, gMin, gMax, bMin, bMax;
            uint8_t widestRange;
            uint8_t widestAxis; // 0=R, 1=G, 2=B
        };

        void ComputeBoxBounds(const std::vector<ColorBin>& bins, Box& box)
        {
            uint8_t rMin = 31, rMax = 0, gMin = 31, gMax = 0, bMin = 31, bMax = 0;
            uint32_t tot = 0;
            for (int i = box.start; i < box.end; ++i)
            {
                const auto& c = bins[i];
                if (c.r5 < rMin) rMin = c.r5;
                if (c.r5 > rMax) rMax = c.r5;
                if (c.g5 < gMin) gMin = c.g5;
                if (c.g5 > gMax) gMax = c.g5;
                if (c.b5 < bMin) bMin = c.b5;
                if (c.b5 > bMax) bMax = c.b5;
                tot += c.count;
            }
            box.rMin = rMin; box.rMax = rMax;
            box.gMin = gMin; box.gMax = gMax;
            box.bMin = bMin; box.bMax = bMax;
            box.totalPixels = tot;

            uint8_t dr = static_cast<uint8_t>(rMax - rMin);
            uint8_t dg = static_cast<uint8_t>(gMax - gMin);
            uint8_t db = static_cast<uint8_t>(bMax - bMin);

            // Slight perceptual weight for green
            if (dg >= dr && dg >= db)      { box.widestAxis = 1; box.widestRange = dg; }
            else if (dr >= dg && dr >= db) { box.widestAxis = 0; box.widestRange = dr; }
            else                           { box.widestAxis = 2; box.widestRange = db; }
        }

        void WriteLe16(uint8_t* p, uint16_t v)
        {
            p[0] = static_cast<uint8_t>(v & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        }

        void WriteLe32(uint8_t* p, uint32_t v)
        {
            p[0] = static_cast<uint8_t>(v & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
            p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
        }
    }

    const char* CoverImage::GameTdbRegionFromCode(char regionChar)
    {
        switch (std::toupper(static_cast<unsigned char>(regionChar)))
        {
            case 'E':
            case 'T': return "US";
            case 'J': return "JA";
            case 'K': return "KO";
            case 'C': return "ZH";
            case 'D': return "DE";
            case 'F': return "FR";
            case 'H': return "NL";
            case 'I': return "IT";
            case 'R': return "RU";
            case 'S': return "ES";
            case 'O':
            case 'P':
            case 'U':
            case 'X':
            case 'V':
            case 'A':
            default:  return "EN";
        }
    }

    bool CoverImage::IsValidGameCode(const char* code4)
    {
        if (!code4) return false;
        for (int i = 0; i < 4; ++i)
        {
            unsigned char c = static_cast<unsigned char>(code4[i]);
            if (!std::isalnum(c)) return false;
        }
        return true;
    }

    bool CoverImage::JpegToPicoBmp(const uint8_t* jpegData, size_t jpegSize,
                                   std::vector<uint8_t>& outBmp,
                                   uint16_t* outPreview53x48,
                                   std::string* outError)
    {
        if (!jpegData || jpegSize < 16)
        {
            if (outError) *outError = "Empty JPEG";
            return false;
        }

        int srcW = 0, srcH = 0, srcComp = 0;
        uint8_t* srcRgb = stbi_load_from_memory(jpegData, static_cast<int>(jpegSize),
                                                &srcW, &srcH, &srcComp, 3);
        if (!srcRgb || srcW <= 0 || srcH <= 0)
        {
            if (outError) *outError = "JPEG decode failed";
            return false;
        }

        // 1. Bilinear scale into 106x96 RGB888 (fixed-point 8.8 math — super fast on ARM9!)
        for (int dy = 0; dy < kPicoBmpHeight; ++dy)
        {
            int syFixed = ((dy * 2 + 1) * srcH * 128) / kPicoBmpHeight - 128;
            if (syFixed < 0) syFixed = 0;
            int y0 = syFixed >> 8;
            int fy = syFixed & 0xFF;
            if (y0 >= srcH - 1) { y0 = srcH - 1; fy = 0; }
            int y1 = (y0 + 1 < srcH) ? (y0 + 1) : y0;

            const uint8_t* row0 = srcRgb + y0 * srcW * 3;
            const uint8_t* row1 = srcRgb + y1 * srcW * 3;
            uint8_t* dstRow = gResizedRgb + dy * kPicoBmpVisibleW * 3;

            for (int dx = 0; dx < kPicoBmpVisibleW; ++dx)
            {
                int sxFixed = ((dx * 2 + 1) * srcW * 128) / kPicoBmpVisibleW - 128;
                if (sxFixed < 0) sxFixed = 0;
                int x0 = sxFixed >> 8;
                int fx = sxFixed & 0xFF;
                if (x0 >= srcW - 1) { x0 = srcW - 1; fx = 0; }
                int x1 = (x0 + 1 < srcW) ? (x0 + 1) : x0;

                int w00 = (256 - fx) * (256 - fy);
                int w10 = fx * (256 - fy);
                int w01 = (256 - fx) * fy;
                int w11 = fx * fy;

                const uint8_t* p00 = row0 + x0 * 3;
                const uint8_t* p10 = row0 + x1 * 3;
                const uint8_t* p01 = row1 + x0 * 3;
                const uint8_t* p11 = row1 + x1 * 3;

                dstRow[dx * 3 + 0] = static_cast<uint8_t>((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11 + 32768) >> 16);
                dstRow[dx * 3 + 1] = static_cast<uint8_t>((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11 + 32768) >> 16);
                dstRow[dx * 3 + 2] = static_cast<uint8_t>((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11 + 32768) >> 16);
            }
        }

        stbi_image_free(srcRgb);

        // Optional 53x48 RGB555 live preview for the DS top screen (exact 2x2 average of 106x96!)
        if (outPreview53x48)
        {
            for (int ty = 0; ty < kCoverThumbH; ++ty)
            {
                const uint8_t* r0 = gResizedRgb + (ty * 2) * kPicoBmpVisibleW * 3;
                const uint8_t* r1 = gResizedRgb + (ty * 2 + 1) * kPicoBmpVisibleW * 3;
                for (int tx = 0; tx < kCoverThumbW; ++tx)
                {
                    int o0 = (tx * 2) * 3;
                    int o1 = (tx * 2 + 1) * 3;
                    uint8_t r = static_cast<uint8_t>((r0[o0 + 0] + r0[o1 + 0] + r1[o0 + 0] + r1[o1 + 0]) >> 2);
                    uint8_t g = static_cast<uint8_t>((r0[o0 + 1] + r0[o1 + 1] + r1[o0 + 1] + r1[o1 + 1]) >> 2);
                    uint8_t b = static_cast<uint8_t>((r0[o0 + 2] + r0[o1 + 2] + r1[o0 + 2] + r1[o1 + 2]) >> 2);
                    outPreview53x48[ty * kCoverThumbW + tx] =
                        static_cast<uint16_t>(0x8000u | ((r >> 3) & 31u) | (((g >> 3) & 31u) << 5) | (((b >> 3) & 31u) << 10));
                }
            }
        }

        // 2. Build 15-bit RGB555 color histogram
        std::memset(gHistCounts, 0, sizeof(gHistCounts));
        constexpr int kPixCount = kPicoBmpVisibleW * kPicoBmpHeight;
        for (int i = 0; i < kPixCount; ++i)
        {
            uint8_t r5 = gResizedRgb[i * 3 + 0] >> 3;
            uint8_t g5 = gResizedRgb[i * 3 + 1] >> 3;
            uint8_t b5 = gResizedRgb[i * 3 + 2] >> 3;
            uint16_t key = static_cast<uint16_t>((r5 << 10) | (g5 << 5) | b5);
            if (gHistCounts[key] < 65535) ++gHistCounts[key];
        }

        std::vector<ColorBin> bins;
        bins.reserve(2048);
        for (int key = 0; key < 32768; ++key)
        {
            if (gHistCounts[key] > 0)
            {
                ColorBin bin;
                bin.key = static_cast<uint16_t>(key);
                bin.count = gHistCounts[key];
                bin.r5 = static_cast<uint8_t>((key >> 10) & 31);
                bin.g5 = static_cast<uint8_t>((key >> 5) & 31);
                bin.b5 = static_cast<uint8_t>(key & 31);
                bins.push_back(bin);
            }
        }

        // 3. Median-Cut into up to 255 optimal boxes (index 0 reserved for black padding)
        std::vector<Box> boxes;
        boxes.reserve(255);
        if (!bins.empty())
        {
            Box root{};
            root.start = 0;
            root.end = static_cast<int>(bins.size());
            ComputeBoxBounds(bins, root);
            boxes.push_back(root);
        }

        while (boxes.size() < 255)
        {
            // Choose splittable box with largest (widestRange * totalPixels) score
            int bestIdx = -1;
            uint64_t bestScore = 0;
            for (size_t i = 0; i < boxes.size(); ++i)
            {
                if (boxes[i].end - boxes[i].start < 2 || boxes[i].widestRange == 0) continue;
                uint64_t score = static_cast<uint64_t>(boxes[i].widestRange) * boxes[i].totalPixels;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestIdx = static_cast<int>(i);
                }
            }
            if (bestIdx < 0) break;

            Box b = boxes[bestIdx];
            uint8_t axis = b.widestAxis;
            std::sort(bins.begin() + b.start, bins.begin() + b.end,
                      [axis](const ColorBin& x, const ColorBin& y) {
                          if (axis == 0) return x.r5 < y.r5;
                          if (axis == 1) return x.g5 < y.g5;
                          return x.b5 < y.b5;
                      });

            uint32_t half = b.totalPixels / 2;
            uint32_t acc = 0;
            int split = b.start + 1;
            for (int i = b.start; i < b.end - 1; ++i)
            {
                acc += bins[i].count;
                split = i + 1;
                if (acc >= half) break;
            }

            Box left{}, right{};
            left.start = b.start; left.end = split;
            right.start = split;  right.end = b.end;
            ComputeBoxBounds(bins, left);
            ComputeBoxBounds(bins, right);

            boxes[bestIdx] = left;
            boxes.push_back(right);
        }

        // 4. Assemble 13,366-byte standard bottom-up 8bpp 128x96 BMP
        outBmp.assign(kPicoBmpFileSize, 0);
        uint8_t* bmp = outBmp.data();

        // BITMAPFILEHEADER (14 bytes)
        bmp[0] = 'B'; bmp[1] = 'M';
        WriteLe32(bmp + 2,  kPicoBmpFileSize);
        WriteLe32(bmp + 10, 0x436); // pixel data offset

        // BITMAPINFOHEADER (40 bytes)
        WriteLe32(bmp + 14, 40);                  // biSize
        WriteLe32(bmp + 18, kPicoBmpWidth);       // biWidth = 128
        WriteLe32(bmp + 22, kPicoBmpHeight);      // biHeight = +96 (bottom-up!)
        WriteLe16(bmp + 26, 1);                   // biPlanes
        WriteLe16(bmp + 28, 8);                   // biBitCount = 8bpp
        WriteLe32(bmp + 30, 0);                   // biCompression = BI_RGB
        WriteLe32(bmp + 34, kPicoBmpWidth * kPicoBmpHeight); // biSizeImage
        WriteLe32(bmp + 38, 2835);                // biXPelsPerMeter
        WriteLe32(bmp + 42, 2835);                // biYPelsPerMeter
        WriteLe32(bmp + 46, 256);                 // biClrUsed = 256
        WriteLe32(bmp + 50, 256);                 // biClrImportant

        // Palette at 0x36 (256 * 4 BGRA bytes): index 0 = solid black (0,0,0) for padding
        std::memset(gColorLut, 0, sizeof(gColorLut));
        uint8_t* pal = bmp + 0x36;
        pal[0] = 0; pal[1] = 0; pal[2] = 0; pal[3] = 0;

        for (size_t bi = 0; bi < boxes.size(); ++bi)
        {
            uint8_t palIdx = static_cast<uint8_t>(bi + 1);
            uint64_t rSum = 0, gSum = 0, bSum = 0, wSum = 0;
            for (int i = boxes[bi].start; i < boxes[bi].end; ++i)
            {
                const auto& c = bins[i];
                uint64_t w = c.count;
                rSum += static_cast<uint64_t>((c.r5 << 3) | (c.r5 >> 2)) * w;
                gSum += static_cast<uint64_t>((c.g5 << 3) | (c.g5 >> 2)) * w;
                bSum += static_cast<uint64_t>((c.b5 << 3) | (c.b5 >> 2)) * w;
                wSum += w;
                gColorLut[c.key] = palIdx;
            }
            uint8_t r = wSum ? static_cast<uint8_t>(rSum / wSum) : 0;
            uint8_t g = wSum ? static_cast<uint8_t>(gSum / wSum) : 0;
            uint8_t b = wSum ? static_cast<uint8_t>(bSum / wSum) : 0;
            pal[palIdx * 4 + 0] = b;
            pal[palIdx * 4 + 1] = g;
            pal[palIdx * 4 + 2] = r;
            pal[palIdx * 4 + 3] = 0;
        }

        // Write bottom-up pixel rows (row 0 in BMP = bottom row 95 of image!)
        uint8_t* pixels = bmp + 0x436;
        for (int y = 0; y < kPicoBmpHeight; ++y)
        {
            const uint8_t* srcRow = gResizedRgb + y * kPicoBmpVisibleW * 3;
            uint8_t* dstRow = pixels + (kPicoBmpHeight - 1 - y) * kPicoBmpWidth;
            for (int x = 0; x < kPicoBmpVisibleW; ++x)
            {
                uint8_t r5 = srcRow[x * 3 + 0] >> 3;
                uint8_t g5 = srcRow[x * 3 + 1] >> 3;
                uint8_t b5 = srcRow[x * 3 + 2] >> 3;
                uint16_t key = static_cast<uint16_t>((r5 << 10) | (g5 << 5) | b5);
                dstRow[x] = gColorLut[key];
            }
            // Columns 106..127 remain 0 (black padding)
        }

        return true;
    }
}
