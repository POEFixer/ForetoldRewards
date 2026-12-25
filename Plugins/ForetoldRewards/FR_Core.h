// FR_Core.h: the plugin's view of the open Rite atlas, read through the SDK (ctx->Atlas, ctx->Memory) on the drawing
// thread. Nothing about the atlas panel's memory is known here but the map type (FR_MapType.h).
//
// A map's reward is FR_Calc.h's function of (lineSeed, a3, a4), a3 and a4 as FR_Route.h defines them.
//
// Update() re-reads the adjacency table, the node list (BASIC: one bulk read) and the selection on every throttled tick.
// Kept for the line: the stat values (read once per opening of the atlas and before every plan), each map's type and
// biome (a biome is read only when a hovered map needs it).
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <vector>
#include <string>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <chrono>
#include <memory>

#include "plugin_sdk/PluginSDK.h"
#include "FR_Calc.h"
#include "FR_MapType.h"
#include "FR_Route.h"

namespace FR {

constexpr int       WEIGHT_CAP_KEY   = 26249;   // map_ritual_rite_additional_maps; moves with every patch (FR_Calc.h)

// Maps on a complete route: 5 + the summed additional-maps stat; 5 while the weights are not read.
inline int PathCapOf(const LineWeights* weights) {
    if (!weights) return 5;
    const auto extra = weights->find(WEIGHT_CAP_KEY);
    return std::clamp((extra == weights->end() ? 0 : extra->second) + 5, 1, A3_HARDMAX);
}

// The grid -> screen fit: screen_x = ax * grid_x + bx, screen_y = ay * grid_y + by; w, h = a map icon's size.
struct AtlasTransform {
    bool   valid = false;
    double ax = 0, bx = 0, ay = 0, by = 0;
    float  w = 0, h = 0;
};

// Least squares s = m*g + c. False when g does not vary. maxResidual = the worst |prediction - s|.
inline bool FitLinear(const std::vector<double>& g, const std::vector<double>& s,
                      double& m, double& c, double& maxResidual) {
    size_t n = g.size();
    if (n < 2 || s.size() != n) return false;
    double sg = 0, ss = 0, sgg = 0, sgs = 0;
    for (size_t i = 0; i < n; ++i) { sg += g[i]; ss += s[i]; sgg += g[i]*g[i]; sgs += g[i]*s[i]; }
    double denom = (double)n * sgg - sg * sg;
    if (denom > -1e-9 && denom < 1e-9) return false;
    m = ((double)n * sgs - sg * ss) / denom;
    c = (ss - m * sg) / (double)n;
    maxResidual = 0;
    for (size_t i = 0; i < n; ++i) {
        double r = std::fabs((m * g[i] + c) - s[i]);
        if (r > maxResidual) maxResidual = r;
    }
    return true;
}

struct NodeInfo {
    Grid      grid;
    uintptr_t uiPtr = 0;
};

// One loaded map's interface state. biome: -1 = not read; a host read that failed gives 0 for both numbers.
struct UiState { uintptr_t ui = 0; int biome = -1; int mapState = 0; };

inline double MsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(
        std::chrono::steady_clock::now() - t0).count();
}

// What one tick read. What is kept for the line lives in Core.
struct AtlasSnapshot {
    bool      valid = false;
    uint32_t  lineSeed = 0;
    int       pathCap = 6;
    std::vector<NodeInfo>               nodes;
    std::map<uint64_t, const NodeInfo*> byGrid;
    std::vector<Grid>                   selectedB;   // selVecB: the player's picks, in order
    std::unordered_set<uint64_t>        revealedA;   // selVecA: the maps the game offers now (STARTs, after a pick the next maps)
};

class Core {
public:
    void Bind(const PluginSDK::Context* ctx) { m_ctx = ctx; }
    bool Bound() const { return m_ctx != nullptr; }

    // For the Performance tab.
    double perfUpdateMs = 0, perfConnMs = 0, perfNodesMs = 0, perfSelMs = 0;
    int    perfNodeCount = 0, perfConnCount = 0, perfRevealedCount = 0;

