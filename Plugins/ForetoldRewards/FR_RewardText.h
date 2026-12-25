// FR_RewardText.h: the catalog of the 67 foretold rewards: label key, group and price name of every Mods Id in
// FR_Calc.h's pool. "OtherMaps" ids are Foretold Proliferation, "Contains" ids Foretold Bounty.
//
// Texts follow the program language: a reward's label is the plugin text "reward_<Mods Id>" (lang/<code>.json; the prefix
// is listed in lang/dynamic_prefixes.txt, the English is the plugin's own wording). This header stays free of PluginSDK.h:
// it hands out keys, ForetoldRewards.cpp draws them. test/test_view.cpp checks that lang/en.json has every key.
#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cctype>

namespace FR {

struct RewardDef {
    const char* id;       // Mods.datc64 Id
    const char* labelId;  // the Mods Id whose label is shown: = id but for the swap below
    const char* group;    // "Proliferation" | "Unique" | "Omen" | "Currency" | "Crafting"; an id, drawn as the text of the group
};

inline constexpr const char* kRewardKeyPrefix = "reward_";
inline std::string RewardKey(const std::string& labelId) { return kRewardKeyPrefix + labelId; }

// Intentional workaround: the game's table has the BASE Chaos Orb and Exalted Orb rewards swapped. A map whose reward id
// is RitualRiteContainsChaosOrbs* gives Exalted Orbs in the game, and the other way round, in every quantity. The two are
// swapped here in the data, the label in AllRewards and the price name in RewardPriceTable, so that every surface agrees.
// Greater and Perfect orbs and the quantities are right. When the game corrects its table, delete the pairs and both uses.
inline const char* const kChaosExaltSwapPairs[][2] = {
    { "RitualRiteContainsChaosOrbs2", "RitualRiteContainsExaltedOrbs2" },
    { "RitualRiteContainsChaosOrbs4", "RitualRiteContainsExaltedOrbs4" },
    { "RitualRiteContainsChaosOrbs8", "RitualRiteContainsExaltedOrbs8" },
};
inline void ApplyChaosExaltLabelKostyl(std::vector<RewardDef>& v) {
    auto find = [&](const char* id) -> RewardDef* { for (auto& d : v) if (std::string(d.id) == id) return &d; return nullptr; };
    for (auto& p : kChaosExaltSwapPairs) {
        RewardDef* a = find(p[0]); RewardDef* b = find(p[1]);
        if (a && b) { const char* t = a->labelId; a->labelId = b->labelId; b->labelId = t; }
    }
}

// The catalog, grouped for the picker.
inline const std::vector<RewardDef>& AllRewards() {
    static const std::vector<RewardDef> k = [] {
        std::vector<RewardDef> v = {
        // Proliferation: for the other maps of the line (6)
        {"RitualRiteOtherMapsIncreasedTribute",             "RitualRiteOtherMapsIncreasedTribute",             "Proliferation"},
        {"RitualRiteOtherMapsRewardsAmount",                "RitualRiteOtherMapsRewardsAmount",                "Proliferation"},
        {"RitualRiteOtherMapsAdditionalPacks",              "RitualRiteOtherMapsAdditionalPacks",              "Proliferation"},
        {"RitualRiteOtherMapsFreeRerolls",                  "RitualRiteOtherMapsFreeRerolls",                  "Proliferation"},
        {"RitualRiteOtherMapsAdditionalRerolls",            "RitualRiteOtherMapsAdditionalRerolls",            "Proliferation"},
        {"RitualRiteOtherMapsRerollCost",                   "RitualRiteOtherMapsRerollCost",                   "Proliferation"},

        // Bounty, this map's Ritual contains a unique item (11)
        {"RitualRiteContainsVeryRareUnique",                "RitualRiteContainsVeryRareUnique",                "Unique"},
        {"RitualRiteContainsMageblood",                     "RitualRiteContainsMageblood",                     "Unique"},
        {"RitualRiteContainsHeadhunter",                    "RitualRiteContainsHeadhunter",                    "Unique"},
        {"RitualRiteContainsKalandrasTouch",                "RitualRiteContainsKalandrasTouch",                "Unique"},
        {"RitualRiteContainsQueenOfTheForest",              "RitualRiteContainsQueenOfTheForest",              "Unique"},
        {"RitualRiteContainsAlphasHowl",                    "RitualRiteContainsAlphasHowl",                    "Unique"},
        {"RitualRiteContainsDefianceOfDestiny",             "RitualRiteContainsDefianceOfDestiny",             "Unique"},
        {"RitualRiteContainsYokeOfSuffering",               "RitualRiteContainsYokeOfSuffering",               "Unique"},
        {"RitualRiteContainsAstramentis",                   "RitualRiteContainsAstramentis",                   "Unique"},
        {"RitualRiteContainsDreamFragments",                "RitualRiteContainsDreamFragments",                "Unique"},
        {"RitualRiteContainsOriginalSin",                   "RitualRiteContainsOriginalSin",                   "Unique"},

        // Bounty: an Omen (15)
        {"RitualRiteContainsOmenDextralExaltation",         "RitualRiteContainsOmenDextralExaltation",         "Omen"},
        {"RitualRiteContainsOmenSinistralExaltation",       "RitualRiteContainsOmenSinistralExaltation",       "Omen"},
        {"RitualRiteContainsOmenDextralAnnulment",          "RitualRiteContainsOmenDextralAnnulment",          "Omen"},
        {"RitualRiteContainsOmenSinistralAnnulment",        "RitualRiteContainsOmenSinistralAnnulment",        "Omen"},
        {"RitualRiteContainsOmenDextralErasure",            "RitualRiteContainsOmenDextralErasure",            "Omen"},
        {"RitualRiteContainsOmenSinistralErasure",          "RitualRiteContainsOmenSinistralErasure",          "Omen"},
        {"RitualRiteContainsOmenDextralCrystallisation",    "RitualRiteContainsOmenDextralCrystallisation",    "Omen"},
        {"RitualRiteContainsOmenSinistralCrystallisation",  "RitualRiteContainsOmenSinistralCrystallisation",  "Omen"},
        {"RitualRiteContainsOmenGreaterAnnulment",          "RitualRiteContainsOmenGreaterAnnulment",          "Omen"},
        {"RitualRiteContainsOmenAmelioration",              "RitualRiteContainsOmenAmelioration",              "Omen"},
        {"RitualRiteContainsOmenWhittling",                 "RitualRiteContainsOmenWhittling",                 "Omen"},
        {"RitualRiteContainsOmenCorruption",                "RitualRiteContainsOmenCorruption",                "Omen"},
        {"RitualRiteContainsOmenBlessed",                   "RitualRiteContainsOmenBlessed",                   "Omen"},
        {"RitualRiteContainsOmenChance",                    "RitualRiteContainsOmenChance",                    "Omen"},
        {"RitualRiteContainsOmenSanctification",            "RitualRiteContainsOmenSanctification",            "Omen"},

        // Bounty: currency orbs (13)
        {"RitualRiteContainsDivineOrbs",                    "RitualRiteContainsDivineOrbs",                    "Currency"},
        {"RitualRiteContainsDivineOrbs2",                   "RitualRiteContainsDivineOrbs2",                   "Currency"},
        {"RitualRiteContainsDivineOrbs5",                   "RitualRiteContainsDivineOrbs5",                   "Currency"},
        {"RitualRiteContainsChaosOrbs2",                    "RitualRiteContainsChaosOrbs2",                    "Currency"},
        {"RitualRiteContainsChaosOrbs4",                    "RitualRiteContainsChaosOrbs4",                    "Currency"},
        {"RitualRiteContainsChaosOrbs8",                    "RitualRiteContainsChaosOrbs8",                    "Currency"},
        {"RitualRiteContainsExaltedOrbs2",                  "RitualRiteContainsExaltedOrbs2",                  "Currency"},
        {"RitualRiteContainsExaltedOrbs4",                  "RitualRiteContainsExaltedOrbs4",                  "Currency"},
        {"RitualRiteContainsExaltedOrbs8",                  "RitualRiteContainsExaltedOrbs8",                  "Currency"},
        {"RitualRiteContainsOrbsOfAnnulment",               "RitualRiteContainsOrbsOfAnnulment",               "Currency"},
        {"RitualRiteContainsOrbsOfAnnulment2",              "RitualRiteContainsOrbsOfAnnulment2",              "Currency"},
        {"RitualRiteContainsOrbsOfChance",                  "RitualRiteContainsOrbsOfChance",                  "Currency"},
        {"RitualRiteContainsOrbsOfChance2",                 "RitualRiteContainsOrbsOfChance2",                 "Currency"},

        // Bounty: Greater and Perfect crafting orbs (22)
        {"RitualRiteContainsGreaterAugmentation2",          "RitualRiteContainsGreaterAugmentation2",          "Crafting"},
        {"RitualRiteContainsGreaterAugmentation4",          "RitualRiteContainsGreaterAugmentation4",          "Crafting"},
        {"RitualRiteContainsGreaterAugmentation8",          "RitualRiteContainsGreaterAugmentation8",          "Crafting"},
        {"RitualRiteContainsGreaterTransmutation2",         "RitualRiteContainsGreaterTransmutation2",         "Crafting"},
        {"RitualRiteContainsGreaterTransmutation4",         "RitualRiteContainsGreaterTransmutation4",         "Crafting"},
        {"RitualRiteContainsGreaterTransmutation8",         "RitualRiteContainsGreaterTransmutation8",         "Crafting"},
        {"RitualRiteContainsGreaterChaos",                  "RitualRiteContainsGreaterChaos",                  "Crafting"},
        {"RitualRiteContainsGreaterChaos2",                 "RitualRiteContainsGreaterChaos2",                 "Crafting"},
        {"RitualRiteContainsGreaterChaos5",                 "RitualRiteContainsGreaterChaos5",                 "Crafting"},
        {"RitualRiteContainsGreaterRegal",                  "RitualRiteContainsGreaterRegal",                  "Crafting"},
        {"RitualRiteContainsGreaterRegal2",                 "RitualRiteContainsGreaterRegal2",                 "Crafting"},
        {"RitualRiteContainsGreaterRegal5",                 "RitualRiteContainsGreaterRegal5",                 "Crafting"},
        {"RitualRiteContainsGreaterExalt",                  "RitualRiteContainsGreaterExalt",                  "Crafting"},
        {"RitualRiteContainsGreaterExalt2",                 "RitualRiteContainsGreaterExalt2",                 "Crafting"},
        {"RitualRiteContainsGreaterExalt5",                 "RitualRiteContainsGreaterExalt5",                 "Crafting"},
        {"RitualRiteContainsPerfectAugmentation",           "RitualRiteContainsPerfectAugmentation",           "Crafting"},
        {"RitualRiteContainsPerfectAugmentation2",          "RitualRiteContainsPerfectAugmentation2",          "Crafting"},
        {"RitualRiteContainsPerfectTransmutation",          "RitualRiteContainsPerfectTransmutation",          "Crafting"},
        {"RitualRiteContainsPerfectTransmutation2",         "RitualRiteContainsPerfectTransmutation2",         "Crafting"},
        {"RitualRiteContainsPerfectChaos",                  "RitualRiteContainsPerfectChaos",                  "Crafting"},
        {"RitualRiteContainsPerfectRegal",                  "RitualRiteContainsPerfectRegal",                  "Crafting"},
        {"RitualRiteContainsPerfectExalt",                  "RitualRiteContainsPerfectExalt",                  "Crafting"},
        };
        ApplyChaosExaltLabelKostyl(v);
        return v;
    }();
    return k;
}

// The text key of a reward's label, "" for a Mod the catalog does not know (then draw RewardFallbackLabel).
inline const std::unordered_map<std::string, const char*>& RewardLabelIds() {
    static const std::unordered_map<std::string, const char*> kMap = [] {
        std::unordered_map<std::string, const char*> m;
        for (const auto& d : AllRewards()) m.emplace(d.id, d.labelId);
        return m;
    }();
    return kMap;
}
inline std::string RewardLabelKey(const std::string& modId) {
    const auto& m = RewardLabelIds();
    auto it = m.find(modId);
    return it != m.end() ? RewardKey(it->second) : std::string();
}
inline bool IsCatalogReward(const std::string& modId) { return RewardLabelIds().count(modId) != 0; }

// The id spelled out in English, for a Mod the catalog does not know (added by a patch). Never translated.
inline std::string RewardFallbackLabel(const std::string& modId) {
    std::string s = modId;
    for (const char* pfx : { "RitualRiteOtherMaps", "RitualRiteContains", "RitualRite" }) {
        size_t len = std::char_traits<char>::length(pfx);
        if (s.rfind(pfx, 0) == 0) { s = s.substr(len); break; }
    }
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (i > 0 && std::isupper((unsigned char)c) && !std::isupper((unsigned char)s[i - 1]))
            out.push_back(' ');
        out.push_back(c);
    }
    return out.empty() ? modId : out;
}

