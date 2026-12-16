// ForetoldRewards — POE2Fixer plugin (SDK v6).
// "Rite of the Nameless" (Head of the King) foretold atlas rewards.
//
// LOCK & ROUTE: hover an atlas map to highlight it + see the Ctrl+Alt hint; press
// Ctrl+Alt to LOCK it as the START (no click). A background worker calculates the per-line
// reward table (once/line) and enumerates all linear chains (START + up to 6 reward maps)
// from the locked start. The window lists them (flat, filterable); clicking a row draws
// that chain on the live atlas (numbered lines 1->7 + a reward label above each map).
// Ctrl+Alt again / Esc unlocks.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <cmath>
#include <cctype>
#include <chrono>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <fstream>
#include <filesystem>
#include <set>
#include <iterator>
#include <cstdarg>
#include <sal.h>

#include "plugin_sdk/PluginSDK.h"
#include "lang_en.generated.h"   // the embedded English: once per DLL, after PluginSDK.h
#include "plugin_sdk/PluginInfoWindow.h"
#include "imgui/imgui.h"

#include "FR_Core.h"
#include "FR_RewardText.h"
#include "FR_PoolView.h"
#include "FR_Search.h"
#include "FR_Biomes.h"
#include "FR_Route.h"
#include "FR_SpecialMaps.h"

using namespace PluginSDK;

// ---------------------------------------------------------------------------
// Minimal price-display helpers (previously from src/IPriceSource.h).
// Defined locally so the five deleted src/ headers aren't needed.
// ---------------------------------------------------------------------------
namespace PriceApi {
enum class DisplayCurrency : int { Divine = 0, Chaos = 2 };
inline std::string FormatPrice(float value, DisplayCurrency currency) {
    char buf[32];
    // The currency's one-letter abbreviation in the program language (the number format is code).
    const char* suffix = currency == DisplayCurrency::Divine ? PluginSDK::I18n::Tr("price_suffix_divine")
                                                             : PluginSDK::I18n::Tr("price_suffix_chaos");
    if      (value >= 10000.0f) { float k = value / 1000.0f; if (k >= 10.0f) snprintf(buf, sizeof(buf), "%.0fk %s", k, suffix); else snprintf(buf, sizeof(buf), "%.1fk %s", k, suffix); }
    else if (value >= 1000.0f)  snprintf(buf, sizeof(buf), "%.1fk %s", value / 1000.0f, suffix);
    else if (value >= 100.0f)   snprintf(buf, sizeof(buf), "%.0f %s",  value, suffix);
    else if (value >= 1.0f)     snprintf(buf, sizeof(buf), "%.1f %s",  value, suffix);
    else if (value >= 0.01f)    snprintf(buf, sizeof(buf), "%.2f %s",  value, suffix);
    else                        snprintf(buf, sizeof(buf), "%.3f %s",  value, suffix);
    return buf;
}
} // namespace PriceApi

namespace {
// Texts follow the program language (PluginI18n.h): Tr / TrF / TrId / Key and lang/<code>.json.
// A reward's label is the key "reward_<Mods Id>" built at run time (lang/dynamic_prefixes.txt);
// the worker thread stores reward ids, and the drawing thread turns them into text.
using PluginSDK::I18n::Key;
using PluginSDK::I18n::Tr;
using PluginSDK::I18n::TrF;
using PluginSDK::I18n::TrId;

// printf for a TrF argument: Num("%.1f", value). The format is code, never a translation.
std::string Num(_In_z_ _Printf_format_string_ const char* format, ...) {
    char buf[128];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    return buf;
}
void Show(const std::string& text) { ImGui::TextUnformatted(text.c_str()); }
// A dimmed note wrapped at the tab's edge (a translation may be much longer than the English).
void Note(const char* text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}
// A wrapped tooltip for the last item (a translation may be much longer than the English).
void Tip(const char* text) {
    if (!ImGui::IsItemHovered()) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
// A reward's label in the program language, or the id spelled out for a reward the catalog
// does not know (a future game-added one).
std::string RewardText(const std::string& modId) {
    const std::string key = FR::RewardLabelKey(modId);
    return key.empty() ? FR::RewardFallbackLabel(modId) : std::string(Tr(key.c_str()));
}
// A reward's English label from the embedded English (lang_en.generated.h): searches match it in
// every language. The id spelled out for a reward the catalog does not know.
std::string RewardEnglish(const std::string& modId) {
    return FR::RewardEnglishLabel(kPluginLangEn, modId);
}
// A catalog reward's English label, folded (the English never changes: built once); "" for a
// reward the catalog does not know.
const std::string& FoldedEnglishLabel(const std::string& modId) {
    static const std::unordered_map<std::string, std::string> kFolded = [] {
        std::unordered_map<std::string, std::string> m;
        for (const auto& d : FR::AllRewards()) m.emplace(d.id, FR::FoldCase(RewardEnglish(d.id)));
        return m;
    }();
    static const std::string kNone;
    const auto it = kFolded.find(modId);
    return it != kFolded.end() ? it->second : kNone;
}
// A reward group's section title (FR::RewardDef::group is an id, never shown as it is).
std::string GroupText(const std::string& group) {
    if (group == "Proliferation") return Tr("group_proliferation");
    if (group == "Unique")        return Tr("group_unique");
    if (group == "Omen")          return Tr("group_omen");
    if (group == "Currency")      return Tr("group_currency");
    if (group == "Crafting")      return Tr("group_crafting");
    return group;
}

FR::Grid FromKey(uint64_t k) {
    return FR::Grid{ (int)(int32_t)(uint32_t)(k >> 32), (int)(int32_t)(uint32_t)(k & 0xFFFFFFFF) };
}
constexpr int   PATH_HARD_CAP   = 200000;   // DFS exploration backstop
constexpr int   CHAIN_STORE_CAP = 60000;    // max chains kept for display
constexpr int   SEARCH_EXPLORE_CAP = 4000000; // search: DFS exploration backstop across all starts
constexpr int   SEARCH_RESULT_CAP  = 3000;    // search: max matching chains kept
constexpr int   SEARCH_BUDGET_MS   = 12000;   // search: wall-clock budget (ms)
constexpr size_t BEST_PATH_KEEP    = 100;     // "Find best path": the most valuable routes kept, best first
constexpr int   OB_EXPLORE_CAP     = 4000000; // obtainable list scan: DFS exploration backstop (>= search, for completeness)
constexpr int   OB_BUDGET_MS       = 12000;   // obtainable list scan: wall-clock budget (ms) — matches search
constexpr int   OB_SETTLE_MS       = 1000;    // wait for the loaded-start set to stop growing before a (re)scan
constexpr int   OB_MAXWAIT_MS      = 6000;    // ...but (re)scan anyway this long after new starts first appear
constexpr float HIT_RADIUS      = 22.0f;    // node hit radius (rects can be ~0-size)
constexpr int   SETTLE_MS       = 90;       // rebuild node rects only after the view settles
constexpr int   MAX_RECTS        = 400;     // cap on-screen hover/coord rects (debug widens to 100s -> FPS)
constexpr int   MAX_COORD_LABELS = 250;     // cap per-frame "all coords" labels in debug
constexpr int   PALETTE_N   = 24;     // distinct overlay colors; cycles past this
constexpr int   MAX_STACK   = 6;      // max stacked reward chips per shared map (+K more)
constexpr float RIBBON_STEP = 2.0f;   // px perpendicular offset per path so shared edges fan out
const ImU32 kPalette[PALETTE_N] = {
    IM_COL32(235, 70, 70,255), IM_COL32(250,150, 40,255), IM_COL32(240,225, 60,255),
    IM_COL32(140,225, 70,255), IM_COL32( 70,205,110,255), IM_COL32( 50,205,200,255),
    IM_COL32( 80,160,255,255), IM_COL32(150,130,255,255), IM_COL32(200,110,255,255),
    IM_COL32(255,100,200,255), IM_COL32(255,150,150,255), IM_COL32(180,185,195,255),
    IM_COL32(160, 30, 30,255), IM_COL32(190, 95, 20,255), IM_COL32(170,160, 30,255),
    IM_COL32( 90,160, 40,255), IM_COL32( 30,140, 80,255), IM_COL32( 25,140,140,255),
    IM_COL32( 40,100,190,255), IM_COL32(100, 80,200,255), IM_COL32(140, 60,180,255),
    IM_COL32(200, 50,140,255), IM_COL32(120,200,255,255), IM_COL32(120,120,120,255),
};
// Priority palette for SEARCH results: term[0] is the most important / most expensive item, so it
// gets the hottest colour; the list cools down the spectrum. Only the first kPriorityCount search
// terms get a highlight colour — used both to COLOUR the matched reward label in the chain list and
// to ORDER results (term[0] matches shown first). Rewards past 12 / non-matches use the default colour.
constexpr int kPriorityCount = 12;
const ImU32 kPriorityPalette[kPriorityCount] = {
    IM_COL32(255, 75, 75,255), IM_COL32(255,140, 55,255), IM_COL32(255,195, 60,255),
    IM_COL32(240,230, 90,255), IM_COL32(175,230, 80,255), IM_COL32( 95,220,110,255),
    IM_COL32( 60,215,190,255), IM_COL32( 75,200,235,255), IM_COL32( 95,165,245,255),
    IM_COL32(135,135,245,255), IM_COL32(185,120,245,255), IM_COL32(240,110,210,255),
};
const ImU32 kRewardDefaultCol = IM_COL32(150,200,255,255);
// node UI map-state value (Atlas service UISTATE detail; GameLibrary MapStateByte):
// low 2 bits = map state
//   0=unavailable, 1=available, 2=completed+available, 3=completed+unavailable.
constexpr int       MAPSTATE_COMPLETED = 0x2;   // bit1 => completed / "Map Attempted"
// The atlas biomes (EndgameMapBiomes rows, 16 on PoE2 1.0) and the exclusions file: FR_Biomes.h.
constexpr int       BIOME_COUNT        = FR::kBiomeCount;
// Breach Stronghold (BiomeKey(9)) is special in routing: a path may START on it (when revealed /
// purple) but may NOT pass THROUGH it as a reward node. Every other excluded biome blocks both.
// See ClassifyMapForRouting + IsEligible. (User-required rule, 2026-06-16.)
constexpr int       BIOME_BREACH_STRONGHOLD = FR::kBiomeBreachStronghold;

// A biome's name key, by biome id (drawn through Tr; config/excluded_biomes.txt keeps the ids).
// One key per EndgameMapBiomes row, in row order (test/test_biomes.cpp reads this table); 13..15
// are PoE2 1.0's castles (KaruiCastle, MarakethCastle, EzomyteCastle), named after their castle.
const char* BiomeKey(int id) {
    static constexpr const char* k[] = { Key("biome_water"), Key("biome_mountain"), Key("biome_grass"),
        Key("biome_forest"), Key("biome_swamp"), Key("biome_desert"), Key("biome_city_6"), Key("biome_city_7"),
        Key("biome_city_8"), Key("biome_breach_stronghold"), Key("biome_ocean"), Key("biome_island"),
        Key("biome_oriath"), Key("biome_karui_castle"), Key("biome_maraketh_castle"),
        Key("biome_ezomyte_castle") };
    static_assert(std::size(k) == BIOME_COUNT, "one name key per EndgameMapBiomes row");
    return (id >= 0 && id < BIOME_COUNT) ? k[id] : Key("biome_unknown");
}

// Default seed for config/excluded_maps.txt on first run (Citadels, Halls, unique maps, Towers).
const char* const kDefaultExclExact[] = {
    "The Copper Citadel", "The Iron Citadel", "The Stone Citadel",
    "The Patriarch Halls", "The Matriarch Halls",
    "Untainted Paradise", "Vaults of Kamasa", "Moment of Zen", "Crux of Nothingness",
    "The Ezomyte Megaliths", "The Viridian Wildwood", "Castaway", "The Fractured Lake",
    "Bluff", "Mesa", "Sinking Spire", "Lost Towers", "Alpine Ridge", "Precursor Tower",
};

// name excluded iff exact-match in `exact` OR contains any substring in `contains`.
bool NameExcludedIn(const std::string& n, const std::unordered_set<std::string>& exact,
                    const std::vector<std::string>& contains) {
    if (n.empty()) return false;
    if (exact.count(n)) return true;
    for (const auto& s : contains) if (!s.empty() && n.find(s) != std::string::npos) return true;
    return false;
}

// ---- lightweight profiler: one bucket per hot path; atomic (worker + render threads) ----
struct ProfStat {
    std::atomic<uint64_t> calls{ 0 }, totalNs{ 0 }, maxNs{ 0 }, lastNs{ 0 };
    void add(uint64_t ns) {
        calls.fetch_add(1, std::memory_order_relaxed);
        totalNs.fetch_add(ns, std::memory_order_relaxed);
        lastNs.store(ns, std::memory_order_relaxed);
        uint64_t cur = maxNs.load(std::memory_order_relaxed);
        while (ns > cur && !maxNs.compare_exchange_weak(cur, ns, std::memory_order_relaxed)) {}
    }
    void     reset()  { calls.store(0); totalNs.store(0); maxNs.store(0); lastNs.store(0); }
    uint64_t n()      const { return calls.load(std::memory_order_relaxed); }
    double   lastMs() const { return lastNs.load(std::memory_order_relaxed) / 1e6; }
    double   maxMs()  const { return maxNs.load(std::memory_order_relaxed) / 1e6; }
    double   avgMs()  const { uint64_t c = n(); return c ? (double)totalNs.load(std::memory_order_relaxed) / c / 1e6 : 0.0; }
    double   avgUs()  const { uint64_t c = n(); return c ? (double)totalNs.load(std::memory_order_relaxed) / c / 1e3 : 0.0; }
    double   maxUs()  const { return maxNs.load(std::memory_order_relaxed) / 1e3; }
};
struct ScopedT {
    ProfStat* s; std::chrono::steady_clock::time_point t0;
    explicit ScopedT(ProfStat& st) : s(&st), t0(std::chrono::steady_clock::now()) {}
    ~ScopedT() { s->add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                            std::chrono::steady_clock::now() - t0).count()); }
};
struct Prof {
    ProfStat drawUI, coreUpdate, rebuildRects, csr, drawRoute, drawAllCoords,
             windowFilter, handleHover, pollResult, buildChains;
    void resetAll() {
        drawUI.reset(); coreUpdate.reset(); rebuildRects.reset(); csr.reset(); drawRoute.reset();
        drawAllCoords.reset(); windowFilter.reset(); handleHover.reset(); pollResult.reset(); buildChains.reset();
    }
};
} // namespace

class ForetoldRewardsPlugin : public Plugin {
public:
    const char* GetName() const override { return "Foretold Rewards"; }

    void OnEnable(bool) override { SetImGui(); m_core.Bind(ctx()); LoadExclusions(); ctx()->Log.Info("[Foretold] enabled"); }
    void OnDisable() override { if (ctx()) ctx()->Overlay.SetWantsOverlayInput(false); StopWorker(); ctx()->Log.Info("[Foretold] disabled"); }
    ~ForetoldRewardsPlugin() { StopWorker(); }

    void DrawSettings() override {
        SetImGui();   // a separate menu window draws the settings in its own ImGui context
        if (ImGui::BeginTabBar("##fr_tabs")) {
            if (ImGui::BeginTabItem(TrId("tab_settings"))) {
                ImGui::Checkbox(TrId("settings_show_window"), &m_showWindow);
                Tip(Tr("settings_show_window_tip"));
                ImGui::Checkbox(TrId("settings_hover_mode"), &m_hoverMode);
                ImGui::Checkbox(TrId("settings_debug_overlay"), &m_debug);
                if (m_debug) ImGui::Checkbox(TrId("settings_debug_all_coords"), &m_debugAllCoords);
                Note(Tr("settings_lock_hint"));
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TrId("tab_prices"))) {
                DrawPricesTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TrId("tab_exclusions"))) {
                DrawExclusionsTab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TrId("tab_performance"))) {
                DrawPerfTab();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }

    void DrawUI() override {
        SetImGui();
        if (m_chainsRevision != PluginSDK::I18n::Revision()) {   // the program language changed: relabel
            for (auto& ch : m_chains) LabelChain(ch);
            m_chainsRevision = PluginSDK::I18n::Revision();
            m_shownDirty = true;
        }
        if (!m_core.Bound()) m_core.Bind(ctx());
        bool inGame = ctx()->Game.IsInGame();
        if (!inGame) { ctx()->Overlay.SetWantsOverlayInput(false); return; }

        m_csrThisFrame = 0;
        {
            ScopedT _t(m_prof.drawUI);
            RefreshTick();                 // throttled snapshot; Snap().valid == Rite reward-selection atlas open
            // GATE all interaction on the Rite atlas being open. Snap().valid is true only when a Rite
            // of the Nameless line is active (Core::Update bails on lineSeed==0). So in the hideout, on
            // a normal atlas, or before the line is applied: NO hover, NO "Loading..." over the cursor,
            // NO route — the plugin is fully idle. The hover/route block (incl. the "Loading..." indicator
            // inside HandleHover) only runs here.
            bool riteOpen = m_core.Snap().valid;
            // The window only appears on the Head of the King reward-selection atlas (the "purple glow"
            // Rite of the Nameless line; Snap().valid is true only when lineSeed != 0). Off that atlas it
            // is fully hidden — no "open the Atlas" placeholder, and we don't grab overlay input just to
            // show an empty status window.
            bool windowVisible = m_showWindow && riteOpen;
            // The window wants the overlay's input only in game (out of the game it takes
            // the mouse by itself; last frame's mode, as this runs before the window);
            // hover mode always needs it for the atlas.
            ctx()->Overlay.SetWantsOverlayInput(riteOpen && ((m_showWindow && !m_windowDetached) || m_hoverMode));

            if (riteOpen) {
                AutoUnlockOnLineChange();      // drop the lock if the atlas line changed
                { ScopedT _p(m_prof.pollResult); PollResult(); }                 // collect a finished worker result
                if (m_hoverMode) { ScopedT _h(m_prof.handleHover); HandleHover(); } // overlay hover + Ctrl+Alt/Esc edges
                if (m_lockState == LockState::Ready && m_selectedChains.size() == 1) { ScopedT _r(m_prof.drawRoute); DrawRoute(m_selectedChains[0]); }
                else if (m_lockState == LockState::Ready && m_selectedChains.size() >= 2) { ScopedT _r(m_prof.drawRoute); DrawAllVariants(m_selectedChains); }
                if (m_debug && m_debugAllCoords && m_rectsFresh) { ScopedT _a(m_prof.drawAllCoords); DrawAllCoords(); }
            } else if (m_lockState != LockState::Idle) {
                Unlock();                      // left the Rite atlas -> drop any stale lock / route / overlay
            }
            if (windowVisible) DrawWindow();   // only on the Head of the King (Rite) atlas
        }
        m_csrLastFrame = m_csrThisFrame;
    }

    bool WantsOverlay() const override { return m_hoverMode || m_debug || m_lockState != LockState::Idle; }