    std::string NodeName(uintptr_t uiPtr) const {
        if (!uiPtr || !m_ctx) return {};
        return m_ctx->Atlas.GetNodeName(uiPtr);   // "" when unresolved; the worker calls this too
    }

    // Every loaded map's interface state, read now: one pass with a read per map, never part of
    // a tick. The biomes seen are kept.
    std::unordered_map<uint64_t, UiState> ReadUiStates() {
        std::unordered_map<uint64_t, UiState> out;
        if (!m_ctx) return out;
        for (const auto& n : m_ctx->Atlas.Nodes(PSDK_ATLAS_NODE_BASIC | PSDK_ATLAS_NODE_UISTATE)) {
            if (!n.uiAddress) continue;
            const uint64_t gk = GridKey(n.gridX, n.gridY);
            out[gk] = UiState{ n.uiAddress, n.biome, n.mapState };
            m_biomeCache[gk] = n.biome;
        }
        return out;
    }

    // A map's biome id, -1 while it is not known. It never changes for a map, so it is read once; an
    // unknown one costs a pass over the loaded maps, at most one per Update.
    int BiomeOf(uint64_t grid) {
        auto it = m_biomeCache.find(grid);
        if (it == m_biomeCache.end() && m_biomePassTick != m_tick) {
            m_biomePassTick = m_tick;
            ReadUiStates();
            it = m_biomeCache.find(grid);
        }
        return it != m_biomeCache.end() ? it->second : -1;
    }

    // The line's stat values (more maps, the second-reward chance, the unique rewards); null until a reading held any.
    // A new object whenever a value changed, so pointers compare.
    std::shared_ptr<const LineWeights> Weights() const { return m_weights; }

    // Reads the stat values now (one bulk read). They come from the player's Atlas and can change while the line keeps
    // its seed: never key anything on the seed alone. An empty reading (the server data is not resolved yet) keeps what
    // the line had.
    bool RefreshWeights() {
        if (!m_ctx) return false;
        LineWeights sum;
        for (const auto& w : m_ctx->Atlas.Weights()) sum[w.key] += w.value;
        if (sum.empty()) return false;
        if (!m_weights || *m_weights != sum) m_weights = std::make_shared<const LineWeights>(std::move(sum));
        m_snap.pathCap = PathCapOf(m_weights.get());
        return true;
    }

    // One tick. False, and an invalid snapshot, unless the Rite atlas is open.
    bool Update() {
        auto _u0 = std::chrono::steady_clock::now();
        ++m_tick;
        m_snap = AtlasSnapshot{};
        if (!m_ctx) { perfUpdateMs = FR::MsSince(_u0); return false; }

        // The line seed is non-zero only while the reward-selection atlas ("Select N maps") is open. Without it nothing
        // is read and nothing is cached: a half-loaded or ordinary atlas must not leave values behind for the line.
        m_snap.lineSeed = m_ctx->Atlas.GetLineSeed();
        if (m_snap.lineSeed == 0) { m_weightsRead = false; perfUpdateMs = FR::MsSince(_u0); return false; }

        // The adjacency table grows and shrinks with the loaded part of the atlas, so it is read on every tick.
        auto _c0 = std::chrono::steady_clock::now();
        BuildConnCache();
        perfConnMs = FR::MsSince(_c0);
        // What is kept per line (it fills up as the player pans).
        if (m_snap.lineSeed != 0 && (!m_haveCache || m_snap.lineSeed != m_cacheSeed)) {
            m_weights.reset();
            m_weightsRead = false;
            m_biomeCache.clear();
            m_typeCache.clear();
            m_typePending.clear();
            m_rowOffset = -1;                                  // calibrated again on every line
            m_nextCalibration = std::chrono::steady_clock::time_point{};
            m_cacheSeed = m_snap.lineSeed;
            m_haveCache = true;
        }
        // Once per opening; an empty reading is tried again on the next tick.
        if (!m_weightsRead) m_weightsRead = RefreshWeights();
        m_snap.pathCap = PathCapOf(m_weights.get());

        auto _n0 = std::chrono::steady_clock::now();
        std::vector<PluginSDK::AtlasNode> nodes = m_ctx->Atlas.Nodes(PSDK_ATLAS_NODE_BASIC);

        m_snap.nodes.reserve(nodes.size());
        for (const auto& n : nodes) {
            NodeInfo ni;
            ni.grid.x = n.gridX;
            ni.grid.y = n.gridY;
            ni.uiPtr  = n.uiAddress;
            m_snap.nodes.push_back(ni);
        }
        for (auto& n : m_snap.nodes) m_snap.byGrid[GridKey(n.grid)] = &n;
        perfNodesMs = FR::MsSince(_n0);

        auto _s0 = std::chrono::steady_clock::now();
        for (const auto& g : m_ctx->Atlas.Selection(0))
            m_snap.revealedA.insert(GridKey(g.x, g.y));

        for (const auto& g : m_ctx->Atlas.Selection(1))
            m_snap.selectedB.push_back(Grid{ g.x, g.y });

        perfSelMs = FR::MsSince(_s0);

        RefreshMapTypes(nodes);

        perfNodeCount     = (int)m_snap.nodes.size();
        perfConnCount     = (int)m_connCache.size();
        perfRevealedCount = (int)m_snap.revealedA.size();
        perfUpdateMs      = FR::MsSince(_u0);
        m_snap.valid = true;
        return true;
    }