// The pool list is sorted by tier first, the highest on top.
enum class PriceTier { Normal = 0, VeryRareUnique = 1, TopUnique = 2 };

// The English name the host's price service looks up; "" = no single price (Proliferation, "Very Rare Unique").
struct RewardPriceInfo { const char* priceName; int qty; PriceTier tier; };

// Names as poe2scout spells them: the host finds a currency only by its exact name.
inline const std::unordered_map<std::string, RewardPriceInfo>& RewardPriceTable() {
    static const std::unordered_map<std::string, RewardPriceInfo> k = [] {
        std::unordered_map<std::string, RewardPriceInfo> m = {
        // Uniques
        {"RitualRiteContainsMageblood",        {"Mageblood",            1, PriceTier::TopUnique}},
        {"RitualRiteContainsHeadhunter",       {"Headhunter",           1, PriceTier::TopUnique}},
        {"RitualRiteContainsVeryRareUnique",   {"",                     1, PriceTier::VeryRareUnique}},
        {"RitualRiteContainsKalandrasTouch",   {"Kalandra's Touch",     1, PriceTier::Normal}},
        {"RitualRiteContainsQueenOfTheForest", {"Queen of the Forest",  1, PriceTier::Normal}},
        {"RitualRiteContainsAlphasHowl",       {"Alpha's Howl",         1, PriceTier::Normal}},
        {"RitualRiteContainsDefianceOfDestiny",{"Defiance of Destiny",  1, PriceTier::Normal}},
        {"RitualRiteContainsYokeOfSuffering",  {"Yoke of Suffering",    1, PriceTier::Normal}},
        {"RitualRiteContainsAstramentis",      {"Astramentis",          1, PriceTier::Normal}},
        {"RitualRiteContainsDreamFragments",   {"Dream Fragments",      1, PriceTier::Normal}},
        {"RitualRiteContainsOriginalSin",      {"Original Sin",         1, PriceTier::Normal}},
        // Omens
        {"RitualRiteContainsOmenDextralExaltation",      {"Omen of Dextral Exaltation",       1, PriceTier::Normal}},
        {"RitualRiteContainsOmenSinistralExaltation",    {"Omen of Sinistral Exaltation",     1, PriceTier::Normal}},
        {"RitualRiteContainsOmenDextralAnnulment",       {"Omen of Dextral Annulment",        1, PriceTier::Normal}},
        {"RitualRiteContainsOmenSinistralAnnulment",     {"Omen of Sinistral Annulment",      1, PriceTier::Normal}},
        {"RitualRiteContainsOmenDextralErasure",         {"Omen of Dextral Erasure",          1, PriceTier::Normal}},
        {"RitualRiteContainsOmenSinistralErasure",       {"Omen of Sinistral Erasure",        1, PriceTier::Normal}},
        {"RitualRiteContainsOmenDextralCrystallisation", {"Omen of Dextral Crystallisation",  1, PriceTier::Normal}},
        {"RitualRiteContainsOmenSinistralCrystallisation",{"Omen of Sinistral Crystallisation",1, PriceTier::Normal}},
        {"RitualRiteContainsOmenGreaterAnnulment",       {"Omen of Greater Annulment",        1, PriceTier::Normal}},
        {"RitualRiteContainsOmenAmelioration",           {"Omen of Amelioration",             1, PriceTier::Normal}},
        {"RitualRiteContainsOmenWhittling",              {"Omen of Whittling",                1, PriceTier::Normal}},
        {"RitualRiteContainsOmenCorruption",             {"Omen of Corruption",               1, PriceTier::Normal}},
        {"RitualRiteContainsOmenBlessed",                {"Omen of the Blessed",              1, PriceTier::Normal}},
        {"RitualRiteContainsOmenChance",                 {"Omen of Chance",   1, PriceTier::Normal}},
        {"RitualRiteContainsOmenSanctification",         {"Omen of Sanctification",           1, PriceTier::Normal}},
        // Currency
        {"RitualRiteContainsDivineOrbs",       {"Divine Orb",       1, PriceTier::Normal}},
        {"RitualRiteContainsDivineOrbs2",      {"Divine Orb",       2, PriceTier::Normal}},
        {"RitualRiteContainsDivineOrbs5",      {"Divine Orb",       5, PriceTier::Normal}},
        {"RitualRiteContainsChaosOrbs2",       {"Chaos Orb",        2, PriceTier::Normal}},
        {"RitualRiteContainsChaosOrbs4",       {"Chaos Orb",        4, PriceTier::Normal}},
        {"RitualRiteContainsChaosOrbs8",       {"Chaos Orb",        8, PriceTier::Normal}},
        {"RitualRiteContainsExaltedOrbs2",     {"Exalted Orb",      2, PriceTier::Normal}},
        {"RitualRiteContainsExaltedOrbs4",     {"Exalted Orb",      4, PriceTier::Normal}},
        {"RitualRiteContainsExaltedOrbs8",     {"Exalted Orb",      8, PriceTier::Normal}},
        {"RitualRiteContainsOrbsOfAnnulment",  {"Orb of Annulment", 1, PriceTier::Normal}},
        {"RitualRiteContainsOrbsOfAnnulment2", {"Orb of Annulment", 2, PriceTier::Normal}},
        {"RitualRiteContainsOrbsOfChance",     {"Orb of Chance",    1, PriceTier::Normal}},
        {"RitualRiteContainsOrbsOfChance2",    {"Orb of Chance",    2, PriceTier::Normal}},
        // Greater and Perfect crafting orbs
        {"RitualRiteContainsGreaterAugmentation2",  {"Greater Orb of Augmentation",  2, PriceTier::Normal}},
        {"RitualRiteContainsGreaterAugmentation4",  {"Greater Orb of Augmentation",  4, PriceTier::Normal}},
        {"RitualRiteContainsGreaterAugmentation8",  {"Greater Orb of Augmentation",  8, PriceTier::Normal}},
        {"RitualRiteContainsGreaterTransmutation2", {"Greater Orb of Transmutation", 2, PriceTier::Normal}},
        {"RitualRiteContainsGreaterTransmutation4", {"Greater Orb of Transmutation", 4, PriceTier::Normal}},
        {"RitualRiteContainsGreaterTransmutation8", {"Greater Orb of Transmutation", 8, PriceTier::Normal}},
        {"RitualRiteContainsGreaterChaos",          {"Greater Chaos Orb",            1, PriceTier::Normal}},
        {"RitualRiteContainsGreaterChaos2",         {"Greater Chaos Orb",            2, PriceTier::Normal}},
        {"RitualRiteContainsGreaterChaos5",         {"Greater Chaos Orb",            5, PriceTier::Normal}},
        {"RitualRiteContainsGreaterRegal",          {"Greater Regal Orb",            1, PriceTier::Normal}},
        {"RitualRiteContainsGreaterRegal2",         {"Greater Regal Orb",            2, PriceTier::Normal}},
        {"RitualRiteContainsGreaterRegal5",         {"Greater Regal Orb",            5, PriceTier::Normal}},
        {"RitualRiteContainsGreaterExalt",          {"Greater Exalted Orb",          1, PriceTier::Normal}},
        {"RitualRiteContainsGreaterExalt2",         {"Greater Exalted Orb",          2, PriceTier::Normal}},
        {"RitualRiteContainsGreaterExalt5",         {"Greater Exalted Orb",          5, PriceTier::Normal}},
        {"RitualRiteContainsPerfectAugmentation",   {"Perfect Orb of Augmentation",  1, PriceTier::Normal}},
        {"RitualRiteContainsPerfectAugmentation2",  {"Perfect Orb of Augmentation",  2, PriceTier::Normal}},
        {"RitualRiteContainsPerfectTransmutation",  {"Perfect Orb of Transmutation", 1, PriceTier::Normal}},
        {"RitualRiteContainsPerfectTransmutation2", {"Perfect Orb of Transmutation", 2, PriceTier::Normal}},
        {"RitualRiteContainsPerfectChaos",          {"Perfect Chaos Orb",            1, PriceTier::Normal}},
        {"RitualRiteContainsPerfectRegal",          {"Perfect Regal Orb",            1, PriceTier::Normal}},
        {"RitualRiteContainsPerfectExalt",          {"Perfect Exalted Orb",          1, PriceTier::Normal}},
        };
        // The swap of kChaosExaltSwapPairs: an orb is priced as the item its label names.
        for (auto& p : kChaosExaltSwapPairs) {
            auto a = m.find(p[0]); auto b = m.find(p[1]);
            if (a != m.end() && b != m.end()) { const char* t = a->second.priceName; a->second.priceName = b->second.priceName; b->second.priceName = t; }
        }
        return m;
    }();
    return k;
}

