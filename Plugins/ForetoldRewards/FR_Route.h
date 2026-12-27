// FR_Route.h: the route rule of the Rite of the Nameless and the route planner. Pure: no PluginSDK.h, no game reads;
// test/test_route.cpp runs it on synthetic graphs and on a live PoE2 1.0 atlas.
//
// The game's rule (read in the 1.0 client's code; on 1.0.0.4.3 the maps the game offered after every live pick were
// exactly the maps this rule gives):
//   * a route is START + (cap - 1) maps, each map one of the last pick's 5 adjacency slots;
//   * START: a map the game offers before the first pick (selVecA, state 1);
//   * every later map: loaded (in the atlas node list), REGULAR (EndgameMaps type 0: no unique map, tower, citadel,
//     hideout, Conquerors site, Recruitment Outpost...), not completed (state 0 or 1), not already picked;
//   * the game offers a map only when a complete route still runs on from it, so only complete routes are routes;
//   * a3 = maps picked before the revealed map, a4 = its index in the last pick's slots sorted by (x, then y) without
//     empty slots and without picked maps: refused neighbours keep their index.
// The game never reads the Rite marker or the biome; the biome and name exclusions are the player's.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace FR {

struct Grid {
    int x = 0, y = 0;
    bool operator==(const Grid& o) const { return x == o.x && y == o.y; }
};
inline uint64_t GridKey(int x, int y) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y);
}
inline uint64_t GridKey(const Grid& g) { return GridKey(g.x, g.y); }
inline Grid GridFromKey(uint64_t k) {
    return Grid{ static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>(k >> 32))),
                 static_cast<int>(static_cast<int32_t>(static_cast<uint32_t>(k & 0xFFFFFFFFu))) };
}

struct ConnEntry { Grid key; std::vector<Grid> neighbors; };

constexpr int A4_MAX     = 4;    // 5 adjacency slots: a4 is 0..4
constexpr int A3_HARDMAX = 16;

// The anchor's neighbours minus `excluded` (the picked maps), sorted by (x, then y), signed.
inline std::vector<Grid> SortedNeighbors(const ConnEntry& anchor, const std::vector<Grid>& excluded) {
    std::vector<Grid> v;
    for (const Grid& g : anchor.neighbors) {
        bool drop = false;
        for (const Grid& ex : excluded) if (ex == g) { drop = true; break; }
        if (!drop) v.push_back(g);
    }
    std::sort(v.begin(), v.end(), [](const Grid& a, const Grid& b) {
        if (a.x != b.x) return a.x < b.x;
        return a.y < b.y;
    });
    return v;
}

constexpr int kMapTypeRegular = 0;    // EndgameMaps map type of an ordinary map
constexpr int kMapTypeUnknown = -1;   // no trusted reading: the name list decides
constexpr int kMapTypeNoRow   = -2;   // the node has no EndgameMaps row: never on a route
// A node's map state, low two bits: 0 = closed, 1 = open, 2 = failed (entered, not completed), 3 = completed. This
// bit is set in both states a step may not take: failed and completed.
constexpr int kMapStateCompleted = 2;

// May the game put this loaded map on a route after the START? `specialName` is asked only while the type is unknown
// (FR_SpecialMaps.h, the generated name list).
inline bool GameAllowsStep(int mapType, int mapState, const std::function<bool()>& specialName) {
    if ((mapState & kMapStateCompleted) != 0) return false;
    if (mapType == kMapTypeUnknown) return !(specialName && specialName());
    return mapType == kMapTypeRegular;
}

// One map of a route: a3 = maps picked before it (0 for the START), a4 = its rank among the previous map's neighbours
// (-1 for the START, or when the previous map's slots are not loaded).
struct RouteStep { uint64_t grid = 0; int a3 = 0; int a4 = -1; };
using Route = std::vector<RouteStep>;

struct PlanRequest {
    const std::map<uint64_t, ConnEntry>* conn = nullptr;   // the loaded adjacency, keyed by GridKey
    std::function<bool(uint64_t)> stepOk;                  // every map after the START (game rule + user exclusions)
    std::function<bool(uint64_t)> loaded;                  // optional: is the map in the atlas node list? A slot that is
                                                           // not marks the loaded edge (see PlanStats::cutAtEdge)
    int pathCap = 0;                                       // maps on a complete route (5 + the stat)
    std::vector<uint64_t> prefix;                          // maps the player already picked (selVecB, pick order)
    std::vector<uint64_t> next;                            // with no prefix: STARTs; with one: the next pick's candidates
    int exploreCap = 200000;                               // the most DFS calls
    std::function<bool()> keepGoing;                       // optional, asked between candidates: a time budget, a cancelled job
};

