// FR_Calc.h: the client's foretold reward function, reimplemented offline and bit-exact (the game is never called).
//
// A reward is a pure function of {lineSeed, a3, a4, count} over a static weighted pool and the line's stat values
// ("v57": Core::Weights, they follow the player's Atlas). a3 and a4: FR_Route.h.
//   * PRNG     a 4-word WELL512 variant. The game keeps a counter word too but never reads it.
//   * seed     init_by_array style: 7 mixing rounds (x1664525, + the four seed words), 4 rounds (x1566083941, -k),
//              8 WELL steps.
//   * pick     a streaming weighted reservoir over the eligible rows: draw in [0, running total), take the row when the
//              draw is below its weight. So the row ORDER is part of the result.
//   * eligible weight > 0, and no condition or v57[condKey] != 0.
//   * second   with v57[CALC_KEY_COMPOUND] percent (a d100 on its own seed) a second reward is picked with count = 1,
//              without the rows whose Mod shares a family with the first.
// Checked against the game: 25 cells of its own function on 0.5.2 (test/test_calc.cpp) and the rewards it showed on
// 1.0.0.4.3 (test/test_route.cpp).
//
// After every game patch: Stats.dat rows move, so re-derive the keys and rows by Stat Id even when the pool did not
// change. A runtime stat key is the Stats row + 1; rewardStatRid is the row itself. The numbers here are 1.0.1.1's.
//   unique gate   map_ritual_rite_enable_better_specific_item_rewards   condKey in the pool
//   compound      map_ritual_rite_additional_modifier_chance_%          CALC_KEY_COMPOUND
//   path cap      map_ritual_rite_additional_maps                       FR_Core.h WEIGHT_CAP_KEY
// Gates: tools/plugin_stat_ids/check.py (the keys), tools/foretold_pool_check.py (the pool's Stat1 rows and families).
// The weights and the row order have no gate: diff RitualAtlasLineMods.datc64 against the last unpack.
#pragma once

#include <cstdint>
#include <vector>
#include <string>
#include <map>

