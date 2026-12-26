#pragma once
#include <cstdint>
#include "Theme.h"

namespace ui
{
    enum class SpriteId : uint8_t
    {
        Cloud = 0,
        Download,
        Check,
        Wifi,
        Refresh,
        Launcher,
        Save,
        Tool,
        Upload,
        Warn,
        Folder,
        Cover,
        Lab,
        Count
    };

    inline const char* const* GetSpriteRows(SpriteId id)
    {
        static const char* const kCloud[16] = {
            "................",
            "................",
            ".....BBBBBB.....",
            "...BBBBBBBBBB...",
            "..BBBBBBBBBBBB..",
            ".BBBBBBWWBBBBBB.",
            ".BBBBBWWWWBBBBB.",
            "BBBBBBWWWWBBBBBB",
            "BBBBWWWWWWWWBBBB",
            "BBBBBWWWWWWBBBBB",
            ".BBBBBWWWWBBBBB.",
            "..BBBBBBBBBBBB..",
            "...BBBBBBBBBB...",
            "................",
            "................",
            "................",
        };
        static const char* const kDownload[16] = {
            "................",
            "......BBBB......",
            "......BBBB......",
            "......BBBB......",
            "......BBBB......",
            "...BBBBBBBBBB...",
            "....BBBBBBBB....",
            ".....BBBBBB.....",
            "......BBBB......",
            ".......BB.......",
            "..WW........WW..",
            "..WW........WW..",
            "..WWWWWWWWWWWW..",
            "..WWWWWWWWWWWW..",
            "................",
            "................",
        };
        static const char* const kCheck[16] = {
            "................",
            "................",
            "............EE..",
            "...........EEE..",
            "..........EEEE..",
            ".........EEEE...",
            "..EE....EEEE....",
            "..EEE..EEEE.....",
            "...EEEEEEE......",
            "....EEEEE.......",
            ".....EEE........",
            "......E.........",
            "................",
            "................",
            "................",
            "................",
        };
        static const char* const kWifi[16] = {
            "................",
            "................",
            "....EEEEEEEE....",
            "..EEE......EEE..",
            ".EE..........EE.",
            ".....EEEEEE.....",
            "...EEE....EEE...",
            "................",
            "......EEEE......",
            ".....EE..EE.....",
            "................",
            ".......EE.......",
            "......EEEE......",
            ".......EE.......",
            "................",
            "................",
        };
        static const char* const kRefresh[16] = {
            "................",
            ".....BBBBBB.....",
            "...BB......BB...",
            "..BB........BB..",
            "..BB...BB....B..",
            "..BB..BBB.......",
            "..BB.BBBBBBB....",
            "..BB..BBB.......",
            "..BB...BB.......",
            "..BB........BB..",
            "...BB......BB...",
            "....BBBBBBBB....",
            "......BBBB......",
            "................",
            "................",
            "................",
        };
        static const char* const kLauncher[16] = {
            "................",
            "..WWWWWWWWWW....",
            "..WKKKKKKKKW....",
            "..WKKKKKKKKW....",
            "..WKKKKKKKKW....",
            "..WWWWWWWWWW....",
            "................",
            "....WWWWWWWWWW..",
            "....WKKKKKKKKW..",
            "....WKKWWWWKKW..",
            "....WKKKKKKKKW..",
            "....WWWWWWWWWW..",
            "................",
            "................",
            "................",
            "................",
        };
        static const char* const kSave[16] = {
            "................",
            "..WWWWWWWWWW....",
            "..WSSSKSSSSWW...",
            "..WSSSKSSSSS.W..",
            "..WSSSSSSSSS.W..",
            "..W........W.W..",
            "..W.KKKKKK.W.W..",
            "..W.KKKKKE.W.W..",
            "..W.KKKKEK.W.W..",
            "..W.KEKKEK.W.W..",
            "..W.KKEEK..W.W..",
            "..W.KKKEKK.W.W..",
            "..W.KKKKKK.W.W..",
            "..WWWWWWWWWWWW..",
            "................",
            "................",
        };
        static const char* const kTool[16] = {
            "................",
            ".........GGGG...",
            "........GG..GG..",
            "........G....GG.",
            ".........GG..GG.",
            "........GGGGGG..",
            ".......GGGG.....",
            "......GGGG......",
            ".....GGGG.......",
            "....GGGG........",
            "...GGGG.........",
            "..GGGG..........",
            "..GGG...........",
            "...G............",
            "................",
            "................",
        };
        static const char* const kUpload[16] = {
            "................",
            ".......EE.......",
            "......EEEE......",
            ".....EEEEEE.....",
            "....EEEEEEEE....",
            "...EEEEEEEEEE...",
            "......EEEE......",
            "......EEEE......",
            "......EEEE......",
            "......EEEE......",
            "..WW........WW..",
            "..WW........WW..",
            "..WWWWWWWWWWWW..",
            "..WWWWWWWWWWWW..",
            "................",
            "................",
        };
        static const char* const kWarn[16] = {
            "................",
            ".......RR.......",
            "......RRRR......",
            ".....RRWRRR.....",
            ".....RRWRRR.....",
            "....RRRWRRRR....",
            "....RRRWRRRR....",
            "...RRRRWRRRRR...",
            "...RRRRWRRRRR...",
            "..RRRRRWRRRRRR..",
            "..RRRRRRRRRRRR..",
            ".RRRRRRWRRRRRRR.",
            ".RRRRRRRRRRRRRR.",
            "..RRRRRRRRRRRR..",
            "................",
            "................",
        };
        static const char* const kFolder[16] = {
            "................",
            "................",
            "..GGGGGG........",
            ".GGGGGGGG.......",
            ".GGGGGGGGGGGGG..",
            ".GSSSSSSSSSSSG..",
            ".GSSSSSSSSSSSG..",
            ".GSSSSSSSSSSSG..",
            ".GSSSSSSSSSSSG..",
            ".GSSSSSSSSSSSG..",
            ".GSSSSSSSSSSSG..",
            ".GGGGGGGGGGGGG..",
            "................",
            "................",
            "................",
            "................",
        };
        static const char* const kCover[16] = {
            "................",
            "..WWWWWWWWWWWW..",
            "..WBBWBBBBBBBW..",
            "..WBBWBBBBBBBW..",
            "..WBBWBWWWWWBW..",
            "..WBBWBWGGWWBW..",
            "..WBBWBWGGWWBW..",
            "..WBBWBWWWWWBW..",
            "..WBBWBBBBBBBW..",
            "..WBBWEEEEEEEW..",
            "..WBBWEEEEEEEW..",
            "..WBBWBBBBBBBW..",
            "..WBBWBBBBBBBW..",
            "..WWWWWWWWWWWW..",
            "................",
            "................",
        };
        static const char* const kLab[16] = {
            "................",
            ".....KKKKKK.....",
            "...KKRRRRRRKK...",
            "..KRRRRRRRRRRK..",
            "..KRRRRRRRRRRK..",
            ".KRRRRRRRRRRRRK.",
            ".KRRRRKKKKRRRRK.",
            ".KKKKKWWWWKKKKK.",
            ".KKKKKWBBWKKKKK.",
            ".KWWWWKKKKWWWWK.",
            ".KWWWWWWWWWWWWK.",
            "..KWWWWWWWWWWK..",
            "..KWWWWWWWWWWK..",
            "...KKWWWWWWKK...",
            ".....KKKKKK.....",
            "................",
        };

        switch (id)
        {
            case SpriteId::Cloud:    return kCloud;
            case SpriteId::Download: return kDownload;
            case SpriteId::Check:    return kCheck;
            case SpriteId::Wifi:     return kWifi;
            case SpriteId::Refresh:  return kRefresh;
            case SpriteId::Launcher: return kLauncher;
            case SpriteId::Save:     return kSave;
            case SpriteId::Tool:     return kTool;
            case SpriteId::Upload:   return kUpload;
            case SpriteId::Warn:     return kWarn;
            case SpriteId::Folder:   return kFolder;
            case SpriteId::Cover:    return kCover;
            case SpriteId::Lab:      return kLab;
            default:                 return kCloud;
        }
    }
}