inline RewardPriceInfo PriceInfoFor(const std::string& id) {
    const auto& m = RewardPriceTable();
    auto it = m.find(id);
    return (it != m.end()) ? it->second : RewardPriceInfo{ "", 1, PriceTier::Normal };
}

// "Very Rare Unique" gives a random unique, so it has no price. It gets a fixed POTENTIAL value instead of 0, or Find best
// path would ignore it; every place that shows the value marks it as an estimate.
inline constexpr double kVeryRareUniquePotentialDivine = 20.0;
inline bool IsPotentialValueReward(const std::string& id) {
    return id == "RitualRiteContainsVeryRareUnique";
}
// The placeholder in chaos; 0 for any other reward, and while the divine rate is not loaded.
inline double PotentialChaos(const std::string& id, double divineInChaos) {
    return (IsPotentialValueReward(id) && divineInChaos > 0.0)
         ? kVeryRareUniquePotentialDivine * divineInChaos : 0.0;
}

// RewardDef::group, "" for a Mod the catalog does not know.
inline const char* RewardGroup(const std::string& id) {
    static const std::unordered_map<std::string, const char*> g = [] {
        std::unordered_map<std::string, const char*> m;
        for (const auto& d : AllRewards()) m.emplace(d.id, d.group);
        return m;
    }();
    auto it = g.find(id);
    return (it != g.end()) ? it->second : "";
}

} // namespace FR