private:
    enum class LockState { Idle, Computing, Ready };
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };
    // rewardIds: the step's reward Mods ids (the worker's); reward: their labels in the program
    // language, " + "-joined, set on the drawing thread (LabelChain) and again when it changes.
    struct ChainNode { uint64_t grid = 0; std::string name; std::vector<std::string> rewardIds; std::string reward; double value = 0.0; bool potential = false; };
    using Chain = std::vector<ChainNode>;
    struct VarLbl { ImU32 col = 0; std::string reward; };   // one stacked reward chip
    struct WorkerInput {
        uint64_t startGrid = 0;
        uint32_t lineSeed = 0;
        int      pathCap = 6;
        std::map<uint64_t, FR::ConnEntry>       conn;
        std::unordered_map<uint64_t, uint32_t>  marker;
        std::unordered_map<uint64_t, uintptr_t> uiPtr;
        std::unordered_map<uint64_t, int>       mapType;      // FR::kMapType* per loaded map (Core::MapType)
        std::unordered_map<uint64_t, int>       mapState;     // UI map state per loaded map, read fresh at kick time
        std::unordered_set<uint64_t>            excluded;     // grids in a biome the user excluded (never a step)
        std::vector<uint64_t>                   prefix;       // maps already picked in the game (selVecB, pick order)
        std::unordered_set<std::string>         exclExact;    // excluded map names (exact)
        std::vector<std::string>                exclContains; // excluded name substrings
        bool                                    search = false;  // search mode: loop `starts`, keep chains matching `terms`
        bool                                    bestValue = false; // keep only the max total-value chain(s) (ties shown together)
        bool                                    obtainable = false; // collect the route-reachable reward set (background list scan)
        bool                                    append = false;   // true => merge results into existing chains (live scan of NEW starts)
        std::vector<std::string>                terms;           // folded reward search terms (any-match; FR::ParseSearchTerms)
        std::unordered_set<std::string>         matchIds;        // catalog rewards whose label (program language or English) holds a term: resolved on the drawing thread
        std::vector<uint64_t>                   starts;          // with no prefix: START grids (purple, not excluded); with one: the offered next picks
        std::unordered_set<uint64_t>            purple;          // selVecA (revealed Rite maps): the authoritative reward-map set for the DFS — record markers are unreliable when the atlas is opened in-map via the crown
    };

    void SetImGui() {
        if (ctx()->ImGuiContext)
            ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
    }

    ImVec2 CursorClient() {
        POINT pt{};
        if (!::GetCursorPos(&pt)) return ImVec2(-1, -1);
        HWND hwnd = ctx()->Game.GetGameWindow();
        if (hwnd) ::ScreenToClient(hwnd, &pt);
        return ImVec2(static_cast<float>(pt.x), static_cast<float>(pt.y));
    }

    void RefreshTick() {
        auto now = std::chrono::steady_clock::now();
        if (m_haveTime &&
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastSnap).count() < m_throttleMs)
            return;
        m_lastSnap = now; m_haveTime = true;
        { ScopedT _u(m_prof.coreUpdate);   m_core.Update(); }
        { ScopedT _r(m_prof.rebuildRects); RebuildRects(); }
        StartSearchAppend();   // live search: append paths from newly-loaded starts (cheap early-out inside; runs even with hover off / rects not fresh)
        // NOTE (2026-06-17): the "Atlas rewards - obtainable this line" table was removed at user request
        // (it could never reliably equal the live Search result on a viewport-dependent connTable). The
        // background obtainable scan is therefore no longer kicked here; only the on-demand "Find best
        // path" (and text Search) run now. StartObtainableScan/CollectRoutableRewardIds/RefreshAtlasView
        // are left in place but dormant (uncalled) for easy revival.
    }

    // Timed + counted wrapper around the host UI->screen bridge (the suspected hot path).
    bool CSR(uintptr_t uiPtr, float& x, float& y, float& w, float& h) {
        ScopedT _t(m_prof.csr);
        ++m_csrThisFrame;
        return ctx()->Ui.ComputeScreenRect(uiPtr, x, y, w, h);
    }

    bool RawRect(uint64_t grid, float& x, float& y, float& w, float& h) {
        const auto& snap = m_core.Snap();
        auto nit = snap.byGrid.find(grid);
        if (nit == snap.byGrid.end()) return false;
        return CSR(nit->second->uiPtr, x, y, w, h);
    }

    // Sample ~16 spread nodes via the host batch, fit screen = A*grid + b.
    // Sets m_xform.valid=false when the fit is poor (caller then batch-computes).
    void DeriveTransform(const FR::AtlasSnapshot& snap) {
        m_xform = FR::AtlasTransform{};
        int total = (int)snap.nodes.size();
        if (total < 2) return;
        int want = 16, step = (total > want) ? total / want : 1;
        std::vector<uintptr_t> addrs;
        std::vector<const FR::NodeInfo*> picked;
        for (int i = 0; i < total && (int)addrs.size() < want; i += step) {
            if (snap.nodes[i].uiPtr) { addrs.push_back(snap.nodes[i].uiPtr); picked.push_back(&snap.nodes[i]); }
        }
        if (addrs.size() < 2) return;
        std::vector<PluginSDK::UiService::ScreenRect> rects = ctx()->Ui.ComputeScreenRects(addrs);
        std::vector<double> gx, sx, gy, sy; float w = 0, h = 0;
        for (size_t i = 0; i < rects.size(); ++i) {
            if (!rects[i].ok) continue;
            gx.push_back(picked[i]->grid.x); sx.push_back(rects[i].x);
            gy.push_back(picked[i]->grid.y); sy.push_back(rects[i].y);
            if (rects[i].w > 0) { w = rects[i].w; h = rects[i].h; }
        }
        double rX = 0, rY = 0;
        bool okX = FR::FitLinear(gx, sx, m_xform.ax, m_xform.bx, rX);
        bool okY = FR::FitLinear(gy, sy, m_xform.ay, m_xform.by, rY);
        if (okX && okY && rX <= XFORM_MAX_RESIDUAL && rY <= XFORM_MAX_RESIDUAL && w > 0) {
            m_xform.w = w; m_xform.h = h; m_xform.valid = true;
        }
    }

    // Resolve on-screen PURPLE (reward) node screen-rects. ComputeScreenRect is a per-node
    // parent-chain walk (expensive) AND the atlas UI rebuilds every frame while moving, so we
    // sample ONLY the reference node each tick and do the full rebuild once the view settles.
    void RebuildRects() {
        const auto& snap = m_core.Snap();
        if ((!m_hoverMode && !m_debug) || !snap.valid || snap.nodes.empty()) { m_rectByGrid.clear(); m_rectsFresh = false; return; }
        if (m_debug != m_lastRebuildDebug || m_debugAllCoords != m_lastRebuildAllCoords) {  // mode change widens/narrows the set
            m_rectsFresh = false; m_lastRebuildDebug = m_debug; m_lastRebuildAllCoords = m_debugAllCoords;
        }
        // Movement reference. The old code used snap.nodes.front() blindly; after panning to a
        // new area that node is usually off-screen, so RawRect fails -> posChanged is stuck true
        // -> rects never rebuild -> hover dies for many maps until the program is restarted.
        // Fix: keep tracking the current reference while it stays computable; only when it can't
        // be computed do we re-pick the first computable node (bounded probe).
        float rx = 0, ry = 0, rw = 0, rh = 0; bool haveRef = false; uint64_t refGrid = 0;
        if (m_refGrid && RawRect(m_refGrid, rx, ry, rw, rh)) { refGrid = m_refGrid; haveRef = true; }
        else {
            int probe = 0;
            for (const auto& n : snap.nodes) {
                if (++probe > 128) break;                       // bound the probe cost
                if (RawRect(FR::GridKey(n.grid), rx, ry, rw, rh)) { refGrid = FR::GridKey(n.grid); haveRef = true; break; }
            }
        }
        auto now = std::chrono::steady_clock::now();
        if (!haveRef) { m_refGrid = 0; m_rectsFresh = false; return; }   // nothing computable yet -> retry next tick, don't jam
        bool posChanged = refGrid != m_refGrid ||
                          std::fabs(rx - m_lastRefPos.x) > 0.5f || std::fabs(ry - m_lastRefPos.y) > 0.5f;
        if (posChanged) {                       // moving / re-anchored / first build: cheap path, defer rebuild
            m_refGrid = refGrid;
            m_lastRefPos = ImVec2(rx, ry);
            m_lastMove = now;
            m_rectsFresh = false;
            return;
        }
        if (m_rectsFresh) return;                // settled and already built
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastMove).count() < SETTLE_MS) return;

        DeriveTransform(snap);
        m_rectByGrid.clear();
        int csrBefore = m_csrThisFrame;
        ImVec2 disp = ImGui::GetIO().DisplaySize;

        // Collect kept nodes once (normal=purple reward; debug=line maps; debug+all=every node).
        std::vector<const FR::NodeInfo*> kept;
        for (const auto& n : snap.nodes) {
            // Normal mode keeps every REVEALED (purple / selVecA) map — NOT gated on the per-map
            // record marker. The marker reads inconsistent values across atlas contexts
            // (0x30000691 vs 0x461 when the atlas is opened in-map via the crown) and flickers with
            // off-region duplicate entries, which dropped revealed maps from the hover set. selVecA
            // is read straight off the panel and is reliable, so all purple maps stay hoverable.
            bool keep = (m_debug && m_debugAllCoords) ? true
                      : m_debug ? n.isLineMap()
                      : (snap.revealedA.count(FR::GridKey(n.grid)) != 0);
            if (keep) kept.push_back(&n);
        }

        if (m_xform.valid) {
            for (const FR::NodeInfo* n : kept) {
                float x = (float)(m_xform.ax * n->grid.x + m_xform.bx);
                float y = (float)(m_xform.ay * n->grid.y + m_xform.by);
                if (x + m_xform.w < -120 || y + m_xform.h < -120 || x > disp.x + 120 || y > disp.y + 120) continue;
                m_rectByGrid[FR::GridKey(n->grid)] = Rect{ x, y, m_xform.w, m_xform.h };
                if ((int)m_rectByGrid.size() >= MAX_RECTS) break;
            }
        } else {
            // fallback: one batch call for all kept nodes (Task 2 batch ABI), then cull.
            std::vector<uintptr_t> addrs; addrs.reserve(kept.size());
            for (const FR::NodeInfo* n : kept) addrs.push_back(n->uiPtr);
            auto rects = ctx()->Ui.ComputeScreenRects(addrs);
            m_csrThisFrame += (int)addrs.size();   // count batch items as bridge work
            for (size_t i = 0; i < kept.size(); ++i) {
                if (!rects[i].ok) continue;
                float x = rects[i].x, y = rects[i].y, w = rects[i].w, h = rects[i].h;
                if (x + w < -120 || y + h < -120 || x > disp.x + 120 || y > disp.y + 120) continue;
                m_rectByGrid[FR::GridKey(kept[i]->grid)] = Rect{ x, y, w, h };
                if ((int)m_rectByGrid.size() >= MAX_RECTS) break;
            }
        }
        m_csrInLastRebuild = m_csrThisFrame - csrBefore;
        ++m_rebuildCount;
        m_rectsFresh = true;
    }

    uint64_t HoveredNode(const ImVec2& mp) {
        uint64_t best = 0; float bestD = 1e30f;
        for (const auto& kv : m_rectByGrid) {
            const Rect& r = kv.second;
            float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
            bool inside = (r.w > 1 && r.h > 1 && mp.x >= r.x && mp.x <= r.x + r.w && mp.y >= r.y && mp.y <= r.y + r.h);
            float dx = mp.x - cx, dy = mp.y - cy; float d = std::sqrt(dx * dx + dy * dy);
            if (inside || d <= HIT_RADIUS) { if (d < bestD) { bestD = d; best = kv.first; } }
        }
        return best;
    }

    // Fresh per-grid node UI state (biome + map-state) via ONE transient
    // BASIC|UISTATE service enumeration — the kick-time replacement for the old
    // per-node byte reads (lock/search/scan read these fresh, not from the
    // throttled snapshot). Entries without a live UI element are skipped: the
    // call sites gate on n.uiPtr, matching the old behavior.
    struct UiState { int biome = -1; int mapState = 0; };
    std::unordered_map<uint64_t, UiState> ReadUiStates() {
        std::unordered_map<uint64_t, UiState> out;
        for (const auto& n : ctx()->Atlas.Nodes(PSDK_ATLAS_NODE_BASIC | PSDK_ATLAS_NODE_UISTATE))
            if (n.uiAddress) out[FR::GridKey(n.gridX, n.gridY)] = UiState{ n.biome, n.mapState };
        return out;
    }
    // Unknown grid (snapshot/pass churn race) -> defaults: not completed, no
    // biome exclusion — the old fresh read's common outcome for such nodes.
    static UiState UiStateOf(const std::unordered_map<uint64_t, UiState>& m, uint64_t k) {
        auto it = m.find(k);
        return it != m.end() ? it->second : UiState{};
    }

    // The user's routing preferences for one loaded map (values from a fresh kick-time UI-state pass).
    //   biomeExcl = in a biome the user excluded: never a step after the START.
    //   startOk   = may be a START (not completed, and not excluded by a NON-Breach biome).
    // SPECIAL CASE (Breach Stronghold, biome 9): step-excluded but still allowed as a START when
    // revealed (purple) — the only biome with this asymmetry. Every other excluded biome blocks both.
    // The game's own rule (regular map, not completed, loaded) is FR::GameAllowsStep in the worker.
    void ClassifyMapForRouting(const UiState& u, bool& biomeExcl, bool& startOk) const {
        bool completed = (u.mapState & MAPSTATE_COMPLETED) != 0;
        biomeExcl = !m_exclBiomes.empty() && m_exclBiomes.count(u.biome) != 0;
        startOk = !completed && !(biomeExcl && u.biome != BIOME_BREACH_STRONGHOLD);
    }

    // Everything the worker needs about the loaded maps, read on the drawing thread at kick time:
    // markers and UI addresses, map types (Core), fresh map states and biomes, the user's biome
    // exclusions, the player's picks so far, and the candidates for the first planned map. With no
    // pick yet they are the offered STARTs the user may start from; after a pick they are the maps
    // the game offers next (selVecA then holds exactly those). `skip`: candidates already scanned.
    void FillMaps(WorkerInput& in, const FR::AtlasSnapshot& snap, const std::unordered_set<uint64_t>* skip) {
        for (const FR::Grid& g : snap.selectedB) in.prefix.push_back(FR::GridKey(g));
        const bool picking = !in.prefix.empty();
        auto uiStates = ReadUiStates();   // fresh biome/map-state (one transient pass)
        for (const auto& n : snap.nodes) {
            uint64_t k = FR::GridKey(n.grid);
            in.marker[k] = n.marker;
            in.uiPtr[k]  = n.uiPtr;
            if (!n.uiPtr) continue;
            const UiState u = UiStateOf(uiStates, k);
            in.mapState[k] = u.mapState;
            in.mapType[k]  = m_core.MapType(k);
            bool biomeExcl = false, startOk = false;
            ClassifyMapForRouting(u, biomeExcl, startOk);
            if (biomeExcl) in.excluded.insert(k);
            if (!snap.revealedA.count(k) || (skip && skip->count(k))) continue;
            if (picking ? !biomeExcl : startOk) in.starts.push_back(k);
        }
    }

    // Whether a candidate's routes are complete now: it has its own adjacency entry, or it is the
    // line's last map (nothing is planned past it). A candidate without either is planned (its
    // branch counts toward the "zoom out" note) but not marked searched, so the live append plans
    // it again once its region loads.
    static bool Plannable(const WorkerInput& in, uint64_t k) {
        return in.conn.count(k) != 0 || in.pathCap - static_cast<int>(in.prefix.size()) <= 1;
    }
    static bool SamePicks(const std::vector<uint64_t>& a, const std::vector<FR::Grid>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (a[i] != FR::GridKey(b[i])) return false;
        return true;
    }

    bool IsEligible(uint64_t grid) {   // any revealed Rite map (selVecA "purple"), not excluded (name/biome)
        const auto& snap = m_core.Snap();
        auto it = snap.byGrid.find(grid);
        if (it == snap.byGrid.end()) return false;
        // Gated on selVecA (purple) membership, NOT the per-map record marker. The marker
        // reads inconsistent values across atlas contexts (e.g. 0x30000691 vs 0x461 when the atlas is
        // opened in-map via the crown) and flickers with off-region duplicate entries, which made
        // revealed maps un-lockable. selVecA is read straight off the panel and is reliable.
        if (!snap.revealedA.count(grid)) return false;
        if (NameExcludedIn(NameOf(FromKey(grid)), m_exclExact, m_exclContains)) return false;
        int biome = m_core.CachedBiome(grid);   // static per map; filled by Core's detail passes
        // Breach Stronghold may still START a path (step-excluded, start-allowed); once the player has
        // picked maps, an offered map is a step, so every excluded biome blocks it.
        if (!m_exclBiomes.empty() && m_exclBiomes.count(biome) &&
            (biome != BIOME_BREACH_STRONGHOLD || !snap.selectedB.empty()))
            return false;
        return true;
    }

    std::string NameOf(const FR::Grid& g) {
        uint64_t k = FR::GridKey(g);
        auto it = m_nameCache.find(k);
        if (it != m_nameCache.end()) return it->second;
        const auto& snap = m_core.Snap();
        auto nit = snap.byGrid.find(k);
        std::string nm = (nit != snap.byGrid.end()) ? m_core.NodeName(nit->second->uiPtr) : "";
        if (nm.empty()) {
            // Unresolved (off-region / not-yet-loaded duplicate node): return a coord fallback but
            // do NOT cache it, so the real name resolves once you pan to the map. Same off-region
            // stale-duplicate trap as the marker cache (fix 518775ff) — caching the "(x,y)" fallback
            // froze far maps as coords until a restart.
            char b[32]; std::snprintf(b, sizeof(b), "(%d,%d)", g.x, g.y);
            return b;
        }
        m_nameCache[k] = nm;   // cache only a resolved, real name (stable per grid)
        return nm;
    }

    // The folded text (FR::FoldCase) of a drawing-thread string: map names and reward labels repeat
    // across thousands of chains, so it is cached by the text itself and cleared when it grows
    // large. Hold one returned reference at a time (a later call may clear the cache).
    const std::string& Folded(const std::string& s) {
        const auto it = m_foldCache.find(s);
        if (it != m_foldCache.end()) return it->second;
        if (m_foldCache.size() >= 8192) m_foldCache.clear();
        return m_foldCache.emplace(s, FR::FoldCase(s)).first->second;
    }

    // ---------- exclusions config (editable files + UI) ----------
    std::filesystem::path ExclDir()        const { return DirectoryPath() / "config"; }
    std::filesystem::path ExclMapsPath()   const { return ExclDir() / "excluded_maps.txt"; }
    std::filesystem::path ExclBiomesPath() const { return ExclDir() / "excluded_biomes.txt"; }

    static std::string Trim(std::string s) {
        while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
        size_t i = 0; while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        return s.substr(i);
    }

    void LoadExclusions() {
        m_exclExact.clear(); m_exclContains.clear(); m_exclBiomes.clear();
        std::ifstream mf(ExclMapsPath());
        if (mf.is_open()) {
            std::string line;
            while (std::getline(mf, line)) {
                line = Trim(line);
                if (line.empty() || line[0] == '#') continue;
                if (line.size() >= 2 && line.front() == '*' && line.back() == '*')
                    m_exclContains.push_back(line.substr(1, line.size() - 2));
                else m_exclExact.insert(line);
            }
        } else {
            for (const char* d : kDefaultExclExact) m_exclExact.insert(d);
            m_exclContains.push_back("Hideout");
            SaveExclusionsMaps();   // create the file with defaults on first run
        }
        // A file from before PoE2 1.0 lists ids 0..12 only: the castles 13..15 load not excluded,
        // as on a fresh install (FR_Biomes.h).
        std::ifstream bf(ExclBiomesPath());
        if (bf.is_open()) {
            m_exclBiomes = FR::ParseExcludedBiomes(bf);
        } else {
            m_exclBiomes = FR::DefaultExcludedBiomes();   // Breach Stronghold only, on a fresh install
            SaveExclusionsBiomes();
        }
        std::ifstream sf(ExclDir() / "search.txt");
        if (sf.is_open()) {
            std::string line;
            if (std::getline(sf, line)) { line = Trim(line); FR::CopyUtf8(line, m_searchBuf, sizeof(m_searchBuf)); }
        } else { std::snprintf(m_searchBuf, sizeof(m_searchBuf), "Mageblood"); SaveSearch(); }
        std::ifstream pf(ExclDir() / "prefs.txt");
        if (pf.is_open()) {
            std::string key; float val;
            while (pf >> key >> val) { if (key == "alpha") m_windowAlpha = std::clamp(val, 0.20f, 1.0f); }
        }
        m_exclLoaded = true;
    }

    void SaveExclusionsMaps() {
        std::error_code ec; std::filesystem::create_directories(ExclDir(), ec);
        std::ofstream f(ExclMapsPath(), std::ios::trunc);
        if (!f.is_open()) return;
        f << "# ForetoldRewards excluded maps. One entry per line. '#' starts a comment.\n";
        f << "# Exact name (e.g. The Iron Citadel) or *substring* (e.g. *Hideout*).\n";
        std::vector<std::string> ex(m_exclExact.begin(), m_exclExact.end()); std::sort(ex.begin(), ex.end());
        for (const auto& s : ex) f << s << "\n";
        for (const auto& s : m_exclContains) f << "*" << s << "*\n";
    }

    void SaveExclusionsBiomes() {
        std::error_code ec; std::filesystem::create_directories(ExclDir(), ec);
        std::ofstream f(ExclBiomesPath(), std::ios::trunc);
        if (!f.is_open()) return;
        FR::WriteExcludedBiomes(f, m_exclBiomes);
    }

    void SaveSearch() {   // persist the search box text to config/search.txt
        std::error_code ec; std::filesystem::create_directories(ExclDir(), ec);
        std::ofstream f(ExclDir() / "search.txt", std::ios::trunc);
        if (f.is_open()) f << m_searchBuf << "\n";
    }

    void SavePrefs() {   // persist window prefs (opacity) to config/prefs.txt
        std::error_code ec; std::filesystem::create_directories(ExclDir(), ec);
        std::ofstream f(ExclDir() / "prefs.txt", std::ios::trunc);
        if (f.is_open()) f << "alpha " << m_windowAlpha << "\n";
    }

    void DrawExclusionsTab() {
        if (!m_exclLoaded) LoadExclusions();
        Note(Tr("excl_note"));
        ImGui::TextWrapped("%s", Tr("excl_files"));
        if (ImGui::Button(TrId("excl_reload"))) LoadExclusions();
        ImGui::Separator();

        ImGui::TextUnformatted(Tr("excl_maps"));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
        bool add = ImGui::InputText("##fr_excl_add", m_exclAddBuf, sizeof(m_exclAddBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        add |= ImGui::Button(TrId("excl_add"));
        if (add && m_exclAddBuf[0]) {
            std::string s = Trim(m_exclAddBuf);
            if (!s.empty()) {
                if (s.size() >= 2 && s.front() == '*' && s.back() == '*') m_exclContains.push_back(s.substr(1, s.size() - 2));
                else m_exclExact.insert(s);
                SaveExclusionsMaps();
            }
            m_exclAddBuf[0] = 0;
        }
        if (ImGui::BeginChild("##fr_excl_list", ImVec2(0, 180), true)) {
            // exact names (sorted) then *substring* entries, laid out 6 per row.
            std::vector<std::string> ex(m_exclExact.begin(), m_exclExact.end()); std::sort(ex.begin(), ex.end());
            std::string removeExact; int removeContains = -1;
            if (ImGui::BeginTable("##fr_maps", 6, ImGuiTableFlags_SizingStretchSame)) {
                int col = 0;
                auto cell = [&](const std::string& label, bool isContains, const std::string& key, int idx) {
                    ImGui::TableNextColumn();
                    ImGui::PushID(col++);
                    if (ImGui::SmallButton("x")) { if (isContains) removeContains = idx; else removeExact = key; }
                    ImGui::SameLine(); ImGui::TextUnformatted(label.c_str());
                    ImGui::PopID();
                };
                for (const auto& s : ex) cell(s, false, s, -1);
                for (size_t i = 0; i < m_exclContains.size(); ++i) cell("*" + m_exclContains[i] + "*", true, "", (int)i);
                ImGui::EndTable();
            }
            if (!removeExact.empty()) { m_exclExact.erase(removeExact); SaveExclusionsMaps(); }
            else if (removeContains >= 0 && removeContains < (int)m_exclContains.size()) {
                m_exclContains.erase(m_exclContains.begin() + removeContains); SaveExclusionsMaps();
            }
        }
        ImGui::EndChild();   // after every BeginChild, also when it returned false
        ImGui::Separator();
        ImGui::TextUnformatted(Tr("excl_biomes"));
        if (ImGui::BeginTable("##fr_biomes", 3, ImGuiTableFlags_SizingStretchSame)) {
            for (int b = 0; b < BIOME_COUNT; ++b) {
                ImGui::TableNextColumn();
                bool on = m_exclBiomes.count(b) != 0;
                const std::string lbl = std::string(Tr(BiomeKey(b))) + "###bi" + std::to_string(b);
                if (ImGui::Checkbox(lbl.c_str(), &on)) {
                    if (on) m_exclBiomes.insert(b); else m_exclBiomes.erase(b);
                    SaveExclusionsBiomes();
                }
            }
            ImGui::EndTable();
        }
    }

    // ---------- performance tab (live instrumentation) ----------
    void DrawPerfTab() {
        ImGuiIO& io = ImGui::GetIO();
        Show(TrF("perf_host_fps", { { "fps", Num("%.1f", io.Framerate) },
                                    { "ms", Num("%.2f", io.Framerate > 0 ? 1000.0f / io.Framerate : 0.0f) } }));
        ImGui::SameLine();
        if (ImGui::Button(TrId("perf_reset"))) { m_prof.resetAll(); m_rebuildCount = 0; }
        Note(Tr("perf_legend"));

        ImGui::SeparatorText(Tr("perf_section_frame"));
        if (ImGui::BeginTable("##fr_perf_frame", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(TrId("perf_col_section"));  ImGui::TableSetupColumn(TrId("perf_col_last"));
            ImGui::TableSetupColumn(TrId("perf_col_avg"));      ImGui::TableSetupColumn(TrId("perf_col_max"));
            ImGui::TableSetupColumn(TrId("perf_col_n"));        ImGui::TableHeadersRow();
            // A child row (a part of DrawUI's frame) is indented by code; function names stay English.
            auto row = [&](const char* name, bool child, const ProfStat& s) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (child) ImGui::Indent();
                ImGui::TextUnformatted(name);
                if (child) ImGui::Unindent();
                ImGui::TableNextColumn(); ImGui::Text("%.3f", s.lastMs());
                ImGui::TableNextColumn(); ImGui::Text("%.3f", s.avgMs());
                ImGui::TableNextColumn(); ImGui::Text("%.3f", s.maxMs());
                ImGui::TableNextColumn(); ImGui::Text("%llu", (unsigned long long)s.n());
            };
            row(Tr("perf_row_draw_ui"),       false, m_prof.drawUI);
            row(Tr("perf_row_rebuild_rects"), true,  m_prof.rebuildRects);
            row("DrawRoute",                  true,  m_prof.drawRoute);
            row("DrawAllCoords",              true,  m_prof.drawAllCoords);
            row("HandleHover",                true,  m_prof.handleHover);
            row(Tr("perf_row_window_filter"), true,  m_prof.windowFilter);
            row("PollResult",                 true,  m_prof.pollResult);
            row(Tr("perf_row_core_update"),   false, m_prof.coreUpdate);
            ImGui::EndTable();
        }

        ImGui::SeparatorText(Tr("perf_section_csr"));
        Show(TrF("perf_csr_per_call", { { "avg", Num("%.1f", m_prof.csr.avgUs()) }, { "max", Num("%.1f", m_prof.csr.maxUs()) },
                                        { "calls", std::to_string(m_prof.csr.n()) } }));
        Show(TrF("perf_csr_last_frame", { { "count", std::to_string(m_csrLastFrame) } }));
        Show(TrF("perf_csr_rebuild", { { "count", std::to_string(m_csrInLastRebuild) }, { "rebuilds", std::to_string(m_rebuildCount) } }));
        Show(TrF("perf_affine", { { "state", m_xform.valid ? Tr("perf_affine_valid") : Tr("perf_affine_fallback") },
                                  { "px", Num("%.1f", XFORM_MAX_RESIDUAL) } }));
        Note(Tr("perf_csr_note"));

        ImGui::SeparatorText(Tr("perf_section_core"));
        Show(TrF("perf_core_total", { { "total", Num("%.3f", m_core.perfUpdateMs) }, { "conn", Num("%.3f", m_core.perfConnMs) },
                                      { "nodes", Num("%.3f", m_core.perfNodesMs) }, { "sel", Num("%.3f", m_core.perfSelMs) } }));
        Show(TrF("perf_core_counts", { { "nodes", std::to_string(m_core.perfNodeCount) }, { "conn", std::to_string(m_core.perfConnCount) },
                                       { "revealed", std::to_string(m_core.perfRevealedCount) } }));
        {
            const auto ts = m_core.TypeState();
            const char* state = ts == FR::Core::MapTypeState::Trusted ? Tr("perf_map_types_trusted")
                              : ts == FR::Core::MapTypeState::Refused ? Tr("perf_map_types_refused")
                              : Tr("perf_map_types_not_found");
            Show(TrF("perf_map_types", { { "state", state }, { "offset", Num("0x%X", m_core.TypeRowOffset() < 0 ? 0 : m_core.TypeRowOffset()) },
                                         { "count", std::to_string(m_core.TypedMapCount()) } }));
        }
        Note(Tr("perf_core_note"));

        ImGui::SeparatorText(Tr("perf_section_worker"));
        Show(TrF("perf_reward_table", { { "ms", Num("%.1f", m_core.perfInjectMs) }, { "weights", std::to_string(m_core.perfWeightCount) },
                                        { "combos", std::to_string(m_core.perfComboCount) },
                                        { "source", m_lastInjectFromCache.load(std::memory_order_relaxed) ? Tr("perf_from_cache") : Tr("perf_computed") } }));
        Show(TrF("perf_build_chains", { { "last", Num("%.1f", m_prof.buildChains.lastMs()) }, { "avg", Num("%.1f", m_prof.buildChains.avgMs()) },
                                        { "max", Num("%.1f", m_prof.buildChains.maxMs()) } }));
        Show(TrF("perf_last_run", { { "nodes", std::to_string(m_lastExplored.load(std::memory_order_relaxed)) },
                                    { "chains", std::to_string(m_lastEmitted.load(std::memory_order_relaxed)) } }));
        int wf = m_workerFaults.load(std::memory_order_relaxed);
        if (wf > 0) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", TrF("perf_worker_faults", { { "count", std::to_string(wf) } }).c_str());
        else        ImGui::TextDisabled("%s", TrF("perf_worker_faults_none", { { "count", "0" } }).c_str());

        ImGui::SeparatorText(Tr("perf_section_live"));
        const auto& snap = m_core.Snap();
        // The lock state's own identifier (LockState), the same spelling as the code.
        const char* st = m_lockState == LockState::Idle ? "Idle"
                       : m_lockState == LockState::Computing ? "Computing" : "Ready";
        Show(TrF("perf_state", { { "state", st }, { "chains", std::to_string(m_chains.size()) },
                                 { "rects", std::to_string(m_rectByGrid.size()) } }));
        Show(TrF("perf_seed", { { "seed", Num("%08X", snap.lineSeed) }, { "cap", std::to_string(snap.pathCap) },
                                { "valid", snap.valid ? "1" : "0" } }));
        Show(TrF("perf_flags", { { "hover", m_hoverMode ? "1" : "0" }, { "debug", m_debug ? "1" : "0" },
                                 { "all", m_debugAllCoords ? "1" : "0" }, { "window", m_showWindow ? "1" : "0" },
                                 { "fresh", m_rectsFresh ? "1" : "0" } }));
        if (ImGui::SliderInt(TrId("perf_throttle"), &m_throttleMs, 16, 500)) {}
        Note(Tr("perf_throttle_note"));
    }

    // ---------- lock / worker ----------
    void StartWorker() {
        if (m_worker.joinable()) return;
        m_stop = false;
        m_worker = std::thread(&ForetoldRewardsPlugin::WorkerLoop, this);
    }
    void StopWorker() {
        { std::lock_guard<std::mutex> lk(m_jobMutex); m_stop = true; }
        m_jobCv.notify_one();
        if (m_worker.joinable()) m_worker.join();
    }

    void StartLock(uint64_t startGrid) {
        const auto& snap = m_core.Snap();
        WorkerInput in;
        in.startGrid = startGrid;
        in.purple    = snap.revealedA;   // reward-map set for the DFS (markers unreliable in-map/crown)
        in.lineSeed  = snap.lineSeed;
        in.pathCap   = snap.pathCap;
        in.conn      = m_core.Conn();                       // copy (worker owns its data)
        in.exclExact    = m_exclExact;
        in.exclContains = m_exclContains;
        FillMaps(in, snap, nullptr);   // the locked map is the only candidate: in.starts is not used
        m_planPrefix = in.prefix;
        uint64_t gen = m_curGen.fetch_add(1) + 1;
        { std::lock_guard<std::mutex> lk(m_jobMutex); m_job = std::move(in); m_jobGen = gen; m_jobPending = true; m_routeWaiting.store(true, std::memory_order_relaxed); }
        m_jobCv.notify_one();
        { std::lock_guard<std::mutex> lk(m_resultMutex); m_resultReady = false; }
        StartWorker();
        m_lockedStart = startGrid; m_lockedSeed = snap.lineSeed; m_isSearchResult = false;
        m_lockState = LockState::Computing; m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; m_shownDirty = true;
        m_searchSession = false; m_appendPending = false;   // locking ends any search session
        m_searchMatch = FR::SearchMatch{};   // lock mode has no search terms -> no priority colour/sort
        m_searchedStarts.clear(); m_chainKeys.clear();
    }

    // Search every purple (selVecA) start for chains whose rewards match `termsRaw` (comma-separated,
    // partial, any-match). Heavy -> runs on the worker; the window shows progress. Limited to maps
    // currently loaded in the connTable (zoom out to cover more of the line).
    void StartSearch(const std::string& termsRaw, bool bestValue = false, bool oneShot = false) {
        const auto& snap = m_core.Snap();
        if (!snap.valid || snap.lineSeed == 0) return;
        if (!bestValue && !oneShot) SaveSearch();   // don't persist one-shot / best-value searches to search.txt
        WorkerInput in;
        in.search   = true;
        in.bestValue = bestValue;
        in.purple   = snap.revealedA;
        in.lineSeed = snap.lineSeed;
        in.pathCap  = snap.pathCap;
        in.conn     = m_core.Conn();
        in.exclExact    = m_exclExact;
        in.exclContains = m_exclContains;
        // The ids each term matches (label in the program language or English), recorded now: the
        // result sort + colour (term[0] = most important) and the live appends use them, so a
        // later language switch keeps both.
        m_searchMatch = MatchSearch(FR::ParseSearchTerms(termsRaw));
        in.terms    = m_searchMatch.terms;
        in.matchIds = m_searchMatch.all;
        FillMaps(in, snap, nullptr);   // starts: the offered STARTs, or the offered next picks after a pick
        m_planPrefix = in.prefix;
        m_searchTotal.store((int)in.starts.size());
        m_searchProgress.store(0);
        m_searchTermsDisplay = bestValue ? std::string() : termsRaw;
        m_searchBestValue    = bestValue;   // shown as the language's "most valuable path"
        m_searchSession     = !bestValue && !oneShot;   // best-value / per-reward Path are one-shot (no live-append)
        m_searchedStarts.clear();
        m_chainKeys.clear();
        for (uint64_t s : in.starts) if (Plannable(in, s)) m_searchedStarts.insert(s);   // initial pass covers these
        m_appendPending = false;
        uint64_t gen = m_curGen.fetch_add(1) + 1;
        { std::lock_guard<std::mutex> lk(m_jobMutex); m_job = std::move(in); m_jobGen = gen; m_jobPending = true; m_routeWaiting.store(true, std::memory_order_relaxed); }
        m_jobCv.notify_one();
        { std::lock_guard<std::mutex> lk(m_resultMutex); m_resultReady = false; }
        StartWorker();
        m_lockedStart = 0; m_lockedSeed = snap.lineSeed; m_isSearchResult = true;
        m_lockState = LockState::Computing; m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; m_shownDirty = true;
    }

    // Scan ONLY newly-loaded purple starts (not yet scanned) with the active terms,
    // appending results. No-op unless a search session is active and live mode is on.
    void StartSearchAppend() {
        if (!m_searchSession || !m_liveSearch || m_appendPending) return;
        if (m_lockState == LockState::Computing) return;     // don't stack on a running job
        const auto& snap = m_core.Snap();
        if (!snap.valid || snap.lineSeed == 0 || snap.lineSeed != m_lockedSeed) return;
        // The player picked maps since the search: its routes and new offered maps belong to
        // different states of the line. Nothing is appended; the window asks to plan again.
        if (!SamePicks(m_planPrefix, snap.selectedB)) return;
        // Cheap early-out (this runs every Update tick now): only build a job when a NEW purple start
        // has actually loaded (in the edge graph, not yet searched). Pure hash lookups, no memory
        // reads -> safe to run per tick; the costly MapState scan below only runs when there IS new work.
        {
            const auto& conn = m_core.Conn();
            const bool lastMap = snap.pathCap - static_cast<int>(snap.selectedB.size()) <= 1;
            bool hasNew = false;
            for (const auto& n : snap.nodes) {
                uint64_t k = FR::GridKey(n.grid);
                if (n.uiPtr && (conn.count(k) || lastMap) && snap.revealedA.count(k) && !m_searchedStarts.count(k)) { hasNew = true; break; }
            }
            if (!hasNew) return;
        }
        WorkerInput in;
        in.search = true; in.append = true; in.purple = snap.revealedA;
        in.lineSeed = snap.lineSeed; in.pathCap = snap.pathCap;
        in.conn = m_core.Conn();
        in.exclExact = m_exclExact; in.exclContains = m_exclContains;
        in.terms    = m_searchMatch.terms;   // the session's match, recorded when the search started
        in.matchIds = m_searchMatch.all;
        FillMaps(in, snap, &m_searchedStarts);   // only runs when NEW starts exist (the early-out above)
        if (in.starts.empty()) return;                         // nothing new loaded
        for (uint64_t s : in.starts) if (Plannable(in, s)) m_searchedStarts.insert(s);
        uint64_t gen = m_curGen.fetch_add(1) + 1;
        // NOTE: do NOT set m_routeWaiting here. A live-search APPEND is background work (fires as maps
        // load), not a user click. Setting m_routeWaiting made the background obtainable scan ABORT on
        // every append (line 1234) -> during loading with Live on it never COMPLETED -> rewards stayed
        // missing from the list until "Find best path" folded them in. The append still gets worker
        // priority via m_jobPending; it just no longer starves the obtainable scan. (Only user-initiated
        // jobs — Search/Find best path/Path/lock — set m_routeWaiting, so the OB scan still yields to those.)
        { std::lock_guard<std::mutex> lk(m_jobMutex); m_job = std::move(in); m_jobGen = gen; m_jobPending = true; }
        m_jobCv.notify_one();
        m_appendPending = true;
    }

    // Kick a background scan that enumerates all complete routes from the loaded purple starts and
    // collects the reward set actually reachable (the route-DEPENDENT obtainable list). Uses a
    // separate worker slot + generation so it never disturbs a user lock/search. Triggered by
    // StartObtainableIfNeeded; the start/exclusion logic mirrors StartSearch.
    void StartObtainableScan() {
        const auto& snap = m_core.Snap();
        if (!snap.valid || snap.lineSeed == 0) return;
        WorkerInput in;
        in.obtainable = true;
        in.purple    = snap.revealedA;
        in.lineSeed  = snap.lineSeed;
        in.pathCap   = snap.pathCap;
        in.conn      = m_core.Conn();
        in.exclExact = m_exclExact; in.exclContains = m_exclContains;
        FillMaps(in, snap, nullptr);
        if (!in.prefix.empty()) in.starts.clear();   // the obtainable set is a whole-line view: no picks yet
        if (in.starts.empty()) { m_obScanConnMax = m_obScanConnInFlight; return; }   // no starts at this size -> mark handled, don't spin
        uint64_t gen = m_obGen.fetch_add(1) + 1;
        { std::lock_guard<std::mutex> lk(m_jobMutex); m_obJob = std::move(in); m_obJobGen = gen; m_obJobPending = true; }
        m_jobCv.notify_one();
        StartWorker();
        m_obComputing = true;
        m_lastObScan = std::chrono::steady_clock::now(); m_haveObTime = true;
        m_obActiveSince = m_lastObScan;  // reset the max-wait baseline so continuous map-loading can't thrash re-scans
    }

    // Keep the "obtainable this line" list == the rewards every route over the CURRENTLY-LOADED line can
    // yield — exactly what the global Search enumerates. The connTable is viewport-dependent (FR_Core.h: it
    // grows as you pan/zoom in more of the line), so a single early scan misses maps that load later, and
    // "Find best path"/"Path" then surface rewards the frozen list never had. We (re)scan whenever the
    // connTable GROWS and UNION the results in (monotonic — it only ever accumulates, never drops a reward).
    // Trigger on connTable SIZE, NOT on new starts: a reward is g(lineSeed,a3,a4) (path-independent), so a
    // map loading DEEP in the line can complete a chain from an already-seen start and realize a new (a3,a4)
    // cell without any new start appearing — tracking starts alone misses exactly that (the Very Rare Unique
    // case). Reset only on a new Rite line / atlas reopen. (User model 2026-06-16: "build it like Search".)
    void StartObtainableIfNeeded() {
        const auto& snap = m_core.Snap();
        bool active = snap.valid && snap.lineSeed != 0;
        if (!active) {                               // atlas closed -> arm a fresh recompute for the next open
            m_obWasValid = false; m_obScanDue = false;
            if (m_obComputing) { m_obGen.fetch_add(1); m_obComputing = false; }
            return;
        }
        auto now = std::chrono::steady_clock::now();
        bool reform = !m_obWasValid || snap.lineSeed != m_obSeed;   // atlas (re)opened, or a new Rite line
        m_obWasValid = true;
        if (reform) {
            if (snap.lineSeed != m_obSeed) { m_routableIds.clear(); m_routableSet.clear(); m_atlasDirty = true; }   // wrong-line list -> drop now
            m_obSeed = snap.lineSeed;
            m_obScanConnMax = 0;                      // nothing scanned for this open -> first growth triggers a scan
            if (m_obComputing) { m_obGen.fetch_add(1); m_obComputing = false; }   // cancel any stale in-flight scan
            m_obActiveSince = now; m_obStableSince = now; m_obConnSize = -1; m_obScanDue = false;
        }
        if (m_obComputing) return;                   // a scan is in flight
        // (Re)scan whenever the loaded subgraph has grown beyond what a scan has already covered. High-water
        // so zooming back IN (smaller connTable) never re-triggers and never shrinks the list.
        int connSize = (int)m_core.Conn().size();
        if (connSize != m_obConnSize) { m_obConnSize = connSize; m_obStableSince = now; }
        if (connSize <= m_obScanConnMax) { m_obScanDue = false; m_obActiveSince = now; return; }   // nothing new loaded
        m_obScanDue = true;                          // a (re)scan is pending -> drives the "scanning..." hint
        // Debounce: scan once the connTable settles (stops growing) or after a hard max-wait, so a long
        // continuous zoom-out coalesces into a few scans instead of one per loaded map.
        long long stableMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_obStableSince).count();
        long long pendingMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - m_obActiveSince).count();
        if (stableMs >= OB_SETTLE_MS || pendingMs >= OB_MAXWAIT_MS) {
            m_obScanConnInFlight = connSize;         // size this scan covers -> high-water on completion
            StartObtainableScan();
        }
    }

    void Unlock() {
        m_curGen.fetch_add(1);                              // invalidate any in-flight result
        m_lockState = LockState::Idle; m_lockedStart = 0; m_lockedSeed = 0; m_isSearchResult = false;
        m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; m_shownDirty = true;
        m_searchSession = false; m_appendPending = false;
        m_searchedStarts.clear(); m_chainKeys.clear();
        m_planPrefix.clear(); m_cutAtEdge = 0;
        { std::lock_guard<std::mutex> lk(m_resultMutex); m_resultReady = false; }
    }

    void AutoUnlockOnLineChange() {
        if (m_lockState == LockState::Idle) return;
        const auto& snap = m_core.Snap();
        if (snap.valid && snap.lineSeed != 0 && snap.lineSeed != m_lockedSeed) Unlock();
    }

    // Fold reward ids into the accumulated "obtainable this line" set (render thread only). Returns true
    // if anything was new. The set only ever grows within an atlas-open (reset on line change).
    template <class Container>
    bool UnionRoutable(const Container& ids) {
        bool added = false;
        for (const auto& id : ids)
            if (!id.empty() && m_routableSet.insert(id).second) { m_routableIds.push_back(id); added = true; }
        return added;
    }

    void PollResult() {
        std::lock_guard<std::mutex> lk(m_resultMutex);
        if (m_resultReady && m_resultGen == m_curGen.load()) {
            m_cutAtEdge = m_resultAppend ? m_cutAtEdge + m_resultCut : m_resultCut;
            if (m_resultAppend) {
                for (auto& ch : m_resultChains) {
                    std::string key = ChainKey(ch);
                    if (m_chainKeys.insert(key).second) { LabelChain(ch); m_chains.push_back(std::move(ch)); }
                }
                m_appendPending = false;
            } else {
                m_chains = std::move(m_resultChains);
                m_chainKeys.clear();
                for (auto& ch : m_chains) { m_chainKeys.insert(ChainKey(ch)); LabelChain(ch); }
                m_selectedChains.clear(); m_selAnchor = -1;
                m_appendPending = false;   // a replace-result supersedes any pending append
            }
            // Fold every reward a search/best-path result actually contains into the obtainable list, so
            // the top table is ALWAYS a superset of what any displayed route shows (closes the race where
            // a just-loaded map lets "Find best path" reach a reward the background scan hasn't caught yet).
            if (m_isSearchResult && UnionRoutable(m_resultRewardIds)) m_atlasDirty = true;
            m_resultReady = false;
            m_lockState = LockState::Ready;
            m_shownDirty = true;
        }
        if (m_obResultReady) {   // background obtainable scan finished
            if (m_obResultGen == m_obGen.load()) {   // fresh result for the current scan (stale -> drop)
                m_obComputing = false;
                // UNION the confirmed routable rewards into the accumulated list (monotonic, never shrink).
                // A partial (yielded) scan still contributes valid rewards; only a COMPLETE pass marks its
                // starts covered, so a partial result re-scans later instead of leaving the set "done".
                if (UnionRoutable(m_obResultIds)) m_atlasDirty = true;
                if (m_obResultComplete) m_obScanConnMax = m_obScanConnInFlight;   // this connTable size fully covered
            }
            m_obResultReady = false;
        }
    }

    void WorkerLoop() {
        for (;;) {
            WorkerInput job; uint64_t gen;
            {
                std::unique_lock<std::mutex> lk(m_jobMutex);
                m_jobCv.wait(lk, [&] { return m_jobPending || m_obJobPending || m_stop; });
                if (m_stop) return;
                if (m_jobPending) {                  // user route jobs take priority over the background list scan
                    job = std::move(m_job); gen = m_jobGen; m_jobPending = false;
                    m_routeWaiting.store(false, std::memory_order_relaxed);
                } else {
                    job = std::move(m_obJob); gen = m_obJobGen; m_obJobPending = false;
                }
            }
            // This runs on the plugin's OWN thread, which the host's SEH bridge does NOT wrap (it
            // only guards synchronous host->plugin calls). An unhandled C++ exception OR a structured
            // fault (access violation, etc.) here would terminate the whole POEFixer process. Double-
            // guard each job: a faulting job is dropped, the worker and the host stay alive.
            if (!ProcessJobSEH(job, gen))
                m_workerFaults.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // SEH layer — catches structured faults (AV, etc.). Kept free of locals that need C++ unwinding
    // (MSVC C2712: __try cannot coexist with object unwinding), so it only forwards to the C++ layer.
    int ProcessJobSEH(WorkerInput& job, uint64_t gen) {
        __try { return ProcessJobGuarded(job, gen); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }
    // C++ exception layer (bad_alloc, length_error, ...). Returns 1 = ok, 0 = the job threw/faulted.
    int ProcessJobGuarded(WorkerInput& job, uint64_t gen) {
        try { ProcessJob(job, gen); return 1; }
        catch (...) { return 0; }
    }
    void ProcessJob(WorkerInput& job, uint64_t gen) {
        // Staleness is tracked per job kind: route jobs (m_curGen) vs the background obtainable list
        // scan (m_obGen) use independent generation counters, so they never cancel each other.
        auto stale = [&] { return (job.obtainable ? m_obGen.load() : m_curGen.load()) != gen; };

        // 1) reward table (cached per line; computed offline once) — shared by both job kinds
        std::vector<std::vector<FR::Reward>> table; bool tableOk = false;
        {
            std::lock_guard<std::mutex> lk(m_resultMutex);
            if (m_tableCacheOk && m_tableCacheSeed == job.lineSeed) { table = m_tableCache; tableOk = true; }
        }
        if (!job.obtainable) m_lastInjectFromCache.store(tableOk, std::memory_order_relaxed);  // true => no remote thread this run
        if (!tableOk) {
            // The Atlas service resolves the panel internally (stateless, worker-thread safe);
            // an unresolvable panel yields empty weights -> ComputeRewardTable returns false.
            // Every a3 the line can have (the cap may rise once the weights read in): the table
            // is cached per line, so it must not be cut at the cap seen at the first job.
            tableOk = m_core.ComputeRewardTable(job.lineSeed, FR::A3_HARDMAX, table);
            if (tableOk) {
                std::lock_guard<std::mutex> lk(m_resultMutex);
                m_tableCache = table; m_tableCacheSeed = job.lineSeed; m_tableCacheOk = true;
            }
        }
        if (stale()) return;             // stale (re-locked/unlocked / line changed) -> drop

        if (job.obtainable) {            // background list scan: route-reachable reward set
            std::vector<std::string> ids; bool aborted = false;
            CollectRoutableRewardIds(job, table, tableOk, ids, aborted);
            if (stale()) return;
            std::lock_guard<std::mutex> lk(m_resultMutex);
            m_obResultIds = std::move(ids); m_obResultGen = gen;
            m_obResultComplete = !aborted;   // partial (yielded to a route job) -> don't freeze; re-scan later
            m_obResultReady = true;
            return;
        }

        // 2) enumerate chains
        std::vector<Chain> chains;
        std::unordered_set<std::string> rewardIds;   // every reward id appearing in an emitted chain
        int cut = 0;                                 // branches cut at the loaded edge of the atlas
        BuildChains(job, table, tableOk, chains, &rewardIds, &cut);
        if (stale()) return;

        // 3) publish
        { std::lock_guard<std::mutex> lk(m_resultMutex);
          m_resultChains = std::move(chains); m_resultGen = gen; m_resultReady = true;
          m_resultAppend = job.append; m_resultRewardIds = std::move(rewardIds); m_resultCut = cut; }
    }

    // The worker's map-name lookup: each unique grid resolved once per job ("(x,y)" when unresolved).
    struct NameLookup {
        const WorkerInput& in;
        FR::Core& core;
        std::unordered_map<uint64_t, std::string> cache;
        const std::string& operator()(uint64_t k) {
            auto c = cache.find(k);
            if (c != cache.end()) return c->second;
            auto it = in.uiPtr.find(k);
            std::string nm = (it != in.uiPtr.end()) ? core.NodeName(it->second) : "";
            if (nm.empty()) { FR::Grid g = FromKey(k); char b[32]; std::snprintf(b, sizeof(b), "(%d,%d)", g.x, g.y); nm = b; }
            return cache.emplace(k, std::move(nm)).first->second;
        }
    };

    // May the planned route step onto map k (any map after the START)? The game's rule: the map is
    // loaded (in the atlas node list with a UI element), regular (EndgameMaps type 0; while the type
    // reading is not trusted, not a special map by name) and not completed. Then the user's own
    // exclusions: biome (in.excluded) and the map name list. The Rite marker plays no part: the game
    // never reads it, and on PoE2 1.0 the host's marker field reads 0 everywhere.
    static bool StepAllowed(const WorkerInput& in, NameLookup& nameOf, uint64_t k) {
        auto ui = in.uiPtr.find(k);
        if (ui == in.uiPtr.end() || !ui->second) return false;
        auto ty = in.mapType.find(k);
        auto ms = in.mapState.find(k);
        const int type  = ty != in.mapType.end() ? ty->second : FR::kMapTypeUnknown;
        const int state = ms != in.mapState.end() ? ms->second : 0;
        if (!FR::GameAllowsStep(type, state, [&] { return FR::IsSpecialMapName(nameOf(k)); })) return false;
        if (in.excluded.count(k)) return false;
        return !NameExcludedIn(nameOf(k), in.exclExact, in.exclContains);
    }

    void BuildChains(const WorkerInput& in, const std::vector<std::vector<FR::Reward>>& table,
                     bool tableOk, std::vector<Chain>& out,
                     std::unordered_set<std::string>* outIds = nullptr, int* cutAtEdge = nullptr) {
        ScopedT _t(m_prof.buildChains);
        NameLookup nameOf{ in, m_core, {} };
        // Raw reward ids for a step (a3 = maps picked before it, a4 = its rank; -1 = not derivable).
        auto rewardIdsAt = [&](int a3, int a4) -> std::vector<std::string> {
            if (!tableOk || a3 < 1 || a3 >= (int)table.size() || a4 < 0 || a4 > FR::A4_MAX) return {};
            return table[a3][a4].mods;
        };
        // Total chaos value of a step's reward(s) — for the "most valuable path" ranking (bestValue).
        // Unpriceable rewards normally count as 0; "Very Rare Unique" instead gets a fixed POTENTIAL
        // placeholder (FR::PotentialChaos) so routes that yield it aren't ignored by "Find best path".
        auto rewardValue = [&](const std::vector<std::string>& ids) -> double {
            double div = ctx()->Prices.GetRates().divineInChaos;
            double v = 0.0;
            for (const auto& m : ids) {
                FR::RewardPriceInfo pi = FR::PriceInfoFor(m);
                if (pi.priceName && pi.priceName[0]) v += ctx()->Prices.LookupPrice(pi.priceName).chaos * (double)pi.qty;
                else v += FR::PotentialChaos(m, div);   // unpriced "Very Rare Unique" -> ~20 div placeholder
            }
            return v;
        };
        // True if a step's reward(s) include a "potential"-valued reward (Very Rare Unique) — drives
        // the "(incl. potential)" marker on the route total so the user knows it isn't a real price.
        auto rewardPotential = [&](const std::vector<std::string>& ids) -> bool {
            for (const auto& m : ids) if (FR::IsPotentialValueReward(m)) return true;
            return false;
        };
        const int resultCap = in.search ? SEARCH_RESULT_CAP : CHAIN_STORE_CAP;
        const auto t0 = std::chrono::steady_clock::now();

        // A route's nodes with their rewards (the START and steps without a rank carry none).
        auto makeChain = [&](const FR::Route& r) {
            Chain ch; ch.reserve(r.size());
            for (const auto& st : r) {
                ChainNode nd; nd.grid = st.grid; nd.name = nameOf(st.grid);
                nd.rewardIds = rewardIdsAt(st.a3, st.a4);
                nd.value = rewardValue(nd.rewardIds);
                nd.potential = rewardPotential(nd.rewardIds);
                ch.push_back(std::move(nd));
            }
            return ch;
        };
        // search match: a chain is kept iff ANY reward (steps 1..) matches ANY search term: a catalog
        // reward through in.matchIds (its label in the program language or English, resolved on the
        // drawing thread), a reward the catalog does not know through its English fallback label.
        auto matches = [&](const FR::Route& r) -> bool {
            if (in.terms.empty()) return true;
            for (size_t i = 1; i < r.size(); ++i)
                for (const auto& id : rewardIdsAt(r[i].a3, r[i].a4))
                    if (FR::RewardMatches(in.matchIds, in.terms, id)) return true;
            return false;
        };

        FR::BestK<Chain> best(BEST_PATH_KEEP);
        bool truncated = false;
        FR::PlanRequest rq;
        rq.conn = &in.conn;
        rq.pathCap = in.pathCap;
        rq.prefix = in.prefix;
        rq.stepOk = [&](uint64_t k) { return StepAllowed(in, nameOf, k); };
        rq.exploreCap = in.search ? SEARCH_EXPLORE_CAP : PATH_HARD_CAP;
        // lock mode = the locked map; search mode = every offered candidate. A START the user's name
        // list excludes is skipped in search mode (a locked START was chosen by hand).
        if (!in.search) rq.next.push_back(in.startGrid);
        else for (uint64_t s : in.starts)
            if (!(in.prefix.empty() && NameExcludedIn(nameOf(s), in.exclExact, in.exclContains))) rq.next.push_back(s);
        if (in.search && !in.append) m_searchTotal.store((int)rq.next.size());
        int scanned = 0;
        rq.keepGoing = [&]() {
            if (!in.search) return true;
            if (!in.append) m_searchProgress.store(scanned++);
            auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            return el <= SEARCH_BUDGET_MS;
        };
        const FR::PlanStats st = FR::PlanRoutes(rq, [&](const FR::Route& r) -> bool {
            if (in.search && !matches(r)) return true;
            if (in.bestValue) {   // keep the BEST_PATH_KEEP most valuable routes, best first
                long long cval = 0;
                for (size_t i = 1; i < r.size(); ++i) cval += std::llround(rewardValue(rewardIdsAt(r[i].a3, r[i].a4)) * 100.0);
                if (best.Wants(cval)) best.Push(cval, makeChain(r));
                return true;
            }
            if ((int)out.size() >= resultCap) { truncated = true; return false; }
            out.push_back(makeChain(r));
            return true;
        });
        if (in.search && !in.append) m_searchProgress.store((int)rq.next.size());
        if (in.bestValue)
            for (auto& vc : best.TakeSorted()) out.push_back(std::move(vc.second));
        if (outIds)
            for (const auto& ch : out) for (const auto& nd : ch) for (const auto& id : nd.rewardIds) if (!id.empty()) outIds->insert(id);
        if (cutAtEdge) *cutAtEdge = st.cutAtEdge;
        m_lastExplored.store(st.explored, std::memory_order_relaxed);
        m_lastEmitted.store((int)out.size(), std::memory_order_relaxed);
        if (truncated)
            ctx()->Log.Info(in.search ? "[Foretold] search results truncated at cap" : "[Foretold] chain list truncated at cap");
        if (in.search) {   // diagnostic: compare against the OB scan log (same conn/starts => list must be a superset)
            char lg[224];
            std::snprintf(lg, sizeof(lg), "[Foretold] %s: conn=%d starts=%d purple=%d picked=%d explored=%d routes=%d emitted=%d cut=%d",
                          in.bestValue ? "bestpath" : "search", (int)in.conn.size(), (int)rq.next.size(),
                          (int)in.purple.size(), (int)in.prefix.size(), st.explored, st.routes, (int)out.size(), st.cutAtEdge);
            ctx()->Log.Info(lg);
        }
    }

    // Enumerate every COMPLETE route (length = pathCap) from the loaded purple starts, honoring the
    // SAME edge graph + exclusions + impassable-map rules as BuildChains, and collect the distinct
    // reward ids that land on a realizable (depth a3, neighbour-rank a4) cell. This is the route-
    // DEPENDENT obtainable set: every id here has a findable "Path" by construction. Limited to
    // currently-loaded maps (connTable is viewport-dependent) — the list grows as the line loads.
    void CollectRoutableRewardIds(const WorkerInput& in,
                                  const std::vector<std::vector<FR::Reward>>& table,
                                  bool tableOk, std::vector<std::string>& out, bool& aborted) {
        out.clear(); aborted = false;
        if (!tableOk || in.pathCap < 2 || in.pathCap > 60) return;
        NameLookup nameOf{ in, m_core, {} };

        const int D = in.pathCap;                  // chain length (START + D-1 reward maps)
        const int R = FR::A4_MAX + 1;              // neighbour ranks 0..A4_MAX
        std::vector<uint8_t> cellSeen((size_t)D * R, 0);     // realizable (depth a3, rank a4)
        auto seen = [&](int a3, int a4) -> uint8_t& { return cellSeen[(size_t)a3 * R + a4]; };
        int unseenAtDepth[64] = { 0 };
        for (int d = 1; d < D; ++d) unseenAtDepth[d] = R;
        auto anyUnseenDeeper = [&](int from) -> bool {
            for (int d = from; d < D; ++d) if (unseenAtDepth[d] > 0) return true;
            return false;
        };

        std::vector<FR::Grid> path;
        std::vector<int> ranks;                    // rank chosen at each depth (ranks[0] = START, unused)
        int explored = 0; bool stop = false; bool budget = false;
        const auto t0 = std::chrono::steady_clock::now();

        std::function<void()> dfs = [&]() {
            if (stop) return;
            if (++explored >= OB_EXPLORE_CAP) { stop = true; return; }
            if ((explored & 0xFFF) == 0 && m_routeWaiting.load(std::memory_order_relaxed)) { aborted = true; stop = true; return; }  // yield to a user route job
            if ((int)path.size() >= D) {           // complete chain -> confirm its (depth,rank) cells
                for (int i = 1; i < D; ++i) {
                    uint8_t& s = seen(i, ranks[i]);
                    if (!s) { s = 1; if (unseenAtDepth[i] > 0) --unseenAtDepth[i]; }
                }
                return;
            }
            auto cit = in.conn.find(FR::GridKey(path.back()));
            if (cit == in.conn.end()) return;      // dead end -> incomplete, drop
            std::vector<FR::Grid> sorted = FR::Core::SortedNeighbors(cit->second, path);
            int a3 = (int)path.size();
            for (int r = 0; r < (int)sorted.size() && r <= FR::A4_MAX; ++r) {
                if (seen(a3, r) && !anyUnseenDeeper(a3 + 1)) continue;   // prune: nothing new down this branch
                uint64_t ck = FR::GridKey(sorted[r]);
                if (!StepAllowed(in, nameOf, ck)) continue;   // the same step rule as BuildChains
                path.push_back(sorted[r]); ranks.push_back(r);
                dfs();
                path.pop_back(); ranks.pop_back();
                if (stop) return;
            }
        };

        // Explore EVERY start within the budget — parity with Search. (No convergence cut-off: it
        // could stop before a LATER start's cell was confirmed, e.g. the Very Rare Unique cell, which
        // is exactly the "Search finds it but the table doesn't" bug.)
        for (size_t si = 0; si < in.starts.size() && !stop; ++si) {
            uint64_t s = in.starts[si];
            if (NameExcludedIn(nameOf(s), in.exclExact, in.exclContains)) continue;
            path.assign(1, FromKey(s)); ranks.assign(1, 0);
            dfs();
            if (aborted) break;                    // a user route job is waiting -> yield (result is partial)
            auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            if (el > OB_BUDGET_MS) { stop = true; budget = true; }
            if (!anyUnseenDeeper(1)) break;        // every (depth,rank) cell confirmed -> done early
        }

        // realizable cells -> distinct reward ids
        std::unordered_set<std::string> idset;
        for (int a3 = 1; a3 < D && a3 < (int)table.size(); ++a3)
            for (int a4 = 0; a4 <= FR::A4_MAX; ++a4)
                if (seen(a3, a4))
                    for (const auto& id : table[a3][a4].mods)
                        if (!id.empty() && idset.insert(id).second) out.push_back(id);

        const char* reason = aborted ? "YIELD" : (explored >= OB_EXPLORE_CAP) ? "CAP" : budget ? "BUDGET" : "done";
        char lg[192];
        std::snprintf(lg, sizeof(lg), "[Foretold] OB scan: conn=%d starts=%d purple=%d explored=%d rewards=%d stop=%s",
                      (int)in.conn.size(), (int)in.starts.size(), (int)in.purple.size(), explored, (int)out.size(), reason);
        ctx()->Log.Info(lg);
    }

    // ---------- drawing ----------
    void DrawBox(const ImVec2& at, const std::vector<std::string>& lines, ImU32 titleCol) {
        if (lines.empty()) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        float pad = 6.0f, lh = ImGui::GetTextLineHeight() + 3.0f, w = 0;
        for (const auto& l : lines) w = (std::max)(w, ImGui::CalcTextSize(l.c_str()).x);
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        float boxW = w + pad * 2, boxH = lines.size() * lh + pad * 2;
        ImVec2 p0(at.x + 12, at.y - boxH - 16);      // above the cursor so it never covers the text
        if (p0.y < 4) p0.y = at.y + 20;              // flip below only if no room above
        if (p0.x + boxW > disp.x) p0.x = disp.x - boxW - 4;
        if (p0.x < 4) p0.x = 4;
        ImVec2 p1(p0.x + boxW, p0.y + boxH);
        dl->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, 225), 4.0f);
        dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 60), 4.0f);
        float y = p0.y + pad;
        for (size_t i = 0; i < lines.size(); ++i) {
            dl->AddText(ImVec2(p0.x + pad, y), i == 0 ? titleCol : IM_COL32(210, 220, 235, 255), lines[i].c_str());
            y += lh;
        }
    }

    void DrawHighlightRing(uint64_t grid, ImU32 col) {
        float x, y, w, h;
        if (!RawRect(grid, x, y, w, h)) return;          // fresh rect -> tracks during movement
        ImVec2 c(x + w * 0.5f, y + h * 0.5f);
        float rad = (std::max)(14.0f, (std::max)(w, h) * 0.6f);
        ImGui::GetForegroundDrawList()->AddCircle(c, rad, col, 0, 2.5f, ImDrawFlags_StrokeCenter);
    }

    void DrawChip(ImDrawList* dl, ImVec2 anchorBottomCenter, const std::string& text, bool start) {
        ImVec2 sz = ImGui::CalcTextSize(text.c_str());
        float pad = 3.0f;
        ImVec2 p0(anchorBottomCenter.x - sz.x * 0.5f - pad, anchorBottomCenter.y - sz.y - pad * 2);
        ImVec2 p1(anchorBottomCenter.x + sz.x * 0.5f + pad, anchorBottomCenter.y);
        dl->AddRectFilled(p0, p1, start ? IM_COL32(15, 55, 75, 235) : IM_COL32(25, 25, 30, 235), 3.0f);
        dl->AddRect(p0, p1, IM_COL32(255, 255, 255, 45), 3.0f);
        dl->AddText(ImVec2(anchorBottomCenter.x - sz.x * 0.5f, p0.y + pad),
                    start ? IM_COL32(120, 230, 255, 255) : IM_COL32(255, 225, 140, 255), text.c_str());
    }

    // Vertical stack of color-attributed reward chips above a node (border+text = path color).
    void DrawStackedChips(ImDrawList* dl, ImVec2 nodeCenter, const std::vector<VarLbl>& labels) {
        int n = (int)labels.size();
        int shown = (std::min)(n, MAX_STACK);
        float lh = ImGui::GetTextLineHeight() + 4.0f;
        int   extra  = (n > shown) ? 1 : 0;              // the "+K more" line
        float totalH = (shown + extra) * lh;
        float y = nodeCenter.y - 14.0f - totalH;         // prefer stacking above the node
        if (y < 2.0f) y = nodeCenter.y + 14.0f;          // no room above -> flip below the node
        for (int i = 0; i < shown; ++i) {
            const VarLbl& L = labels[i];
            const char* txt = L.reward.c_str();
            ImVec2 ts = ImGui::CalcTextSize(txt);
            ImVec2 q0(nodeCenter.x - ts.x * 0.5f - 4, y);
            ImVec2 q1(nodeCenter.x + ts.x * 0.5f + 4, y + lh - 2);
            dl->AddRectFilled(q0, q1, IM_COL32(20, 20, 25, 235), 3.0f);
            dl->AddRect(q0, q1, L.col, 3.0f, 2.0f, ImDrawFlags_StrokeCenter);
            dl->AddText(ImVec2(nodeCenter.x - ts.x * 0.5f, y + 1), L.col, txt);
            y += lh;
        }
        if (n > shown) {
            const std::string b = TrF("chips_more", { { "count", std::to_string(n - shown) } });
            ImVec2 ts = ImGui::CalcTextSize(b.c_str());
            dl->AddText(ImVec2(nodeCenter.x - ts.x * 0.5f, y + 1), IM_COL32(200, 200, 200, 255), b.c_str());
        }
    }

    void HandleHover() {
        ImVec2 mp = CursorClient();

        bool ctrl = (::GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt  = (::GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
        bool combo = ctrl && alt;
        bool comboEdge = combo && !m_comboPrev; m_comboPrev = combo;
        bool esc = (::GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        bool escEdge = esc && !m_escPrev; m_escPrev = esc;

        uint64_t hov = m_rectsFresh ? HoveredNode(mp) : 0;

        if (m_debug) {
            const char* st = m_lockState == LockState::Idle ? "idle"
                           : m_lockState == LockState::Computing ? "computing" : "ready";
            char dbg[192];
            std::snprintf(dbg, sizeof(dbg), "FR: state=%s fresh=%d rects=%d revA=%d chains=%d sel=%d seed=%08X",
                          st, m_rectsFresh ? 1 : 0, (int)m_rectByGrid.size(), (int)m_core.Snap().revealedA.size(),
                          (int)m_chains.size(), (int)m_selectedChains.size(), m_core.Snap().lineSeed);
            ImGui::GetForegroundDrawList()->AddText(ImVec2(12, 36), IM_COL32(255, 240, 120, 255), dbg);
            if (hov) {                                   // coords of the hovered map, fixed top-left (cursor never covers it)
                const auto& snap = m_core.Snap();
                auto it = snap.byGrid.find(hov);
                uint32_t mk = (it != snap.byGrid.end()) ? it->second->marker : 0;
                FR::Grid g = FromKey(hov);
                char cb[128];
                std::snprintf(cb, sizeof(cb), "HOVER  (%d, %d)   mk=0x%X   type=%d   %s", g.x, g.y, mk, m_core.MapType(hov),
                              snap.revealedA.count(hov) ? "PURPLE" : "not-purple");
                ImDrawList* fdl = ImGui::GetForegroundDrawList();
                ImVec2 ts = ImGui::CalcTextSize(cb);
                ImVec2 p(12.0f, 58.0f);
                fdl->AddRectFilled(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 7, p.y + ts.y + 3), IM_COL32(0, 0, 0, 230), 4.0f);
                fdl->AddRect(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 7, p.y + ts.y + 3), IM_COL32(255, 255, 255, 90), 4.0f);
                fdl->AddText(p, IM_COL32(255, 255, 255, 255), cb);
            }
        }

        // Esc unlocks any active display (lock or search). Works while the atlas moves.
        if (m_lockState != LockState::Idle && escEdge) { Unlock(); return; }

        // Hover interaction is ALWAYS available, regardless of lock/search display state.
        // (Previously gated on lockState==Idle, which made hover die after a Search.)
        if (ImGui::GetIO().WantCaptureMouse) return;   // cursor over an ImGui window -> don't lock a map under it
        // The overlay gets no mouse position while the cursor is over one of POEFixer's own
        // windows lying over the game (the separate menu window, an out-of-game info window
        // such as this plugin's): no map under them highlights or locks.
        if (!ImGui::IsMousePosValid()) return;
        if (!m_rectsFresh) {                     // node positions still settling -> wait indicator
            int d = (int)(ImGui::GetTime() * 3) % 4;
            DrawBox(mp, { TrF("hover_loading", { { "dots", std::string(static_cast<size_t>(d), '.') } }) }, IM_COL32(255, 220, 120, 255));
            return;
        }
        // Keep the locked-start ring visible while a single START is locked (not for search results).
        if (m_lockState == LockState::Ready && !m_isSearchResult && m_lockedStart)
            DrawHighlightRing(m_lockedStart, IM_COL32(190, 130, 255, 220));
        if (!hov) return;
        if (IsEligible(hov)) {                   // only purple (selVecA) Rite reward maps can start a path
            DrawHighlightRing(hov, IM_COL32(190, 130, 255, 255));
            const char* hint = m_core.Snap().selectedB.empty() ? Tr("hover_lock_hint") : Tr("hover_lock_next_hint");
            DrawBox(mp, { NameOf(FromKey(hov)), hint }, IM_COL32(190, 130, 255, 255));
            if (comboEdge && m_core.Snap().lineSeed != 0) StartLock(hov);   // replaces the panel with this start
        }
    }

    void DrawChainRow(int shownPos) {
        int ci = m_shownIdx[shownPos];
        const Chain& ch = m_chains[ci];
        // pre-click selection rank (index in m_selectedChains, or -1)
        int selRank = -1;
        for (int k = 0; k < (int)m_selectedChains.size(); ++k) if (m_selectedChains[k] == ci) { selRank = k; break; }

        float rowH = ImGui::GetTextLineHeight() * 2.0f + 6.0f;
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::PushID(ci);
        if (ImGui::Selectable("##row", selRank >= 0, ImGuiSelectableFlags_None, ImVec2(0, rowH))) {
            ImGuiIO& io = ImGui::GetIO();
            if (io.KeyShift && m_selAnchor >= 0) {                       // range add
                int a = (std::min)(m_selAnchor, shownPos), b = (std::max)(m_selAnchor, shownPos);
                for (int p = a; p <= b && p < (int)m_shownIdx.size(); ++p) {
                    int cc = m_shownIdx[p];
                    if (std::find(m_selectedChains.begin(), m_selectedChains.end(), cc) == m_selectedChains.end())
                        m_selectedChains.push_back(cc);
                }
            } else if (io.KeyCtrl) {                                     // toggle one
                auto it = std::find(m_selectedChains.begin(), m_selectedChains.end(), ci);
                if (it != m_selectedChains.end()) m_selectedChains.erase(it);
                else m_selectedChains.push_back(ci);
                m_selAnchor = shownPos;
            } else {                                                     // select only this
                m_selectedChains.assign(1, ci);
                m_selAnchor = shownPos;
            }
        }
        ImGui::PopID();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float textX = p0.x + 4;
        if (selRank >= 0) {
            // swatch = the color this chain is actually drawn with:
            // sole selection -> the rich-route yellow; otherwise its palette color.
            ImU32 sc = (m_selectedChains.size() == 1) ? IM_COL32(255, 210, 90, 255)
                                                      : kPalette[selRank % PALETTE_N];
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 13, p0.y + 13), sc, 2.0f);
            textX = p0.x + 18;
        }
        // A route that no longer starts with the maps the player picked in the game is dimmed.
        const bool follows = ChainFollowsPicks(ch);
        std::string route; for (size_t i = 0; i < ch.size(); ++i) { if (i) route += "  >  "; route += ch[i].name; }
        // total route value (sum of all reward values) so the user sees the route's total profit
        double cvChaos = 0.0; bool hasPotential = false;
        for (size_t i = 1; i < ch.size(); ++i) { cvChaos += ch[i].value; if (ch[i].potential) hasPotential = true; }
        if (cvChaos > 0.0) {
            float div = ctx()->Prices.GetRates().divineInChaos;
            float tv = (m_poolCurrency == PriceApi::DisplayCurrency::Divine) ? (float)(cvChaos / (div > 0 ? div : 1.0f)) : (float)cvChaos;
            route += "    | " + TrF("chain_total", { { "value", PriceApi::FormatPrice(tv, m_poolCurrency) } });
            if (hasPotential) route += std::string(" ") + Tr("chain_incl_potential");
        }
        dl->AddText(ImVec2(textX, p0.y + 2), follows ? IM_COL32(235, 235, 245, 255) : IM_COL32(120, 120, 130, 255), route.c_str());
        // Reward line: colour each reward by the priority of the search term it matches (term[0] =
        // most important -> hottest colour). Non-matching / beyond-12 rewards use the default colour.
        float rx = textX + 14, ry = p0.y + 2 + ImGui::GetTextLineHeight() + 2;
        for (size_t i = 1; i < ch.size(); ++i) {
            if (i > 1) { const char* sep = "  -  "; dl->AddText(ImVec2(rx, ry), IM_COL32(120, 120, 130, 255), sep); rx += ImGui::CalcTextSize(sep).x; }
            std::string r = ch[i].reward.empty() ? std::string(Tr("chain_none")) : ch[i].reward;
            dl->AddText(ImVec2(rx, ry), follows ? RewardColour(ch[i]) : IM_COL32(110, 110, 120, 255), r.c_str());
            rx += ImGui::CalcTextSize(r.c_str()).x;
        }
    }

    // Whether the maps picked in the game so far (selVecB) are the route's first maps.
    bool ChainFollowsPicks(const Chain& ch) const {
        const auto& picked = m_core.Snap().selectedB;
        if (picked.size() > ch.size()) return false;
        for (size_t i = 0; i < picked.size(); ++i) if (ch[i].grid != FR::GridKey(picked[i])) return false;
        return true;
    }

    // A chain's reward labels in the program language (drawing thread only: PollResult, and DrawUI
    // when the language changes).
    static void LabelChain(Chain& ch) {
        for (auto& nd : ch) {
            nd.reward.clear();
            for (const auto& id : nd.rewardIds) { if (!nd.reward.empty()) nd.reward += " + "; nd.reward += RewardText(id); }
        }
    }
    // The catalog rewards each search term matches (drawing thread): its label in the program
    // language or its English label holds the term. The worker matches a chain by these ids, never
    // by a text, and the result list ranks and colours by them.
    static FR::SearchMatch MatchSearch(std::vector<std::string> terms) {
        return FR::MatchRewardsWithEnglish(std::move(terms),
                                           [](const std::string& id) { return RewardText(id); }, kPluginLangEn);
    }

    static std::string ChainKey(const Chain& ch) {
        std::string k; char b[24];
        for (const auto& nd : ch) { std::snprintf(b, sizeof(b), "%llu;", (unsigned long long)nd.grid); k += b; }
        return k;
    }

    // The list filter `f` (folded) in a map name, a reward label in the program language or a
    // reward's English label.
    bool ChainMatches(const Chain& ch, const std::string& f) {
        for (const auto& nd : ch) {
            if (Folded(nd.name).find(f) != std::string::npos) return true;
            if (Folded(nd.reward).find(f) != std::string::npos) return true;
            for (const auto& id : nd.rewardIds)
                if (FoldedEnglishLabel(id).find(f) != std::string::npos) return true;
        }
        return false;
    }

    // --- search-result priority (term[0] = most important), by the ids recorded at search time ---
    static constexpr int kNoPriority = FR::kNoPriority;
    // Lowest search-term index matching one of a step's rewards (0 = most important); kNoPriority if none.
    int NodePriorityIdx(const ChainNode& nd) const { return FR::RewardsPriority(m_searchMatch, nd.rewardIds); }
    // Best (lowest) priority across all of a chain's rewards — used to order the result list.
    int ChainPriorityIdx(const Chain& ch) const {
        int best = kNoPriority;
        for (size_t i = 1; i < ch.size(); ++i) { int p = NodePriorityIdx(ch[i]); if (p < best) best = p; }
        return best;
    }
    // Colour for a step's rewards: the priority term's palette colour (first 12) or the default blue.
    ImU32 RewardColour(const ChainNode& nd) const {
        int p = NodePriorityIdx(nd);
        return (p < kPriorityCount) ? kPriorityPalette[p] : kRewardDefaultCol;
    }

    // Rebuild m_shownIdx (filtered chain indices) only when the chain list or the
    // filter text changed. Cheap no-op otherwise — safe to call every frame.
    void EnsureShownIdx() {
        std::string f = FR::FoldCase(m_filter);
        if (!m_shownDirty && f == m_shownFilter) return;
        m_shownIdx.clear();
        m_shownIdx.reserve(m_chains.size());
        if (m_searchMatch.terms.empty()) {
            // lock mode (no search terms): keep DFS order
            for (int i = 0; i < (int)m_chains.size(); ++i)
                if (f.empty() || ChainMatches(m_chains[i], f)) m_shownIdx.push_back(i);
        } else {
            // search mode: show chains matching the FIRST-listed term (term[0] = most important)
            // first, then term[1], etc. Stable within a tier -> preserves DFS order. Priority is
            // computed once per chain here (not in the comparator).
            std::vector<std::pair<int, int>> ord;   // {priority, chainIdx}
            ord.reserve(m_chains.size());
            for (int i = 0; i < (int)m_chains.size(); ++i)
                if (f.empty() || ChainMatches(m_chains[i], f)) ord.push_back({ ChainPriorityIdx(m_chains[i]), i });
            std::stable_sort(ord.begin(), ord.end(),
                             [](const std::pair<int, int>& a, const std::pair<int, int>& b) { return a.first < b.first; });
            for (const auto& p : ord) m_shownIdx.push_back(p.second);
        }
        m_shownFilter = f;
        m_shownDirty  = false;
        m_selAnchor = -1;   // positions are invalid after a rebuild; next Shift-click re-anchors
    }

    // ---------- reward picker (autocomplete + browse; both feed the comma-separated search box) ----------
    // Push picked text into the search box. ImGui keeps its OWN edit buffer while an InputText is
    // active, so a plain write to m_searchBuf from a click below the (still-focused) box is
    // discarded when the box deactivates. Re-assert the value for a few frames after the InputText
    // submits (see DrawWindow) to defeat that clobber.
    void SetSearchText(const std::string& s) {
        FR::CopyUtf8(s, m_searchBuf, sizeof(m_searchBuf));   // cut on a character, never inside one
        m_pendingSearch = m_searchBuf; m_pendingFrames = 3;
        SaveSearch();
    }
    // Replace the term being typed (text after the last comma) with `label`.
    void ReplaceActiveTerm(const std::string& label) {
        std::string s = m_searchBuf;
        size_t c = s.find_last_of(',');
        std::string out = (c == std::string::npos) ? std::string() : s.substr(0, c + 1);
        if (!out.empty()) out += " ";
        out += label;
        SetSearchText(out);
    }
    // Append `label` as a new term (no-op if already present).
    void AppendSearchTerm(const std::string& label) {
        std::string s = Trim(m_searchBuf);
        if (FR::FoldCase(s).find(FR::FoldCase(label)) != std::string::npos) return;   // already in the box
        if (!s.empty()) s += (s.back() == ',') ? " " : ", ";
        s += label;
        SetSearchText(s);
    }

    // Live autocomplete: match the term after the last comma against all reward labels/ids.
    void DrawRewardAutocomplete(bool inputActive, float width) {
        if (!inputActive) return;
        std::string s = m_searchBuf;
        size_t c = s.find_last_of(',');
        std::string term = FR::FoldCase(Trim(c == std::string::npos ? s : s.substr(c + 1)));
        if (term.empty()) return;
        std::vector<std::pair<const FR::RewardDef*, std::string>> hits;   // reward, its shown label
        for (const auto& d : FR::AllRewards()) {
            std::string label = RewardText(d.id);
            // match the shown label or the English one (as the search does), not the internal id
            if (Folded(label).find(term) != std::string::npos || FoldedEnglishLabel(d.id).find(term) != std::string::npos) {
                hits.emplace_back(&d, std::move(label));
                if (hits.size() >= 8) break;
            }
        }
        if (hits.empty()) return;
        float h = hits.size() * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y * 2.0f;
        ImGui::BeginChild("##fr_autocomplete", ImVec2(width, h), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        for (const auto& [d, label] : hits) {
            ImGui::PushID(d->id);
            if (ImGui::Selectable((label + "###pick").c_str())) ReplaceActiveTerm(label);
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    // Browse panel: full reward list grouped by section, own filter; click + to append a term.
    void DrawRewardBrowser() {
        if (!m_showBrowse) return;
        ImGui::BeginChild("##fr_browser", ImVec2(0, 220), true);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##fr_browse_filter", Tr("browse_filter_hint"), m_browseFilter, sizeof(m_browseFilter));
        std::string bf = FR::FoldCase(Trim(m_browseFilter));
        std::string curGroup;
        for (const auto& d : FR::AllRewards()) {
            const std::string label = RewardText(d.id);
            if (!bf.empty() && Folded(label).find(bf) == std::string::npos &&   // the shown label or the English one
                FoldedEnglishLabel(d.id).find(bf) == std::string::npos)
                continue;
            if (curGroup != d.group) { curGroup = d.group; ImGui::SeparatorText(GroupText(d.group).c_str()); }
            ImGui::PushID(d.id);
            if (ImGui::SmallButton("+")) AppendSearchTerm(label);
            ImGui::SameLine();
            ImGui::TextUnformatted(label.c_str());
            ImGui::PopID();
        }
        ImGui::EndChild();
    }

    void DrawPricesTab() {
        ImGui::TextWrapped("%s", Tr("prices_note"));
        ImGui::Separator();

        auto st = ctx()->Prices.GetStatus();
        Show(TrF("prices_status", { { "status", st.loaded ? Tr("prices_loaded") : Tr("prices_loading") } }));
        Show(TrF("prices_items", { { "count", std::to_string(st.totalItems) } }));
        ImGui::TextWrapped("%s", TrF("prices_rates", { { "divine", Num("%.0f", st.divineInChaos) },
                                                       { "exalted", Num("%.1f", st.exaltedInChaos) } }).c_str());

        ImGui::Separator();
        DrawPoolSection();   // full theoretical pool (moved here from the main window)
    }

    static ImU32 PoolGroupColor(const std::string& group) {
        if (group == "Unique")        return IM_COL32(255, 200, 90, 255);   // gold
        if (group == "Omen")          return IM_COL32(200, 130, 255, 255);  // purple
        if (group == "Currency")      return IM_COL32(240, 225, 120, 255);  // yellow
        if (group == "Crafting")      return IM_COL32(120, 210, 255, 255);  // cyan
        if (group == "Proliferation") return IM_COL32(150, 165, 180, 255);  // gray-blue
        return IM_COL32(210, 210, 220, 255);
    }

    // Render the "Value" table cell for a pool/atlas row: a real price, an amber "~N div" POTENTIAL
    // placeholder (Very Rare Unique — random unique, can't be priced), or "-" when truly unpriced.
    void DrawValueCell(const FR::PoolRow& r, float divInChaos) {
        if (r.priced || r.potential) {
            float v = (m_poolCurrency == PriceApi::DisplayCurrency::Divine)
                    ? (float)(r.chaos / (divInChaos > 0 ? divInChaos : 1.0f))
                    : (float)r.chaos;
            std::string s = PriceApi::FormatPrice(v, m_poolCurrency);
            if (r.potential) {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "~%s", s.c_str());
                Tip(TrF("pool_potential_tip", { { "reward", RewardText("RitualRiteContainsVeryRareUnique") },
                                                 { "divine", Num("%g", FR::kVeryRareUniquePotentialDivine) } }).c_str());
            } else {
                ImGui::TextUnformatted(s.c_str());
            }
        } else {
            ImGui::TextDisabled("-");
        }
    }

    // Rebuild m_poolView when the line changed or prices just finished loading. Cheap
    // (one bulk v57 read + 64-row join + sort); cached so the table render is a plain draw.
    void RefreshPoolView() {
        const auto& snap = m_core.Snap();
        bool loaded = ctx()->Prices.GetStatus().loaded;
        if (snap.lineSeed == m_poolSeed && loaded == m_poolBuiltLoaded) return;
        std::vector<FR::PoolEntry> entries;
        if (snap.lineSeed != 0 && m_core.ComputePool(snap.lineSeed, entries)) {
            auto look = [this](const std::string& n) { return (double)ctx()->Prices.LookupPrice(n).chaos; };
            m_poolView = FR::BuildPoolView(entries, look, ctx()->Prices.GetRates().divineInChaos);
            if (!loaded)   // prices not in yet -> show by chance until they load
                std::stable_sort(m_poolView.begin(), m_poolView.end(),
                    [](const FR::PoolRow& a, const FR::PoolRow& b) { return a.probability > b.probability; });
        } else {
            m_poolView.clear();
        }
        m_poolSeed = snap.lineSeed;
        m_poolBuiltLoaded = loaded;
    }

    void DrawPoolSection() {
        const auto& snap = m_core.Snap();
        if (snap.lineSeed == 0) return;
        RefreshPoolView();

        const std::string hdr = TrF("pool_header", { { "count", std::to_string(m_poolView.size()) } }) + "###fr_pool_hdr";
        if (!ImGui::CollapsingHeader(hdr.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;

        bool loaded = ctx()->Prices.GetStatus().loaded;
        ImGui::TextDisabled("%s", TrF("pool_prices", { { "status", loaded ? Tr("prices_loaded") : Tr("prices_loading") } }).c_str());
        ImGui::SameLine();
        const std::string curLbl = std::string((m_poolCurrency == PriceApi::DisplayCurrency::Divine)
            ? Tr("currency_divine") : Tr("currency_chaos")) + "###fr_pool_currency";
        if (ImGui::SmallButton(curLbl.c_str()))
            m_poolCurrency = (m_poolCurrency == PriceApi::DisplayCurrency::Divine)
                           ? PriceApi::DisplayCurrency::Chaos : PriceApi::DisplayCurrency::Divine;
        Tip(Tr("pool_toggle_currency"));

        float divInChaos = ctx()->Prices.GetRates().divineInChaos;
        ImGuiTableFlags tf = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
        if (ImGui::BeginTable("##fr_pool_tbl", 3, tf, ImVec2(0, 260))) {
            // Fixed columns at width 0 fit their translated header and cells (the table is not resizable).
            ImGui::TableSetupColumn(TrId("pool_col_reward"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(TrId("pool_col_value"),  ImGuiTableColumnFlags_WidthFixed, 0.0f);
            ImGui::TableSetupColumn(TrId("pool_col_chance"), ImGuiTableColumnFlags_WidthFixed, 0.0f);
            ImGui::TableHeadersRow();
            for (const auto& r : m_poolView) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const std::string label = r.labelKey.empty() ? r.fallbackLabel : std::string(Tr(r.labelKey.c_str()));
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(PoolGroupColor(r.group)), "%s", label.c_str());
                ImGui::TableNextColumn();
                DrawValueCell(r, divInChaos);
                ImGui::TableNextColumn();
                ImGui::Text("%.2f%%", r.probability * 100.0);
            }
            ImGui::EndTable();
        }
        if (!loaded)
            Note(Tr("pool_loading_note"));
    }

    // Rebuild m_atlasView: the deduped set of rewards obtainable by routing THIS line — every
    // distinct reward across g(a3,a4) for a3 in [1..pathCap], a4 in [0..4] (the reward table the
    // line's routes can yield). Depends only on lineSeed + v57, so it's stable as you pan/select
    // (it is the line's route-space, not the theoretical pool). Cached by (lineSeed, prices-loaded).
    void RefreshAtlasView() {
        const auto& snap = m_core.Snap();
        bool loaded = ctx()->Prices.GetStatus().loaded;
        if (!m_atlasDirty && snap.lineSeed == m_atlasSeed && loaded == m_atlasBuiltLoaded) return;
        m_atlasView.clear();
        // Source: the route-DEPENDENT obtainable set collected by the background scan
        // (StartObtainableScan -> CollectRoutableRewardIds). Every id is reachable by a real complete
        // route among currently-loaded maps, so its per-reward "Path" always finds chains. The list
        // grows as more of the line loads (zoom out / pan); see StartObtainableIfNeeded.
        if (snap.lineSeed != 0 && !m_routableIds.empty()) {
            std::vector<FR::PoolEntry> entries; entries.reserve(m_routableIds.size());
            for (const auto& id : m_routableIds) { FR::PoolEntry e; e.id = id; entries.push_back(std::move(e)); }
            auto look = [this](const std::string& n) { return (double)ctx()->Prices.LookupPrice(n).chaos; };
            m_atlasView = FR::BuildPoolView(entries, look, ctx()->Prices.GetRates().divineInChaos);   // tiered value sort
        }
        m_atlasSeed = snap.lineSeed;
        m_atlasBuiltLoaded = loaded;
        m_atlasDirty = false;
    }

    // The old "Atlas rewards - obtainable this line" table was removed (2026-06-17) — it could not be
    // kept reliably equal to the live Search over a viewport-dependent connTable. Replaced by a single
    // big, centered "Find best path" button; results show in the chains list below.
    void DrawFindBestPathBar() {
        const auto& snap = m_core.Snap();
        if (snap.lineSeed == 0) return;
        ImGui::Spacing();
        float avail = ImGui::GetContentRegionAvail().x;
        if (!ctx()->Prices.GetStatus().loaded) {   // best-path ranks by value -> needs prices; show a centered hint until ready
            const char* msg = Tr("bar_prices_loading");
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - ImGui::CalcTextSize(msg).x) * 0.5f);
            ImGui::TextDisabled("%s", msg);
            ImGui::Spacing();
            return;
        }
        float btnW = avail;
        if (avail > 240.0f) btnW = std::max(240.0f, avail * 0.6f);   // long, but not edge-to-edge on wide windows
        float btnH = ImGui::GetFrameHeight() * 1.3f;                 // prominent but not too tall
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - btnW) * 0.5f);   // centered
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);   // larger label
        bool go = ImGui::Button(TrId("bar_find_best_path"), ImVec2(btnW, btnH));
        ImGui::PopFont();
        if (go) StartSearch("", /*bestValue=*/true);                 // route(s) with the highest TOTAL reward value
        Tip(Tr("bar_find_best_path_tip"));
        ImGui::Spacing();
    }

    // The window is one of the host's informational windows (PluginInfoWindow.h): the
    // host places and sizes it, remembers its place and size in and out of the game,
    // and draws its gear menu (lock, Game overlay mode, reset position, close). Close
    // (gear or title-bar X) clears m_showWindow for the session, as the X always did
    // ("Show window" is not persisted). Every return below ends the window.
    void DrawWindow() {
        const auto& snap = m_core.Snap();
        PluginSDK::InfoWindowOptions o;
        o.id = "rewards";
        o.title = "Foretold Rewards";
        o.flags = 0;                               // resizable, as before
        o.defaultPos = ImVec2(60.0f, 60.0f);       // where ImGui placed it before
        o.defaultSize = ImVec2(640.0f, 560.0f);
        ImGui::SetNextWindowBgAlpha(m_windowAlpha);   // window transparency (opacity slider on the controls row)
        PluginSDK::InfoWindow window(ctx()->Overlay, o, &m_showWindow);
        if (window.Began()) m_windowDetached = window.Detached();
        if (!window) return;

        if (!snap.valid) { ImGui::TextColored(ImVec4(1, 0.7f, 0.2f, 1), "%s", Tr("window_no_atlas")); return; }
        if (snap.lineSeed == 0) { ImGui::TextDisabled("%s", Tr("window_no_line")); return; }

        { ScopedT _t(m_prof.windowFilter); EnsureShownIdx(); }

        // Single controls row: search input + Search + Clear + Live + Browse toggle, sized so all fit.
        ImGuiStyle& st = ImGui::GetStyle();
        const float alphaW = 64.0f;   // opacity slider width (reserved on the controls row)
        float reserve = ImGui::CalcTextSize(Tr("window_search")).x + ImGui::CalcTextSize(Tr("window_clear")).x
                      + (ImGui::GetFrameHeight() + ImGui::CalcTextSize(Tr("window_live")).x)   // Live checkbox
                      + ImGui::GetFrameHeight()                                     // Browse arrow button (square)
                      + alphaW                                                      // opacity slider
                      + st.FramePadding.x * 4 + st.ItemSpacing.x * 5 + st.ItemInnerSpacing.x + 12.0f;
        float inputW = ImGui::GetContentRegionAvail().x - reserve;
        if (inputW < ImGui::GetFontSize() * 10.0f) inputW = ImGui::GetFontSize() * 10.0f;
        ImGui::SetNextItemWidth(inputW);
        bool go = ImGui::InputTextWithHint("##fr_search", Tr("window_search_hint"), m_searchBuf, sizeof(m_searchBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        bool inputActive = ImGui::IsItemActive();   // gates the autocomplete dropdown below
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSearch();
        // Re-assert a just-picked reward into the box AFTER the InputText submitted, so ImGui's
        // internal edit buffer (kept while the box was focused) doesn't overwrite the pick.
        if (m_pendingFrames > 0) { FR::CopyUtf8(m_pendingSearch, m_searchBuf, sizeof(m_searchBuf)); --m_pendingFrames; }
        ImGui::SameLine();
        if ((ImGui::Button(TrId("window_search")) || go) && m_searchBuf[0]) StartSearch(m_searchBuf);
        ImGui::SameLine();
        if (ImGui::Button(TrId("window_clear"))) { m_searchBuf[0] = '\0'; if (m_lockState != LockState::Idle) Unlock(); }   // clear the search box (+ reset any active search/lock)
        ImGui::SameLine();
        ImGui::Checkbox(TrId("window_live"), &m_liveSearch);
        Tip(Tr("window_live_tip"));
        ImGui::SameLine();
        if (ImGui::ArrowButton("##fr_browse_toggle", m_showBrowse ? ImGuiDir_Up : ImGuiDir_Down)) m_showBrowse = !m_showBrowse;
        Tip(Tr("window_browse_tip"));
        ImGui::SameLine();
        int alphaPct = (int)(m_windowAlpha * 100.0f + 0.5f);
        ImGui::SetNextItemWidth(alphaW);
        if (ImGui::SliderInt("##fr_alpha", &alphaPct, 20, 100, "%d%%")) m_windowAlpha = (float)alphaPct / 100.0f;
        if (ImGui::IsItemDeactivatedAfterEdit()) SavePrefs();
        Tip(Tr("window_opacity_tip"));

        DrawRewardAutocomplete(inputActive, inputW);   // live dropdown under the box while typing
        DrawRewardBrowser();                            // full grouped list (toggled by the arrow)
        ImGui::Separator();
        DrawFindBestPathBar();                          // big centered "Find best path" (replaced the obtainable table)
        ImGui::Separator();

        if (m_lockState == LockState::Idle) {
            ImGui::TextDisabled("%s", Tr("window_idle_hint"));
            ImGui::Text("seed=%08X  pathCap=%d  rects=%d", snap.lineSeed, snap.pathCap, (int)m_rectByGrid.size());
            return;
        }
        if (m_lockState == LockState::Computing) {
            int dots = (int)(ImGui::GetTime() * 3) % 4;
            if (m_isSearchResult) {
                int done = m_searchProgress.load(), tot = m_searchTotal.load();
                Show(TrF("window_searching", { { "dots", std::string(static_cast<size_t>(dots), '.') },
                                               { "done", std::to_string(done) }, { "total", std::to_string(tot) } }));
                ImGui::ProgressBar(tot > 0 ? (float)done / (float)tot : 0.0f, ImVec2(-1, 0));
                ImGui::TextDisabled("%s", Tr("window_searching_note"));
            } else {
                Show(TrF("window_computing", { { "dots", std::string(static_cast<size_t>(dots), '.') } }));
                ImGui::TextDisabled("%s", Tr("window_computing_note"));
            }
            return;
        }

        if (m_isSearchResult) {
            Show(TrF("window_found", { { "count", std::to_string(m_chains.size()) },
                                       { "terms", m_searchBestValue ? std::string(Tr("window_most_valuable_path")) : m_searchTermsDisplay } }));
            if (m_liveSearch && m_appendPending) { ImGui::SameLine(); ImGui::TextDisabled("%s", Tr("window_scanning_new")); }
        }
        else if (!m_planPrefix.empty())   // after in-game picks a lock is the next pick, the START is the first pick
            Show(TrF("window_next_pick", { { "map", NameOf(FromKey(m_lockedStart)) } }));
        else
            Show(TrF("window_start", { { "map", NameOf(FromKey(m_lockedStart)) } }));
        if (!m_planPrefix.empty())
            Note(TrF("window_planned_from_picks", { { "count", std::to_string(m_planPrefix.size()) } }).c_str());
        if (!SamePicks(m_planPrefix, snap.selectedB)) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(Tr("window_picks_changed"));
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
        }
        if (m_cutAtEdge > 0)
            Note(TrF("window_loaded_edge", { { "count", std::to_string(m_cutAtEdge) } }).c_str());
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", Tr("window_filter_hint"), m_filter, sizeof(m_filter));
        ImGui::Separator();

        ImGui::TextDisabled("%s", TrF("window_shown", { { "count", std::to_string(m_shownIdx.size()) } }).c_str());
        // EndChild after every BeginChild, also when it returned false (clipped / collapsed).
        if (ImGui::BeginChild("chains", ImVec2(0, 0), true)) {
            float rowH = ImGui::GetTextLineHeight() * 2.0f + 6.0f;
            ImGuiListClipper clip; clip.Begin((int)m_shownIdx.size(), rowH);
            while (clip.Step())
                for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                    DrawChainRow(row);
            clip.End();
        }
        ImGui::EndChild();
    }

    void DrawAllCoords() {   // debug: grid (x,y) over on-screen nodes (bounded per-frame for FPS)
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        int drawn = 0;
        for (const auto& kv : m_rectByGrid) {
            const Rect& r = kv.second;
            float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
            if (cx < 0 || cx > disp.x || cy < 0 || cy > disp.y) continue;   // actual screen only
            if (++drawn > MAX_COORD_LABELS) break;                          // bound per-frame cost
            FR::Grid g = FromKey(kv.first);
            char b[24]; std::snprintf(b, sizeof(b), "%d,%d", g.x, g.y);
            ImVec2 ts = ImGui::CalcTextSize(b);
            ImVec2 p(cx - ts.x * 0.5f, cy - ts.y * 0.5f);
            dl->AddRectFilled(ImVec2(p.x - 2, p.y - 1), ImVec2(p.x + ts.x + 2, p.y + ts.y + 1), IM_COL32(0, 0, 0, 190));
            dl->AddText(p, IM_COL32(170, 255, 170, 255), b);
        }
    }

    void DrawRoute(int ci) {
        if (ci < 0 || ci >= (int)m_chains.size()) return;
        const Chain& ch = m_chains[ci];
        if (ch.empty()) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;

        struct P { bool ok; ImVec2 c; };
        std::vector<P> pts; pts.reserve(ch.size());
        for (const auto& nd : ch) {
            float x, y, w, h;
            if (RawRect(nd.grid, x, y, w, h))            // fresh per node -> tracks during movement
                pts.push_back({ true, ImVec2(x + w * 0.5f, y + h * 0.5f) });
            else
                pts.push_back({ false, ImVec2() });
        }
        for (size_t i = 1; i < pts.size(); ++i)
            if (pts[i - 1].ok && pts[i].ok) dl->AddLine(pts[i - 1].c, pts[i].c, IM_COL32(255, 210, 90, 220), 2.5f);
        for (size_t i = 0; i < pts.size(); ++i) {
            if (!pts[i].ok) continue;
            bool start = (i == 0);
            dl->AddCircleFilled(pts[i].c, 7.0f, start ? IM_COL32(90, 220, 255, 255) : IM_COL32(255, 210, 90, 255));
            dl->AddCircle(pts[i].c, 9.0f, IM_COL32(0, 0, 0, 200), 0, 2.0f, ImDrawFlags_StrokeCenter);
            char num[8]; std::snprintf(num, sizeof(num), "%d", (int)i + 1);
            ImVec2 ns = ImGui::CalcTextSize(num);
            dl->AddText(ImVec2(pts[i].c.x - ns.x * 0.5f, pts[i].c.y - ns.y * 0.5f), IM_COL32(0, 0, 0, 255), num);
            const std::string lbl = start ? std::string(Tr("route_start")) : ch[i].reward;
            if (!lbl.empty()) DrawChip(dl, ImVec2(pts[i].c.x, pts[i].c.y - 12.0f), lbl, start);
        }
        // off-screen START guide (a searched chain may be anywhere on the line)
        bool startOnScreen = pts[0].ok && pts[0].c.x >= 0 && pts[0].c.x <= disp.x && pts[0].c.y >= 0 && pts[0].c.y <= disp.y;
        if (!startOnScreen) {
            ImVec2 ctr(disp.x * 0.5f, disp.y * 0.5f);
            if (pts[0].ok) {                                  // loaded but off-screen: guide line + edge marker
                dl->AddLine(ctr, pts[0].c, IM_COL32(90, 220, 255, 220), 2.0f);
                ImVec2 e = pts[0].c; const float m = 26.0f;
                e.x = std::clamp(e.x, m, disp.x - m); e.y = std::clamp(e.y, m, disp.y - m);
                dl->AddCircleFilled(e, 8.0f, IM_COL32(90, 220, 255, 255));
                DrawChip(dl, ImVec2(e.x, e.y - 10.0f), std::string(Tr("route_start")) + " >>", true);
            } else {                                          // not loaded: pan-to hint at screen centre
                FR::Grid g = FromKey(ch[0].grid);
                const std::string text = TrF("route_start_offscreen", { { "x", std::to_string(g.x) }, { "y", std::to_string(g.y) } });
                const char* b = text.c_str();
                ImVec2 ts = ImGui::CalcTextSize(b);
                ImVec2 p(ctr.x - ts.x * 0.5f, ctr.y - 44.0f);
                dl->AddRectFilled(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 5, p.y + ts.y + 3), IM_COL32(0, 0, 0, 215), 4.0f);
                dl->AddText(p, IM_COL32(120, 220, 255, 255), b);
            }
        }
    }

    void DrawAllVariants(const std::vector<int>& chains) {
        if (chains.empty()) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;

        std::map<uint64_t, std::vector<VarLbl>> perMap;   // grid -> per-path reward chips
        int offscreen = 0;

        for (int k = 0; k < (int)chains.size(); ++k) {
            if (chains[k] < 0 || chains[k] >= (int)m_chains.size()) continue;
            const Chain& ch = m_chains[chains[k]];
            if (ch.empty()) continue;
            ImU32 col = kPalette[k % PALETTE_N];
            float off = (k - ((int)chains.size() - 1) * 0.5f) * RIBBON_STEP;

            struct PT { bool ok; ImVec2 c; };
            std::vector<PT> pts; pts.reserve(ch.size());
            for (const auto& nd : ch) {
                float x, y, w, h;
                if (RawRect(nd.grid, x, y, w, h)) pts.push_back({ true, ImVec2(x + w * 0.5f, y + h * 0.5f) });
                else pts.push_back({ false, ImVec2() });
            }
            if (!pts[0].ok || pts[0].c.x < 0 || pts[0].c.x > disp.x || pts[0].c.y < 0 || pts[0].c.y > disp.y)
                ++offscreen;

            for (size_t i = 1; i < pts.size(); ++i) {
                if (!pts[i - 1].ok || !pts[i].ok) continue;
                ImVec2 a = pts[i - 1].c, b = pts[i].c;
                float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
                if (len > 0.001f) { float nx = -dy / len * off, ny = dx / len * off; a.x += nx; a.y += ny; b.x += nx; b.y += ny; }
                dl->AddLine(a, b, col, 2.5f);
            }
            for (size_t i = 0; i < pts.size(); ++i) {
                if (!pts[i].ok) continue;
                dl->AddCircleFilled(pts[i].c, 4.0f, col);
                if (i >= 1 && !ch[i].reward.empty()) perMap[ch[i].grid].push_back(VarLbl{ col, ch[i].reward }); // i>=1: skip START
            }
        }

        for (auto& kv : perMap) {
            float x, y, w, h;
            if (!RawRect(kv.first, x, y, w, h)) continue;
            float cx = x + w * 0.5f, cy = y + h * 0.5f;
            if (cx < -60 || cx > disp.x + 60 || cy < -60 || cy > disp.y + 60) continue;
            DrawStackedChips(dl, ImVec2(cx, cy), kv.second);
        }

        std::string hdr = TrF("variants_selected", { { "count", std::to_string(chains.size()) } });
        if (offscreen) hdr += std::string("  ") + Tr("variants_some_offscreen");
        dl->AddText(ImVec2(12, 86), IM_COL32(220, 220, 235, 255), hdr.c_str());
    }

    // ---------- members ----------
    FR::Core m_core;
    // ---- reward pool view (value-sorted, host-priced via ctx()->Prices) ----
    std::vector<FR::PoolRow> m_poolView;       // cached sorted rows for the current line
    uint32_t m_poolSeed = 0;                   // line the cache was built for
    bool     m_poolBuiltLoaded = false;        // price-loaded state the cache was built under
    std::vector<FR::PoolRow> m_atlasView;      // deduped rewards obtainable by routing this line (main window list)
    uint32_t m_atlasSeed = 0;                  // line the atlas-view cache was built for
    bool     m_atlasBuiltLoaded = false;       // price-loaded state the atlas-view cache was built under
    PriceApi::DisplayCurrency m_poolCurrency = PriceApi::DisplayCurrency::Divine;
    bool m_showWindow = true, m_hoverMode = true, m_debug = false, m_debugAllCoords = false;
    bool m_windowDetached = false;   // the window was drawn out of the game last frame (gear -> Game overlay mode off)
    float m_windowAlpha = 1.0f;   // Foretold Rewards window background opacity (slider; persisted to config/prefs.txt)
    int  m_throttleMs = 120;

    // perf instrumentation (Performance tab)
    Prof m_prof;
    int  m_csrThisFrame = 0;       // ComputeScreenRect calls accumulated this frame
    int  m_csrLastFrame = 0;       // snapshot of the above at end of last frame
    int  m_csrInLastRebuild = 0;   // CSR calls spent on the last full rect rebuild
    int  m_rebuildCount = 0;       // number of full rect rebuilds since reset
    std::atomic<int> m_lastExplored{ 0 }, m_lastEmitted{ 0 };
    std::atomic<bool> m_lastInjectFromCache{ false };

    FR::AtlasTransform m_xform;          // grid->screen affine; rebuilt on settle
    static constexpr double XFORM_MAX_RESIDUAL = 3.0;  // px; above this -> fall back to batch

    std::map<uint64_t, Rect> m_rectByGrid;
    bool m_rectsFresh = false;
    bool m_lastRebuildDebug = false;
    bool m_lastRebuildAllCoords = false;
    uint64_t m_refGrid = 0;
    ImVec2 m_lastRefPos{};
    std::chrono::steady_clock::time_point m_lastMove{};
    std::unordered_map<uint64_t, std::string> m_nameCache;

    LockState m_lockState = LockState::Idle;
    uint64_t  m_lockedStart = 0;
    uint32_t  m_lockedSeed = 0;
    bool      m_comboPrev = false, m_escPrev = false;
    std::vector<Chain> m_chains;
    std::vector<int> m_selectedChains;    // chain indices, selection order (drives overlay color)
    int              m_selAnchor = -1;    // filtered-list position of the last click (Shift range)
    char      m_filter[256] = { 0 };

    // variant overlay
    std::vector<int> m_shownIdx;          // cached filtered chain indices (into m_chains)
    bool m_shownDirty   = true;           // recompute m_shownIdx when chains change
    std::string m_shownFilter;            // folded filter the cache was built for
    std::unordered_map<std::string, std::string> m_foldCache;   // Folded(): text -> FR::FoldCase(text), drawing thread

    // exclusions config (loaded from / saved to config/*.txt next to the DLL)
    std::unordered_set<std::string> m_exclExact;
    std::vector<std::string>        m_exclContains;
    std::set<int>                   m_exclBiomes;
    bool m_exclLoaded = false;
    char m_exclAddBuf[64] = { 0 };

    // reward search (across all purple starts)
    bool m_isSearchResult = false;
    char m_searchBuf[512] = { 0 };
    bool m_showBrowse = false;          // reward Browse panel toggled open (arrow button)
    char m_browseFilter[64] = { 0 };    // filter text inside the Browse panel
    std::string m_pendingSearch;        // reward just picked from autocomplete/browse
    int m_pendingFrames = 0;            // frames left to re-assert it past ImGui's InputText buffer
    std::string m_searchTermsDisplay;               // the user's terms ("" for a best-value search)
    bool m_searchBestValue = false;                 // the result is "Find best path" (shown in the program language)
    uint64_t m_chainsRevision = 0;                  // I18n::Revision() the chain labels were made in
    std::atomic<int> m_searchProgress{ 0 };
    std::atomic<int> m_searchTotal{ 0 };
    bool m_liveSearch = true;                       // UI toggle (default on)
    bool m_searchSession = false;                   // a search is the active display
    FR::SearchMatch m_searchMatch;                  // the active search's folded terms (term[0]=most important) and the ids each matched, recorded at search time: result sort + colour, incremental scans
    std::unordered_set<uint64_t> m_searchedStarts;  // start grids already scanned this session
    std::unordered_set<std::string> m_chainKeys;    // dedup keys of stored chains
    bool m_appendPending = false;                   // an incremental append job is in flight

    // worker
    std::thread m_worker;
    std::atomic<int> m_workerFaults{ 0 };   // dropped (faulted) worker jobs; surfaced in the Performance tab
    std::mutex  m_jobMutex;
    std::condition_variable m_jobCv;
    bool m_jobPending = false, m_stop = false;
    WorkerInput m_job;
    uint64_t m_jobGen = 0;
    // background "obtainable list" scan — separate pending slot so it never clobbers a route job
    WorkerInput m_obJob;
    bool        m_obJobPending = false;
    uint64_t    m_obJobGen = 0;

    std::mutex m_resultMutex;
    std::vector<Chain> m_resultChains;
    uint64_t m_resultGen = 0;
    bool m_resultReady = false;
    bool m_resultAppend = false;                    // the in-flight result is an append (merge, not replace)
    std::unordered_set<std::string> m_resultRewardIds;  // reward ids in the emitted chains -> obtainable union
    int m_resultCut = 0;                            // branches the result's search cut at the loaded edge
    int m_cutAtEdge = 0;                            // ... of the shown result (drawing thread)
    std::vector<uint64_t> m_planPrefix;             // the player's picks (selVecB) the shown plan started from
    std::vector<std::string> m_obResultIds;         // routable reward ids produced by the obtainable scan
    uint64_t m_obResultGen = 0;
    bool m_obResultReady = false;
    bool m_obResultComplete = false;                // last obtainable result was a full scan (not yielded mid-way)
    std::vector<std::vector<FR::Reward>> m_tableCache;
    uint32_t m_tableCacheSeed = 0;
    bool m_tableCacheOk = false;

    std::atomic<uint64_t> m_curGen{ 0 };
    std::atomic<uint64_t> m_obGen{ 0 };             // generation for the obtainable list scan (independent of m_curGen)
    // obtainable-list render-side state (render thread only). The list is the UNION of every routable
    // reward confirmed since the atlas opened (monotonic), rebuilt as more of the line loads.
    std::vector<std::string> m_routableIds;         // accumulated route-reachable reward ids feeding m_atlasView
    std::unordered_set<std::string> m_routableSet;  // dedup guard for m_routableIds (same lifetime)
    uint32_t m_obSeed = 0;                          // line the routable set was built for
    bool m_obComputing = false;                     // an obtainable scan is in flight
    bool m_obScanDue = false;                       // a (re)scan is pending (connTable grew) -> "scanning..." hint
    bool m_atlasDirty = false;                      // routable set changed -> rebuild m_atlasView
    std::chrono::steady_clock::time_point m_lastObScan{};
    bool m_haveObTime = false;
    bool m_obWasValid = false;                      // last tick's Snap().valid (to detect atlas reopen)
    std::chrono::steady_clock::time_point m_obActiveSince{};   // max-wait baseline for the rescan debounce
    std::chrono::steady_clock::time_point m_obStableSince{};   // connTable-size stable-since (settle detection)
    int  m_obConnSize         = -1;                 // last-seen connTable size (settle detection)
    int  m_obScanConnMax      = 0;                  // largest connTable size a scan has covered (growth high-water)
    int  m_obScanConnInFlight = 0;                  // connTable size the in-flight scan covers -> high-water on done
    std::atomic<bool> m_routeWaiting{ false };      // a user route job is queued -> the obtainable scan should yield

    bool m_haveTime = false;
    std::chrono::steady_clock::time_point m_lastSnap{};
};

extern "C" PLUGIN_API Plugin* CreatePlugin() { return new ForetoldRewardsPlugin(); }
extern "C" PLUGIN_API void DestroyPlugin(Plugin* p) { delete p; }

// Plugin info: the host checks it before CreatePlugin; the publish tool reads it.
POEFIXER_PLUGIN_INFO(
    "ForetoldRewards",
    "Foretold Rewards",
    "1.0.8",
    "POEFixer",
    "Shows the priced rewards the Rite of the Nameless can offer on each atlas map, so you can plan your route before you run it.")