struct PlanStats {
    int  explored = 0;    // DFS calls
    int  routes = 0;      // complete routes handed to the callback
    // Branches that stopped at the edge of the loaded atlas: at a slot whose map is not loaded, or at a loaded map
    // without an adjacency entry. The edge of the explored atlas counts too and looks the same: zoomed out fully, 31 maps
    // of the live 1.0.0.4.3 atlas have an entry but are not in the node list.
    int  cutAtEdge = 0;
    std::vector<uint64_t> cutNext;   // the candidates among them (one branch each): CanPlanFrom said no
    bool stopped = false; // the callback, the explore cap or the budget stopped it
};

// The rank of `g` among the anchor's neighbours without `picked`, or -1.
inline int RankAmong(const ConnEntry& anchor, const std::vector<Grid>& picked, const Grid& g) {
    const std::vector<Grid> sorted = SortedNeighbors(anchor, picked);
    for (int r = 0; r < static_cast<int>(sorted.size()); ++r) if (sorted[r] == g) return r;
    return -1;
}

// Whether the loaded adjacency holds what a plan needs to go on with candidate `n` after `prefix`:
// the last pick's slots, which give `n` its rank, and its own, unless the route ends on it.
inline bool CanPlanFrom(const std::map<uint64_t, ConnEntry>& conn, const std::vector<uint64_t>& prefix,
                        int pathCap, uint64_t n) {
    if (!prefix.empty() && conn.count(prefix.back()) == 0) return false;
    return conn.count(n) != 0 || pathCap - static_cast<int>(prefix.size()) <= 1;
}

// Every complete route: the prefix, then one candidate of `next`, then the DFS. onRoute(const Route&)
// returns false to stop. A prefix of pathCap maps or more has nothing left to plan.
template <class OnRoute>
PlanStats PlanRoutes(const PlanRequest& rq, OnRoute&& onRoute) {
    PlanStats st;
    if (!rq.conn || rq.pathCap < 1) return st;
    const auto& conn = *rq.conn;
    std::vector<Grid> path;
    Route steps;
    for (size_t i = 0; i < rq.prefix.size(); ++i) {
        const Grid g = GridFromKey(rq.prefix[i]);
        RouteStep s{ rq.prefix[i], static_cast<int>(i), -1 };
        if (i > 0) {
            auto it = conn.find(rq.prefix[i - 1]);
            if (it != conn.end()) s.a4 = RankAmong(it->second, path, g);
        }
        path.push_back(g);
        steps.push_back(s);
    }
    if (static_cast<int>(path.size()) >= rq.pathCap) return st;

    std::function<void()> dfs = [&]() {
        if (st.stopped) return;
        if (st.explored >= rq.exploreCap) { st.stopped = true; return; }
        ++st.explored;
        if (static_cast<int>(path.size()) >= rq.pathCap) {
            ++st.routes;
            if (!onRoute(static_cast<const Route&>(steps))) st.stopped = true;
            return;
        }
        auto cit = conn.find(GridKey(path.back()));
        if (cit == conn.end()) { ++st.cutAtEdge; return; }
        const std::vector<Grid> sorted = SortedNeighbors(cit->second, path);
        const int a3 = static_cast<int>(path.size());
        for (int r = 0; r < static_cast<int>(sorted.size()) && r <= A4_MAX; ++r) {
            const uint64_t ck = GridKey(sorted[r]);
            if (rq.loaded && !rq.loaded(ck)) { ++st.cutAtEdge; continue; }
            if (!rq.stepOk || !rq.stepOk(ck)) continue;
            path.push_back(sorted[r]);
            steps.push_back(RouteStep{ ck, a3, r });
            dfs();
            path.pop_back();
            steps.pop_back();
            if (st.stopped) return;
        }
    };

    for (uint64_t n : rq.next) {
        if (st.stopped) break;
        if (rq.keepGoing && !rq.keepGoing()) { st.stopped = true; break; }
        const Grid g = GridFromKey(n);
        int rank = -1;
        if (!path.empty()) {   // the next pick after the prefix: one of the last pick's slots, under the step rule
            if (!rq.stepOk || !rq.stepOk(n)) continue;
            const auto last = conn.find(GridKey(path.back()));
            if (last != conn.end()) {
                rank = RankAmong(last->second, path, g);
                if (rank < 0 || rank > A4_MAX) continue;
            }
        }
        if (!CanPlanFrom(conn, rq.prefix, rq.pathCap, n)) { ++st.cutAtEdge; st.cutNext.push_back(n); continue; }
        const int a3 = static_cast<int>(path.size());
        path.push_back(g);
        steps.push_back(RouteStep{ n, a3, rank });
        dfs();
        path.pop_back();
        steps.pop_back();
    }
    return st;
}

