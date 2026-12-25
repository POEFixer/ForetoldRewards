// FR_PoolView.h: the line's eligible pool (BuildPool) joined with prices and sorted for the Prices tab: by tier, then by
// chaos value (quantity included), rewards without a value last. Prices come through a callback, so test/test_view.cpp
// runs without the host.
#pragma once

#include "FR_Calc.h"
#include "FR_RewardText.h"
#include <functional>
#include <algorithm>
#include <string>
#include <vector>

namespace FR {

struct PoolRow {
    std::string id;
    std::string labelKey;        // RewardLabelKey: "" when the catalog lacks the id
    std::string fallbackLabel;   // shown when labelKey is ""
    std::string group;
    double      chaos = 0.0;   // unit price * qty; 0 when there is no price
    int         qty = 1;
    bool        priced = false;
    bool        potential = false;  // chaos is the placeholder of PotentialChaos, not a price
    PriceTier   tier = PriceTier::Normal;
    double      probability = 0.0;
};

// priceLookup: an English price name -> chaos per unit, 0 when it has no price.
inline std::vector<PoolRow> BuildPoolView(
        const std::vector<PoolEntry>& pool,
        const std::function<double(const std::string&)>& priceLookup,
        double divineInChaos = 0.0) {
    std::vector<PoolRow> rows;
    rows.reserve(pool.size());
    for (const auto& e : pool) {
        RewardPriceInfo pi = PriceInfoFor(e.id);
        PoolRow r;
        r.id = e.id;
        r.labelKey = RewardLabelKey(e.id);
        if (r.labelKey.empty()) r.fallbackLabel = RewardFallbackLabel(e.id);
        r.group = RewardGroup(e.id);
        r.qty = pi.qty;
        r.tier = pi.tier;
        r.probability = e.probability;
        double unit = (pi.priceName && pi.priceName[0]) ? priceLookup(pi.priceName) : 0.0;
        r.chaos = unit * pi.qty;
        r.priced = (r.chaos > 0.0);
        if (!r.priced) {
            double pot = PotentialChaos(e.id, divineInChaos);
            if (pot > 0.0) { r.chaos = pot; r.potential = true; }
        }
        rows.push_back(std::move(r));
    }
    std::sort(rows.begin(), rows.end(), [](const PoolRow& a, const PoolRow& b) {
        if (a.tier != b.tier) return static_cast<int>(a.tier) > static_cast<int>(b.tier);
        bool av = a.priced || a.potential, bv = b.priced || b.potential;
        if (av != bv) return av;                           // a value (real or potential) before none
        if (a.chaos != b.chaos) return a.chaos > b.chaos;
        return a.id < b.id;                                // the same order in every language
    });
    return rows;
}

} // namespace FR
