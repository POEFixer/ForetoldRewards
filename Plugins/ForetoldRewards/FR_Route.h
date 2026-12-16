// FR_Route.h — the Rite of the Nameless route rule and the route planner (pure: no PluginSDK.h,
// no game reads; test/test_route.cpp runs it on synthetic graphs and on a live PoE2 1.0 atlas).
//
// The game's rule (PoE2 1.0, read in the client's code; checked live 2026-12-16 on 1.0.0.4.3 pick
// by pick: the maps the game offered after every pick were exactly the maps this rule gives):
//   * a route is START + (cap - 1) maps, each map one of the last pick's 5 adjacency slots;
//   * START: a map the game offers (selVecA before the first pick, state 1);
//   * every later map: loaded (in the atlas node list), a REGULAR map (its EndgameMaps row's map
//     type is 0: no unique map, tower, citadel, hideout, Conquerors site, Recruitment Outpost...),
//     not completed (state 0 or 1), not already picked;
//   * the game offers a map only when a complete route still runs on from it (its look-ahead), so
//     only complete routes are routes;
//   * a3 = maps picked before the revealed map, a4 = its index in the last pick's slots sorted by
//     (x, then y) without empty slots and without picked maps: refused neighbours keep their index.
// The game never reads the Rite marker or the biome; biome and name exclusions are the user's.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace FR {

struct Grid {
    int x = 0, y = 0;
    bool operator==(const Grid& o) const { return x == o.x && y == o.y; }
    bool nonzero() const { return x != 0 || y != 0; }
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

// ---- one map's eligibility -------------------------------------------------------------------
constexpr int kMapTypeRegular = 0;    // EndgameMaps map type of an ordinary map
constexpr int kMapTypeUnknown = -1;   // not read (no trusted reader): the special-name fallback decides
constexpr int kMapTypeNoRow   = -2;   // the node has no EndgameMaps row: never on a route

// May the game put this loaded map on a route after the START? `specialName` is consulted only
// when the type is unknown (the generated name list of FR_SpecialMaps.h stands in for the type).
inline bool GameAllowsStep(int mapType, int mapState, const std::function<bool()>& specialName) {
    if ((mapState & 2) != 0) return false;                  // completed (state 2 or 3)
    if (mapType == kMapTypeUnknown) return !(specialName && specialName());
    return mapType == kMapTypeRegular;
}

// ---- the planner ------------------------------------------------------------------------------
// One map of a route: a3 = maps picked before it (0 for the START), a4 = its rank among the
// previous map's neighbours (-1 for the START, or when the previous map's slots are not loaded).
struct RouteStep { uint64_t grid = 0; int a3 = 0; int a4 = -1; };
using Route = std::vector<RouteStep>;

struct PlanRequest {
    const std::map<uint64_t, ConnEntry>* conn = nullptr;   // the loaded adjacency, keyed by GridKey
    std::function<bool(uint64_t)> stepOk;                  // every map after the START (game rule + user exclusions)
    int pathCap = 0;                                       // maps on a complete route (5 + the stat)
    std::vector<uint64_t> prefix;                          // maps the player already picked (selVecB, pick order)
    std::vector<uint64_t> next;                            // with no prefix: STARTs; with one: the next pick's candidates
    int exploreCap = 200000;                               // DFS calls, a backstop
    std::function<bool()> keepGoing;                       // optional time budget, asked between candidates
};

struct PlanStats {
    int  explored = 0;    // DFS calls
    int  routes = 0;      // complete routes handed to the callback
    int  cutAtEdge = 0;   // branches that reached a loaded map with no adjacency entry (the loaded edge)
    bool stopped = false; // the callback, the explore cap or the budget stopped it
};

// The rank of `g` among the anchor's neighbours without `picked`, or -1.
inline int RankAmong(const ConnEntry& anchor, const std::vector<Grid>& picked, const Grid& g) {
    const std::vector<Grid> sorted = SortedNeighbors(anchor, picked);
    for (int r = 0; r < static_cast<int>(sorted.size()); ++r) if (sorted[r] == g) return r;
    return -1;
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
        if (path.empty()) {                                   // a START
            path.push_back(g);
            steps.push_back(RouteStep{ n, 0, -1 });
            dfs();
            path.pop_back();
            steps.pop_back();
            continue;
        }
        // The next pick after the prefix: one of the last pick's slots, under the step rule.
        auto it = conn.find(GridKey(path.back()));
        if (it == conn.end()) { ++st.cutAtEdge; break; }
        const int r = RankAmong(it->second, path, g);
        if (r < 0 || r > A4_MAX) continue;
        if (!rq.stepOk || !rq.stepOk(n)) continue;
        const int a3 = static_cast<int>(path.size());
        path.push_back(g);
        steps.push_back(RouteStep{ n, a3, r });
        dfs();
        path.pop_back();
        steps.pop_back();
    }
    return st;
}

// ---- the K most valuable items, best first (ties keep their arrival order) -----------------------
template <class T>
class BestK {
public:
    explicit BestK(size_t k) : m_k(k) {}
    // Would an item of this value be kept now? (lets the caller skip building it)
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
    size_t Size() const { return m_heap.size(); }
    // Best value first; equal values in arrival order. Empties the container.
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