namespace FR {

// v57 as the calculation reads it: stat key -> the sum of the table's rows for that key.
using LineWeights = std::map<int32_t, int32_t>;

// RitualAtlasLineMods.datc64 in its own row order (FR_RewardText AllRewards is grouped instead). weight = row+0x10;
// condKey = 0 or the condition's stat key; rewardStatRid = the Stats row of the Mod's Stat1. The game keeps a second
// reward off every Mod that shares a Families entry with the first; Stat1 stands in for the family, because the 67 Mods
// make the same 47 groups either way (foretold_pool_check.py). Three Other Maps Mods also share a second stat,
// ritual_additional_core_league_level: that is no family and excludes nothing.
struct CalcPoolRow { int32_t weight; int32_t condKey; int32_t rewardStatRid; const char* id; };

inline const std::vector<CalcPoolRow>& CalcPool() {
    static const std::vector<CalcPoolRow> k = {
        /* 0*/ {65000,    0, 25863, "RitualRiteOtherMapsIncreasedTribute"},
        /* 1*/ {48750,    0, 25864, "RitualRiteOtherMapsFreeRerolls"},
        /* 2*/ {65000,    0, 25865, "RitualRiteOtherMapsRerollCost"},
        /* 3*/ {0,        0, 25866, "RitualRiteOtherMapsAdditionalRerolls"},
        /* 4*/ {65000,    0, 26612, "RitualRiteOtherMapsAdditionalPacks"},
        /* 5*/ {65000,    0, 26613, "RitualRiteOtherMapsRewardsAmount"},
        /* 6*/ {1800,     0, 26528, "RitualRiteContainsVeryRareUnique"},
        /* 7*/ {30,   25812, 25868, "RitualRiteContainsMageblood"},
        /* 8*/ {30,   25812, 26519, "RitualRiteContainsHeadhunter"},
        /* 9*/ {30,   25812, 26520, "RitualRiteContainsKalandrasTouch"},
        /*10*/ {120,  25812, 26521, "RitualRiteContainsQueenOfTheForest"},
        /*11*/ {120,  25812, 26522, "RitualRiteContainsAlphasHowl"},
        /*12*/ {120,  25812, 26523, "RitualRiteContainsDefianceOfDestiny"},
        /*13*/ {120,  25812, 26524, "RitualRiteContainsYokeOfSuffering"},
        /*14*/ {120,  25812, 26525, "RitualRiteContainsAstramentis"},
        /*15*/ {120,  25812, 26526, "RitualRiteContainsDreamFragments"},
        /*16*/ {120,  25812, 26527, "RitualRiteContainsOriginalSin"},
        /*17*/ {0,        0, 25869, "RitualRiteContainsOmenGreaterAnnulment"},
        /*18*/ {18900,    0, 26541, "RitualRiteContainsOmenAmelioration"},
        /*19*/ {3500,     0, 26542, "RitualRiteContainsOmenWhittling"},
        /*20*/ {700,      0, 26543, "RitualRiteContainsOmenSinistralErasure"},
        /*21*/ {700,      0, 26544, "RitualRiteContainsOmenDextralErasure"},
        /*22*/ {0,        0, 26545, "RitualRiteContainsOmenCorruption"},
        /*23*/ {28350,    0, 26546, "RitualRiteContainsOmenSinistralExaltation"},
        /*24*/ {28350,    0, 26547, "RitualRiteContainsOmenDextralExaltation"},
        /*25*/ {700,      0, 26548, "RitualRiteContainsOmenSinistralAnnulment"},
        /*26*/ {700,      0, 26549, "RitualRiteContainsOmenDextralAnnulment"},
        /*27*/ {3500,     0, 26567, "RitualRiteContainsOmenBlessed"},
        /*28*/ {140,      0, 26568, "RitualRiteContainsOmenChance"},
        /*29*/ {700,      0, 26569, "RitualRiteContainsOmenSanctification"},
        /*30*/ {3500,     0, 26570, "RitualRiteContainsOmenDextralCrystallisation"},
        /*31*/ {3500,     0, 26571, "RitualRiteContainsOmenSinistralCrystallisation"},
        /*32*/ {10000,    0, 25867, "RitualRiteContainsDivineOrbs"},
        /*33*/ {5000,     0, 25867, "RitualRiteContainsDivineOrbs2"},
        /*34*/ {2000,     0, 25867, "RitualRiteContainsDivineOrbs5"},
        /*35*/ {20833,    0, 25870, "RitualRiteContainsChaosOrbs2"},
        /*36*/ {10417,    0, 25870, "RitualRiteContainsChaosOrbs4"},
        /*37*/ {5208,     0, 25870, "RitualRiteContainsChaosOrbs8"},
        /*38*/ {100000,   0, 25871, "RitualRiteContainsExaltedOrbs2"},
        /*39*/ {50000,    0, 25871, "RitualRiteContainsExaltedOrbs4"},
        /*40*/ {25000,    0, 25871, "RitualRiteContainsExaltedOrbs8"},
        /*41*/ {2500,     0, 26529, "RitualRiteContainsOrbsOfAnnulment"},
        /*42*/ {1250,     0, 26529, "RitualRiteContainsOrbsOfAnnulment2"},
        /*43*/ {2500,     0, 26530, "RitualRiteContainsOrbsOfChance"},
        /*44*/ {1250,     0, 26530, "RitualRiteContainsOrbsOfChance2"},
        /*45*/ {20400,    0, 26531, "RitualRiteContainsGreaterAugmentation2"},
        /*46*/ {10200,    0, 26531, "RitualRiteContainsGreaterAugmentation4"},
        /*47*/ {5100,     0, 26531, "RitualRiteContainsGreaterAugmentation8"},
        /*48*/ {11017,    0, 26532, "RitualRiteContainsGreaterTransmutation2"},
        /*49*/ {5508,     0, 26532, "RitualRiteContainsGreaterTransmutation4"},
        /*50*/ {2754,     0, 26532, "RitualRiteContainsGreaterTransmutation8"},
        /*51*/ {1792,     0, 26533, "RitualRiteContainsGreaterChaos"},
        /*52*/ {896,      0, 26533, "RitualRiteContainsGreaterChaos2"},
        /*53*/ {358,      0, 26533, "RitualRiteContainsGreaterChaos5"},
        /*54*/ {5733,     0, 26534, "RitualRiteContainsGreaterRegal"},
        /*55*/ {2867,     0, 26534, "RitualRiteContainsGreaterRegal2"},
        /*56*/ {1147,     0, 26534, "RitualRiteContainsGreaterRegal5"},
        /*57*/ {3480,     0, 26535, "RitualRiteContainsGreaterExalt"},
        /*58*/ {1740,     0, 26535, "RitualRiteContainsGreaterExalt2"},
        /*59*/ {696,      0, 26535, "RitualRiteContainsGreaterExalt5"},
        /*60*/ {6100,     0, 26536, "RitualRiteContainsPerfectAugmentation"},
        /*61*/ {3050,     0, 26536, "RitualRiteContainsPerfectAugmentation2"},
        /*62*/ {3300,     0, 26537, "RitualRiteContainsPerfectTransmutation"},
        /*63*/ {1650,     0, 26537, "RitualRiteContainsPerfectTransmutation2"},
        /*64*/ {438,      0, 26538, "RitualRiteContainsPerfectChaos"},
        /*65*/ {1400,     0, 26539, "RitualRiteContainsPerfectRegal"},
        /*66*/ {420,      0, 26540, "RitualRiteContainsPerfectExalt"},
    };
    return k;
}

// One eligible reward of the line's pool, whatever the route (BuildPool).
struct PoolEntry {
    std::string id;             // RitualRite* mod id (matches FR_RewardText / CalcPool)
    int32_t     weight = 0;     // CalcPoolRow::weight
    double      probability = 0.0;  // weight / the eligible weights' sum: the odds of one draw
};

// The eligible pool rows (the gate of RewardCalc::PickRow) with their odds per draw.
inline void BuildPool(const LineWeights& v57, std::vector<PoolEntry>& out) {
    out.clear();
    const auto& pool = CalcPool();
    auto lookup = [&](int32_t k) -> int32_t {
        auto it = v57.find(k);
        return (it == v57.end()) ? 0 : it->second;
    };
    uint64_t total = 0;
    for (const auto& r : pool) {
        if (r.weight <= 0) continue;
        bool eligible = (r.condKey == 0) || (lookup(r.condKey) != 0);
        if (!eligible) continue;
        total += static_cast<uint32_t>(r.weight);
        PoolEntry e; e.id = r.id; e.weight = r.weight;
        out.push_back(std::move(e));
    }
    if (total > 0)
        for (auto& e : out)
            e.probability = static_cast<double>(static_cast<uint32_t>(e.weight)) / static_cast<double>(total);
}

constexpr int32_t CALC_KEY_COMPOUND = 26250;          // map_ritual_rite_additional_modifier_chance_%
constexpr uint32_t CALC_GATE_SEED4  = 0x91DA3AD9u;    // the 4th seed word (count) of the compound d100

// One draw per step.
struct CalcWell {
    uint32_t w[4];
    uint32_t step() {
        uint32_t s1 = w[0], s2 = w[1], s3 = w[2], s4 = w[3];
        w[0] = s2;
        uint32_t v9  = s3 ^ s2 ^ (s1 & 0x7FFFFFFFu);
        uint32_t v10 = (s4 << 1) ^ s4;
        uint32_t v11 = v10 ^ v9 ^ (v9 >> 1);            w[3] = v11;
        uint32_t v12 = (v11 & 1u) ? 0xFFFFFFFFu : 0u;
        w[1] = s3 ^ (v12 & 0x8F7011EEu);
        uint32_t v13 = v10 ^ (v11 << 10) ^ (v12 & 0xFC78FF1Fu); w[2] = v13;
        uint32_t sum  = s2 + (v13 >> 8);
        uint32_t term = (sum & 1u) ? 0x3793FDFFu : 0u;
        return v11 ^ sum ^ term;
    }
};

inline CalcWell CalcSeedInit(uint32_t lineSeed, uint32_t a3, uint32_t a4, uint32_t count) {
    const uint32_t seed[4] = { lineSeed, a3, a4, count };
    uint32_t W[4] = { 0x40336052u, 0xCFA3723Cu, 0x3CAC5F71u, 0x3793FDFFu };
    int k = 1;
    for (int it = 0; it < 7; ++it) {                    // phase 1: x1664525 + seed[0..3]
        int m1 = (k + 1) & 3, m2 = (k + 2) & 3, m3 = (k + 3) & 3;
        uint32_t v8  = W[m1];
        uint32_t tmp = W[k] ^ W[m3] ^ v8;
        uint32_t v10 = 1664525u * (tmp ^ (tmp >> 27));
        W[m1] = v8 + v10;
        uint32_t t = (uint32_t)k + ((it < 4) ? seed[it] : 0u) + v10;
        W[m2] += t;
        W[k]   = t;
        k = m1;
    }
    for (int it = 0; it < 4; ++it) {                    // phase 2: x1566083941 - k
        int m1 = (k + 1) & 3, m2 = (k + 2) & 3, m3 = (k + 3) & 3;
        uint32_t v19 = W[m1];
        uint32_t s   = W[k] + v19 + W[m3];
        uint32_t p   = 1566083941u * (s ^ (s >> 27));
        uint32_t v22 = p - (uint32_t)k;
        W[m1] = p ^ v19;
        W[m2] ^= v22;
        W[k]   = v22;
        k = m1;
    }
    CalcWell wl{ { W[0], W[1], W[2], W[3] } };
    for (int i = 0; i < 8; ++i) wl.step();              // inline tempering = 8 WELL steps
    return wl;
}

// An unbiased uniform in [0, range) by rejection, as the game draws it.
inline uint32_t CalcDrawB(CalcWell& W, uint32_t range) {
    if (range <= 1) return 0;
    const uint32_t q   = 0xFFFFFFFFu / range;
    const uint32_t rem = 0xFFFFFFFFu % range;
    for (;;) {
        uint32_t v = W.step();
        if (rem == range - 1 || v < q * range) return v % range;
    }
}

class RewardCalc {
public:
    void SetWeights(LineWeights v57) { m_v57 = std::move(v57); }
    int32_t Lookup(int32_t key) const {
        auto it = m_v57.find(key);
        return (it == m_v57.end()) ? 0 : it->second;
    }

