// FR_Biomes.h — the atlas biomes and the biome exclusions file (config/excluded_biomes.txt).
//
// A biome id is the atlas node's BiomeId, read through ctx->Atlas (UISTATE detail, AtlasNode::biome):
// the row of the game's EndgameMapBiomes table. PoE2 1.0 (11.12.2026) has 16 rows. Rows 0..12 keep
// their pre-1.0 index and Id: 0 Water, 1 Mountain, 2 Grass, 3 Forest, 4 Swamp, 5 Desert,
// 6 EzomyteCity, 7 FaridunCity, 8 VaalCity, 9 BreachCity (Breach Stronghold), 10 Ocean, 11 Island,
// 12 OriathCity. 1.0 adds 13 KaruiCastle, 14 MarakethCastle, 15 EzomyteCastle; the plugin names them
// after their castle (the row's BossWorldArea: "Karui Castle", ...), as the desktop's biome.json does.
// ForetoldRewards.cpp's BiomeKey holds one name key per row in this order (test/test_biomes.cpp).
//
// The file keeps the EXCLUDED ids, one per line; a biome the file does not list is not excluded.
// So a file written before 1.0 (ids 0..12 only) loads with the castles not excluded, which is also
// a fresh install's choice for them (only Breach Stronghold is excluded by default). An id outside
// 0..15 is kept as written: routing compares the node's raw byte, so a hand-written id of a biome
// the game adds later still applies.
//
// This header stays free of PluginSDK.h (test/test_biomes.cpp compiles it alone).
#pragma once

#include <istream>
#include <ostream>
#include <set>
#include <string>

namespace FR {

// EndgameMapBiomes rows on PoE2 1.0.
inline constexpr int kBiomeCount = 16;
// Breach Stronghold: the one biome that may START a path while excluded (ForetoldRewards.cpp
// ClassifyMapForRouting / IsEligible).
inline constexpr int kBiomeBreachStronghold = 9;

// A fresh install's exclusions: Breach Stronghold only.
inline std::set<int> DefaultExcludedBiomes() { return { kBiomeBreachStronghold }; }

// The ids of an exclusions file: one per line, '#' starts a comment line, blank lines and lines
// without a leading number are skipped (a line is trimmed first; "12 Oriath" reads 12).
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

// Writes the file ParseExcludedBiomes reads: a comment naming every id, then the ids.
inline void WriteExcludedBiomes(std::ostream& out, const std::set<int>& ids) {
    out << "# ForetoldRewards excluded biomes, one id per line.\n";
    out << "# 0=Water 1=Mountain 2=Grass 3=Forest 4=Swamp 5=Desert 6-8=City\n";
    out << "# 9=Breach Stronghold 10=Ocean 11=Island 12=Oriath\n";
    out << "# 13=Karui Castle 14=Maraketh Castle 15=Ezomyte Castle\n";
    for (int id : ids) out << id << "\n";
}

}  // namespace FR