// Whether the player's biome exclusions let a plan begin with an offered map. A START must not be completed or in an
// excluded biome, but Breach Stronghold may START while excluded (user rule, 2026-06-16). After a pick the offered map is
// a step, and every excluded biome refuses it.
inline bool MayBegin(bool afterPick, int mapState, bool biomeExcluded, bool breachStronghold) {
    if (afterPick) return !biomeExcluded;
    return (mapState & kMapStateCompleted) == 0 && (!biomeExcluded || breachStronghold);
}

// What a live search has decided about the offered maps. It is asked on every tick and a judgement costs a pass over the
// loaded maps, so each map is judged once.
class StartLedger {
public:
    // Is there something to do for this offered map now? `ready`: CanPlanFrom, and its type is settled.
    bool Asks(uint64_t map, bool ready) const { return ready && !m_planned.count(map) && !m_refused.count(map); }
    void Plan(uint64_t map) { m_planned.insert(map); }
    void Refuse(uint64_t map) { m_refused.insert(map); }
    void ForgetRefused() { m_refused.clear(); }   // the user's exclusions changed
    void Clear() { m_planned.clear(); m_refused.clear(); }

private:
    std::unordered_set<uint64_t> m_planned, m_refused;
};

// The sideways offset in pixels of route k of n drawn at once, so that shared edges fan out: kRibbonStep between
// neighbours, never more than kRibbonSpread in all, so a line stays on the maps it connects.
constexpr float kRibbonStep   = 2.0f;
constexpr float kRibbonSpread = 24.0f;
inline float RibbonOffset(int k, int n) {
    if (n < 2) return 0.0f;
    const float gaps = static_cast<float>(n - 1);
    const float step = kRibbonStep * gaps > kRibbonSpread ? kRibbonSpread / gaps : kRibbonStep;
    return (static_cast<float>(k) - gaps * 0.5f) * step;
}

// The K most valuable items.
template <class T>
class BestK {
public:
    explicit BestK(size_t k) : m_k(k) {}
    // Would an item of this value be kept now? Ask before building one.
    bool Wants(long long value) const {
        if (m_k == 0) return false;
        return m_heap.size() < m_k || value > m_heap.front().value;
    }
    void Push(long long value, T item) {
        if (!Wants(value)) return;
        if (m_heap.size() == m_k) {
            std::pop_heap(m_heap.begin(), m_heap.end(), Worse);
            m_heap.pop_back();
        }
        m_heap.push_back(Entry{ value, m_seq++, std::move(item) });
        std::push_heap(m_heap.begin(), m_heap.end(), Worse);
    }
    // Best value first, equal values in arrival order. Empties the container.
    std::vector<std::pair<long long, T>> TakeSorted() {
        std::sort(m_heap.begin(), m_heap.end(), [](const Entry& a, const Entry& b) {
            if (a.value != b.value) return a.value > b.value;
            return a.seq < b.seq;
        });
        std::vector<std::pair<long long, T>> out;
        out.reserve(m_heap.size());
        for (auto& e : m_heap) out.emplace_back(e.value, std::move(e.item));
        m_heap.clear();
        return out;
    }

private:
    struct Entry { long long value; uint64_t seq; T item; };
    // Heap order: the top is the entry to drop first (the lowest value; among equals the latest).
    static bool Worse(const Entry& a, const Entry& b) {
        if (a.value != b.value) return a.value > b.value;
        return a.seq < b.seq;
    }
    size_t m_k;
    uint64_t m_seq = 0;
    std::vector<Entry> m_heap;
};

} // namespace FR
