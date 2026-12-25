// FR_Biomes.h: the atlas biomes and the exclusions file config/excluded_biomes.txt. Free of PluginSDK.h:
// test/test_biomes.cpp compiles it alone.
//
// A biome id is the node's row in the game's EndgameMapBiomes table (AtlasNode::biome). PoE2 1.0 has 16 rows: 0 Water,
// 1 Mountain, 2 Grass, 3 Forest, 4 Swamp, 5 Desert, 6 EzomyteCity, 7 FaridunCity, 8 VaalCity, 9 BreachCity (Breach
// Stronghold), 10 Ocean, 11 Island, 12 OriathCity, 13 KaruiCastle, 14 MarakethCastle, 15 EzomyteCastle. The castles are
// shown by the name of their BossWorldArea ("Karui Castle"), as in the desktop's biome.json. ForetoldRewards.cpp's
// BiomeKey holds one name key per row in this order.
//
// The file lists the EXCLUDED ids, so a biome that a file does not know (one written before 1.0 ends at 12) is not
// excluded. An id outside 0..15 is kept: plans compare the node's raw id, so it applies once the game adds that biome.
#pragma once

#include <istream>
#include <ostream>
#include <set>
#include <string>

namespace FR {

inline constexpr int kBiomeCount = 16;
// The one biome that may START a route while excluded (FR_Route.h MayBegin, ForetoldRewards.cpp IsEligible).
inline constexpr int kBiomeBreachStronghold = 9;

// A fresh install's exclusions.
inline std::set<int> DefaultExcludedBiomes() { return { kBiomeBreachStronghold }; }

// One id per line; '#' starts a comment line, and a line that does not begin with a number is skipped ("12 Oriath"
// reads 12).
inline std::set<int> ParseExcludedBiomes(std::istream& in) {
    std::set<int> ids;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        line.erase(0, i);
        if (line.empty() || line[0] == '#') continue;
        try { ids.insert(std::stoi(line)); } catch (...) {}
    }
    return ids;
}

// What ParseExcludedBiomes reads, under a legend that names every id.
inline void WriteExcludedBiomes(std::ostream& out, const std::set<int>& ids) {
    out << "# ForetoldRewards excluded biomes, one id per line.\n";
    out << "# 0=Water 1=Mountain 2=Grass 3=Forest 4=Swamp 5=Desert 6-8=City\n";
    out << "# 9=Breach Stronghold 10=Ocean 11=Island 12=Oriath\n";
    out << "# 13=Karui Castle 14=Maraketh Castle 15=Ezomyte Castle\n";
    for (int id : ids) out << id << "\n";
}

}  // namespace FR