    const AtlasSnapshot& Snap() const { return m_snap; }
    const std::map<uint64_t, ConnEntry>& Conn() const { return m_connCache; }

    // A loaded map's EndgameMaps type: kMapTypeRegular, another type, kMapTypeNoRow, or kMapTypeUnknown while the
    // reading is not trusted (the caller falls back to the name list). On the tick a map loads this is its first,
    // unconfirmed reading (MapTypeJustRead).
    int MapType(uint64_t grid) const {
        if (!m_typesTrusted) return kMapTypeUnknown;
        auto it = m_typeCache.find(grid);
        if (it != m_typeCache.end()) return static_cast<int>(it->second);
        auto pt = m_typePending.find(grid);
        return pt != m_typePending.end() ? static_cast<int>(pt->second.raw) : kMapTypeUnknown;
    }
    // Whether the map's type was read for the first time on this tick: the next one confirms or
    // corrects it, so a plan nobody waits for starts there a tick later. True for one tick only.
    bool MapTypeJustRead(uint64_t grid) const {
        auto pt = m_typePending.find(grid);
        return pt != m_typePending.end() && pt->second.tick == m_tick;
    }
    enum class MapTypeState { NotCalibrated, Trusted, Refused };
    MapTypeState TypeState() const { return m_typeState; }
    int TypeRowOffset() const { return m_rowOffset; }
    int TypedMapCount() const { return static_cast<int>(m_typeCache.size()); }

private:
    static std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return {};
        const int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0) return {};
        std::wstring w(static_cast<size_t>(n), L'\0');
        ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }

    // The loaded maps' types (FR_MapType.h). Calibrates the row offset on up to eight named maps (tried every 5 s while
    // it fails), keeps a map's value after two equal readings, and trusts the set only while MapTypesPlausible holds for
    // this tick's maps; a refused set is dropped and calibrated again.
    void RefreshMapTypes(const std::vector<PluginSDK::AtlasNode>& nodes) {
        const MemRead rd = [this](uintptr_t a, void* b, size_t n) { return m_ctx->Memory.Read(a, b, n); };
        const auto now = std::chrono::steady_clock::now();
        if (m_rowOffset < 0) {
            m_typesTrusted = false;
            if (now < m_nextCalibration) return;
            std::vector<std::pair<uintptr_t, std::wstring>> samples;
            const size_t step = (std::max)(static_cast<size_t>(1), nodes.size() / 8);
            for (size_t i = 0; i < nodes.size() && samples.size() < 8; i += step) {
                if (!nodes[i].uiAddress) continue;
                std::wstring w = Utf8ToWide(m_ctx->Atlas.GetNodeName(nodes[i].uiAddress));
                if (!w.empty()) samples.emplace_back(nodes[i].uiAddress, std::move(w));
            }
            if (samples.size() < 3) { m_typeState = MapTypeState::NotCalibrated; return; }   // too few named maps yet: next tick
            m_nextCalibration = now + std::chrono::seconds(5);
            m_rowOffset = CalibrateRowOffset(rd, samples);
            if (m_rowOffset < 0) { m_typeState = MapTypeState::NotCalibrated; return; }
            m_typeCache.clear();
            m_typePending.clear();
        }
        MapTypeCheck check;
        int withUi = 0;
        for (const auto& n : nodes) {
            if (!n.uiAddress) continue;
            ++withUi;
            const uint64_t gk = GridKey(n.gridX, n.gridY);
            long long raw = kMapTypeUnknown;
            auto it = m_typeCache.find(gk);
            if (it != m_typeCache.end()) {
                raw = it->second;
            } else {
                raw = ReadMapTypeRaw(rd, n.uiAddress, m_rowOffset);
                if (raw != kMapTypeUnknown) {
                    auto pt = m_typePending.find(gk);
                    if (pt == m_typePending.end()) m_typePending.emplace(gk, FirstReading{ raw, m_tick });
                    else if (pt->second.raw != raw) pt->second.raw = raw;
                    else { m_typeCache[gk] = raw; m_typePending.erase(pt); }
                }
            }
            NoteMapType(check, raw, m_snap.revealedA.count(gk) != 0);
        }
        m_typesTrusted = MapTypesPlausible(check);
        m_typeState = m_typesTrusted ? MapTypeState::Trusted : MapTypeState::Refused;
        if (!m_typesTrusted && withUi > 0) {   // a wrong offset or column, or nothing reads: start over in 5 s
            m_rowOffset = -1;
            m_typeCache.clear();
            m_typePending.clear();
            m_nextCalibration = now + std::chrono::seconds(5);
        }
    }

    void BuildConnCache() {
        m_connCache.clear();
        if (!m_ctx) return;
        for (const auto& c : m_ctx->Atlas.Connections()) {   // the host drops empty slots
            ConnEntry ce2;
            ce2.key.x = c.x;
            ce2.key.y = c.y;
            ce2.neighbors.reserve(c.neighbors.size());
            for (const auto& nb : c.neighbors) ce2.neighbors.push_back(Grid{ nb.first, nb.second });
            m_connCache[GridKey(ce2.key)] = std::move(ce2);
        }
    }

    const PluginSDK::Context* m_ctx = nullptr;
    uint64_t m_tick = 0;             // Update calls so far
    uint64_t m_biomePassTick = 0;    // the tick of BiomeOf's last pass
    AtlasSnapshot m_snap;
    std::map<uint64_t, ConnEntry> m_connCache;
    // By grid, filled by ReadUiStates.
    std::unordered_map<uint64_t, int> m_biomeCache;
    // By grid, confirmed by a second equal reading.
    std::unordered_map<uint64_t, long long> m_typeCache;
    struct FirstReading { long long raw; uint64_t tick; };   // tick: of the first reading
    std::unordered_map<uint64_t, FirstReading> m_typePending;   // not confirmed yet
    int  m_rowOffset = -1;                                    // of the EndgameMaps row pointer in a map's element; -1 = not calibrated
    bool m_typesTrusted = false;
    MapTypeState m_typeState = MapTypeState::NotCalibrated;
    std::chrono::steady_clock::time_point m_nextCalibration{};
    std::shared_ptr<const LineWeights> m_weights;             // of the line m_cacheSeed
    bool m_weightsRead = false;                               // since the Rite atlas opened
    uint32_t m_cacheSeed = 0;
    bool m_haveCache = false;
};

} // namespace FR