    // The reward Mods Ids at (a3, a4): one, or two when the compound gate fires.
    std::vector<std::string> Compute(uint32_t lineSeed, int a3, int a4) const {
        std::vector<std::string> out;
        const auto& pool = CalcPool();
        int r0 = PickRow(lineSeed, (uint32_t)a3, (uint32_t)a4, 0u, -1);
        if (r0 < 0) return out;
        out.push_back(pool[(size_t)r0].id);

        int32_t chance = Lookup(CALC_KEY_COMPOUND);
        if (chance > 0) {
            bool second = (chance >= 100);
            if (!second) {
                CalcWell g = CalcSeedInit(lineSeed, (uint32_t)a3, (uint32_t)a4, CALC_GATE_SEED4);
                second = ((int32_t)CalcDrawB(g, 100) < chance);
            }
            if (second) {
                int r1 = PickRow(lineSeed, (uint32_t)a3, (uint32_t)a4, 1u,
                                 pool[(size_t)r0].rewardStatRid);
                if (r1 >= 0) out.push_back(pool[(size_t)r1].id);
            }
        }
        return out;
    }

private:
    // The picked pool row, -1 when none is eligible. A second pick passes the first one's rewardStatRid (CalcPoolRow).
    int PickRow(uint32_t lineSeed, uint32_t a3, uint32_t a4, uint32_t count,
                int32_t excludedStatRid) const {
        CalcWell W = CalcSeedInit(lineSeed, a3, a4, count);
        const auto& pool = CalcPool();
        uint32_t total = 0;
        int sel = -1;
        for (int i = 0; i < (int)pool.size(); ++i) {
            const CalcPoolRow& r = pool[(size_t)i];
            if (excludedStatRid >= 0 && r.rewardStatRid == excludedStatRid) continue;
            if (r.weight <= 0) continue;
            bool eligible = (r.condKey == 0) || (Lookup(r.condKey) != 0);
            if (!eligible) continue;
            total += (uint32_t)r.weight;
            if (CalcDrawB(W, total) < (uint32_t)r.weight) sel = i;
        }
        return sel;
    }

    LineWeights m_v57;
};

// Every reward the line's routes can meet: table[a3][a4] = the Mods ids at that step, for a3 in
// 1..a3max and a4 in 0..a4max (row 0 is empty: the START carries no reward).
using RewardTable = std::vector<std::vector<std::vector<std::string>>>;
inline RewardTable BuildRewardTable(const LineWeights& v57, uint32_t lineSeed, int a3max, int a4max) {
    RewardTable table(static_cast<size_t>(a3max) + 1, std::vector<std::vector<std::string>>(static_cast<size_t>(a4max) + 1));
    RewardCalc calc;
    calc.SetWeights(v57);
    for (int a3 = 1; a3 <= a3max; ++a3)
        for (int a4 = 0; a4 <= a4max; ++a4)
            table[static_cast<size_t>(a3)][static_cast<size_t>(a4)] = calc.Compute(lineSeed, a3, a4);
    return table;
}

} // namespace FR
