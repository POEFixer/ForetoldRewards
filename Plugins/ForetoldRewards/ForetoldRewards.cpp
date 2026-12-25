// ForetoldRewards: plans routes for the foretold atlas rewards of the "Rite of the Nameless" (Head of the King).
//
// Three ways to a plan, each worked out on the one worker thread (FR_Jobs.h): Ctrl+Alt over an offered map (hover mode)
// locks it as the START, or as the next map after picks in the game; a reward search and Find best path plan from every
// offered map. The window lists the routes, and the selected ones are drawn on the live atlas. Esc (hover mode) or Clear
// drops the plan. Everything but the planning runs on the drawing thread.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <cmath>
#include <chrono>
#include <string>
#include <vector>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <thread>
#include <memory>
#include <atomic>
#include <filesystem>
#include <sstream>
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
#include "FR_Jobs.h"
#include "FR_Settings.h"
#include "FR_SpecialMaps.h"

using namespace PluginSDK;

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
// Texts follow the program language (PluginI18n.h, lang/<code>.json). The worker only stores reward ids; the drawing
// thread turns them into text (RewardText).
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
// A dimmed note, wrapped because a translation may be much longer than the English.
void Note(const char* text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", text);
    ImGui::PopTextWrapPos();
}
// A wrapped tooltip for the last item.
void Tip(const char* text) {
    if (!ImGui::IsItemHovered()) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
// A reward's label in the program language, or the id spelled out for one the catalog does not know.
std::string RewardText(const std::string& modId) {
    const std::string key = FR::RewardLabelKey(modId);
    return key.empty() ? FR::RewardFallbackLabel(modId) : std::string(Tr(key.c_str()));
}
// The English label of the embedded English: a search matches it in every language.
std::string RewardEnglish(const std::string& modId) {
    return FR::RewardEnglishLabel(kPluginLangEn, modId);
}
// RewardEnglish folded, built once; "" for a reward the catalog does not know.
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
// A reward group's section title.
std::string GroupText(const std::string& group) {
    if (group == "Proliferation") return Tr("group_proliferation");
    if (group == "Unique")        return Tr("group_unique");
    if (group == "Omen")          return Tr("group_omen");
    if (group == "Currency")      return Tr("group_currency");
    if (group == "Crafting")      return Tr("group_crafting");
    return group;
}

constexpr int   PATH_HARD_CAP   = 200000;   // a lock: DFS calls, a backstop
constexpr int   CHAIN_STORE_CAP = 60000;    // a lock: chains kept
constexpr int   SEARCH_EXPLORE_CAP = 4000000; // a search: DFS calls over all starts, a backstop
constexpr int   SEARCH_RESULT_CAP  = 3000;    // a search: matching chains kept
constexpr int   SEARCH_BUDGET_MS   = 12000;   // a search: wall-clock budget
constexpr size_t BEST_PATH_KEEP    = 100;     // Find best path: routes kept
constexpr float HIT_RADIUS      = 22.0f;    // px around a map's centre that count as hovering it (a rect can be ~0 in size)
constexpr int   SETTLE_MS       = 90;       // how long the view stands still before the rects are rebuilt
constexpr int   MAX_RECTS        = 400;     // rects kept (the coordinates of every loaded map can be hundreds)
constexpr int   MAX_COORD_LABELS = 250;     // coordinate labels drawn in one frame
constexpr int   PALETTE_N   = 24;     // colours of selected routes; they repeat past this
constexpr int   MAX_STACK   = 6;      // reward chips stacked over one map ("+K more" past this)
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
// The colours of a search's rewards by term, hottest first: term[0] is the most important. Later terms, other rewards and
// a plan without terms get kRewardDefaultCol.
constexpr int kPriorityCount = 12;
const ImU32 kPriorityPalette[kPriorityCount] = {
    IM_COL32(255, 75, 75,255), IM_COL32(255,140, 55,255), IM_COL32(255,195, 60,255),
    IM_COL32(240,230, 90,255), IM_COL32(175,230, 80,255), IM_COL32( 95,220,110,255),
    IM_COL32( 60,215,190,255), IM_COL32( 75,200,235,255), IM_COL32( 95,165,245,255),
    IM_COL32(135,135,245,255), IM_COL32(185,120,245,255), IM_COL32(240,110,210,255),
};
const ImU32 kRewardDefaultCol = IM_COL32(150,200,255,255);
constexpr int       BIOME_COUNT        = FR::kBiomeCount;
constexpr int       BIOME_BREACH_STRONGHOLD = FR::kBiomeBreachStronghold;

// A biome's name key: one per EndgameMapBiomes row, in row order (test/test_biomes.cpp reads this table).
const char* BiomeKey(int id) {
    static constexpr const char* k[] = { Key("biome_water"), Key("biome_mountain"), Key("biome_grass"),
        Key("biome_forest"), Key("biome_swamp"), Key("biome_desert"), Key("biome_city_6"), Key("biome_city_7"),
        Key("biome_city_8"), Key("biome_breach_stronghold"), Key("biome_ocean"), Key("biome_island"),
        Key("biome_oriath"), Key("biome_karui_castle"), Key("biome_maraketh_castle"),
        Key("biome_ezomyte_castle") };
    static_assert(std::size(k) == BIOME_COUNT, "one name key per EndgameMapBiomes row");
    return (id >= 0 && id < BIOME_COUNT) ? k[id] : Key("biome_unknown");
}

// The default list of config/excluded_maps.txt: citadels, halls, unique maps, towers. English names, and the list is
// compared with the names of the game's language; none of them is a regular map, so a route avoids them by type anyway.
const char* const kDefaultExclExact[] = {
    "The Copper Citadel", "The Iron Citadel", "The Stone Citadel",
    "The Patriarch Halls", "The Matriarch Halls",
    "Untainted Paradise", "Vaults of Kamasa", "Moment of Zen", "Crux of Nothingness",
    "The Ezomyte Megaliths", "The Viridian Wildwood", "Castaway", "The Fractured Lake",
    "Bluff", "Mesa", "Sinking Spire", "Lost Towers", "Alpine Ridge", "Precursor Tower",
};

// The Performance tab's profiler: one bucket per hot path, atomic because the worker fills some.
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
             windowFilter, handleHover, pollResult, buildChains, rewardTable;
    void resetAll() {
        drawUI.reset(); coreUpdate.reset(); rebuildRects.reset(); csr.reset(); drawRoute.reset();
        drawAllCoords.reset(); windowFilter.reset(); handleHover.reset(); pollResult.reset(); buildChains.reset(); rewardTable.reset();
    }
};
} // namespace

class ForetoldRewardsPlugin : public Plugin {
public:
    const char* GetName() const override { return "Foretold Rewards"; }

    void OnEnable(bool) override { SetImGui(); m_core.Bind(ctx()); LoadConfig(); ctx()->Log.Info("[Foretold] enabled"); }
    void OnDisable() override {
        ctx()->Overlay.SetWantsOverlayInput(false);
        StopWorker();
        Unlock();              // the next enable starts without this plan, as leaving the atlas does
        m_haveTime = false;    // and reads the atlas at once
        ctx()->Log.Info("[Foretold] disabled");
    }
    ~ForetoldRewardsPlugin() { StopWorker(); }

    // Called by the host every minute, before a disable and at the exit. A change is written when it is made; this makes up
    // for a file that could not be written or read then, and for a slider whose release was never seen (its window closed
    // while it was held).
    void SaveSettings() override {
        if (m_prefs != m_prefsSaved) SavePrefs();
        else if (m_prefsFile.Held()) LoadPrefs();
        CatchUp(m_searchFile, [this] { LoadSearch(); });
        CatchUp(m_mapsFile,   [this] { LoadExclusionsMaps(); });
        CatchUp(m_biomesFile, [this] { LoadExclusionsBiomes(); });
    }

    void DrawSettings() override {
        SetImGui();   // a separate menu window draws the settings in its own ImGui context
        if (ImGui::BeginTabBar("##fr_tabs")) {
            if (ImGui::BeginTabItem(TrId("tab_settings"))) {
                if (ImGui::Checkbox(TrId("settings_show_window"), &m_prefs.showWindow)) SavePrefs();
                Tip(Tr("settings_show_window_tip"));
                if (ImGui::Checkbox(TrId("settings_hover_mode"), &m_prefs.hoverMode)) SavePrefs();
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
            ChainsChanged();
        }
        if (!m_core.Bound()) m_core.Bind(ctx());
        bool inGame = ctx()->Game.IsInGame();
        if (!inGame) { ctx()->Overlay.SetWantsOverlayInput(false); return; }

        m_csrThisFrame = 0;
        {
            ScopedT _t(m_prof.drawUI);
            RefreshTick();
            // The snapshot is valid only while the Rite's reward-selection atlas is open. In the hideout or on an ordinary
            // atlas the plugin draws nothing and takes no input.
            bool riteOpen = m_core.Snap().valid;
            bool windowVisible = m_prefs.showWindow && riteOpen;
            // The window needs the overlay's input only while it is in the game: out of it, it takes the mouse by itself.
            // m_windowDetached is last frame's, as this runs before the window. Hover mode always needs the input.
            ctx()->Overlay.SetWantsOverlayInput(riteOpen && ((m_prefs.showWindow && !m_windowDetached) || m_prefs.hoverMode));

            if (riteOpen) {
                AutoUnlockOnLineChange();
                { ScopedT _p(m_prof.pollResult); PollResult(); }
                if (m_prefs.hoverMode) { ScopedT _h(m_prof.handleHover); HandleHover(); }
                if (m_lockState == LockState::Ready && m_selectedChains.size() == 1) { ScopedT _r(m_prof.drawRoute); DrawRoute(m_selectedChains[0]); }
                else if (m_lockState == LockState::Ready && m_selectedChains.size() >= 2) { ScopedT _r(m_prof.drawRoute); DrawAllVariants(m_selectedChains); }
                if (m_debug && m_debugAllCoords && m_rectsFresh) { ScopedT _a(m_prof.drawAllCoords); DrawAllCoords(); }
            } else if (m_lockState != LockState::Idle) {
                Unlock();                      // left the Rite atlas
            }
            if (windowVisible) {
                DrawWindow();
                if (!m_prefs.showWindow) SavePrefs();   // closed by its gear or X
            }
        }
        m_csrLastFrame = m_csrThisFrame;
    }

    bool WantsOverlay() const override { return m_prefs.showWindow || m_prefs.hoverMode || m_debug || m_lockState != LockState::Idle; }

private:
    enum class LockState { Idle, Computing, Ready };
    struct Rect { float x = 0, y = 0, w = 0, h = 0; };
    // rewardIds: the step's reward Mods Ids, set by the worker. reward: their labels, " + "-joined, set on the drawing
    // thread (LabelChain), again when the language changes.
    struct ChainNode { uint64_t grid = 0; std::string name; std::vector<std::string> rewardIds; std::string reward; double value = 0.0; bool potential = false; };
    using Chain = std::vector<ChainNode>;
    struct VarLbl { ImU32 col = 0; const std::string* reward = nullptr; };   // one stacked reward chip (a ChainNode::reward)
    // What a selection of several routes draws: every map once, however many routes cross it. It points into m_chains.
    struct RouteLine { ImU32 col = 0; float offset = 0.0f; std::vector<size_t> at; };   // its maps, as indices into grids
    struct MapChips { size_t at = 0; std::vector<VarLbl> labels; };
    struct VariantPlan {
        std::vector<int>       chains;        // the selection it was made for
        uint64_t               version = 0;   // ... and m_chainsVersion
        std::vector<uint64_t>  grids;
        std::vector<RouteLine> lines;
        std::vector<MapChips>  chips;
    };
    struct Centre { bool ok = false; ImVec2 c; };
    struct WorkerInput {
        uint64_t startGrid = 0;
        uint32_t lineSeed = 0;
        int      pathCap = 6;
        std::shared_ptr<const FR::LineWeights>  weights;      // null: not read, the routes carry no rewards
        std::map<uint64_t, FR::ConnEntry>       conn;
        std::unordered_map<uint64_t, uintptr_t> uiPtr;
        std::unordered_map<uint64_t, int>       mapType;      // FR::kMapType* per loaded map (Core::MapType)
        std::unordered_map<uint64_t, int>       mapState;     // per loaded map, read when the job is made
        std::unordered_set<uint64_t>            excluded;     // maps in a biome the player excluded: never a step
        std::vector<uint64_t>                   prefix;       // maps already picked in the game (selVecB, pick order)
        FR::MapNameList                         exclNames;    // maps the player excluded by name
        bool                                    search = false;  // plan from `starts` and keep the routes that match `terms`; false: a lock on startGrid
        bool                                    quiet = false;   // a background scan: it leaves the progress bar alone
        bool                                    bestValue = false; // Find best path: keep the BEST_PATH_KEEP most valuable routes
        std::vector<std::string>                terms;           // folded (FR::ParseSearchTerms); a route matches by any of them, no term matches all
        std::unordered_set<std::string>         matchIds;        // FR::SearchMatch::all: resolved on the drawing thread, which has the labels
        std::vector<uint64_t>                   starts;          // the offered maps to plan from: STARTs, or the next picks after a prefix
    };
    // What one job found. A job that failed publishes none (JobMailbox::Poll hands out null).
    struct JobResult {
        std::vector<Chain> chains;
        int                cut = 0;   // branches cut at the loaded edge of the atlas
        std::vector<uint64_t> cutStarts;   // the candidates among them (FR::PlanStats::cutNext)
        std::vector<uint64_t> starts;      // the candidates planned from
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
            std::chrono::duration_cast<std::chrono::milliseconds>(now - m_lastSnap).count() < m_prefs.throttleMs)
            return;
        m_lastSnap = now; m_haveTime = true;
        { ScopedT _u(m_prof.coreUpdate);   m_core.Update(); }
        // The names belong to one line's atlas: another line (another character or league) or a closed atlas (the game may
        // come back in another language) drops them.
        if (const uint32_t line = m_core.Snap().lineSeed; line != m_namesLine) { m_nameCache.clear(); m_namesLine = line; }
        { ScopedT _r(m_prof.rebuildRects); RebuildRects(); }
        StartSearchAppend();   // live search: plan from the offered maps that have loaded since
    }

    // ComputeScreenRect, timed and counted for the Performance tab.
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

    // The screen centres of `grids`, read every frame because the atlas moves, in one host call that walks shared parents
    // once. A map that is not loaded is not ok.
    void ResolveCentres(const std::vector<uint64_t>& grids, std::vector<Centre>& out) {
        const auto& snap = m_core.Snap();
        m_centreAddrs.clear();
        for (uint64_t g : grids) {
            const auto it = snap.byGrid.find(g);
            m_centreAddrs.push_back(it != snap.byGrid.end() ? it->second->uiPtr : 0);
        }
        const auto rects = ctx()->Ui.ComputeScreenRects(m_centreAddrs);
        m_csrThisFrame += static_cast<int>(m_centreAddrs.size());   // count batch items as bridge work
        out.resize(grids.size());
        for (size_t i = 0; i < grids.size(); ++i)
            out[i] = Centre{ rects[i].ok, ImVec2(rects[i].x + rects[i].w * 0.5f, rects[i].y + rects[i].h * 0.5f) };
    }

    // Fits screen = a * grid + b through about 16 maps spread over the list. m_xform.valid stays false when the fit is
    // poor; the caller then asks the host for every rect.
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

    // Screen rects of the offered maps (selVecA). A rect costs a walk up the element's parents and the atlas moves every
    // map at once, so a tick samples one reference map; all are rebuilt when the view has settled, or when the offered maps
    // change under a still view (a pick in the game, a region that loads late).
    void RebuildRects() {
        const auto& snap = m_core.Snap();
        const bool all = m_debug && m_debugAllCoords;   // every loaded map too
        if ((!m_prefs.hoverMode && !all) || !snap.valid || snap.nodes.empty()) { m_rectByGrid.clear(); m_rectsFresh = false; return; }
        std::vector<uint64_t> offered;
        for (uint64_t g : snap.revealedA) if (snap.byGrid.count(g)) offered.push_back(g);
        std::sort(offered.begin(), offered.end());
        if (all != m_rectsAll || offered != m_rectsOffered) m_rectsFresh = false;
        // The reference is kept while its rect can be computed, then the first map that has one takes over. A fixed choice
        // (snap.nodes.front()) loses its rect once the player pans away, and the rects are then never rebuilt.
        float rx = 0, ry = 0, rw = 0, rh = 0; bool haveRef = false; uint64_t refGrid = 0;
        if (m_refGrid && RawRect(m_refGrid, rx, ry, rw, rh)) { refGrid = m_refGrid; haveRef = true; }
        else {
            int probe = 0;
            for (const auto& n : snap.nodes) {
                if (++probe > 128) break;                       // bounds the cost
                if (RawRect(FR::GridKey(n.grid), rx, ry, rw, rh)) { refGrid = FR::GridKey(n.grid); haveRef = true; break; }
            }
        }
        auto now = std::chrono::steady_clock::now();
        if (!haveRef) { m_refGrid = 0; m_rectsFresh = false; return; }   // nothing to compute yet: next tick
        bool posChanged = refGrid != m_refGrid ||
                          std::fabs(rx - m_lastRefPos.x) > 0.5f || std::fabs(ry - m_lastRefPos.y) > 0.5f;
        if (posChanged) {                       // moving, another reference or the first build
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

        // The offered maps first: MAX_RECTS never drops one for a map that only shows its coords.
        std::vector<const FR::NodeInfo*> kept;
        for (uint64_t g : offered) kept.push_back(snap.byGrid.at(g));
        if (all) for (const auto& n : snap.nodes) if (!snap.revealedA.count(FR::GridKey(n.grid))) kept.push_back(&n);

        if (m_xform.valid) {
            for (const FR::NodeInfo* n : kept) {
                float x = (float)(m_xform.ax * n->grid.x + m_xform.bx);
                float y = (float)(m_xform.ay * n->grid.y + m_xform.by);
                if (x + m_xform.w < -120 || y + m_xform.h < -120 || x > disp.x + 120 || y > disp.y + 120) continue;
                m_rectByGrid[FR::GridKey(n->grid)] = Rect{ x, y, m_xform.w, m_xform.h };
                if ((int)m_rectByGrid.size() >= MAX_RECTS) break;
            }
        } else {
            // No fit: ask for every rect in one call.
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
        m_rectsAll = all;
        m_rectsOffered = std::move(offered);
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

    // What the worker needs about the loaded maps, read now on the drawing thread: UI addresses, types, states, excluded
    // biomes, the player's picks and the candidates for the first planned map (the offered STARTs, or after a pick the maps
    // the game offers next). `only`: judge these offered maps and no other. A refused candidate is noted in m_starts.
    void FillMaps(WorkerInput& in, const FR::AtlasSnapshot& snap, const std::unordered_set<uint64_t>* only = nullptr) {
        for (const FR::Grid& g : snap.selectedB) in.prefix.push_back(FR::GridKey(g));
        const bool picking = !in.prefix.empty();
        // The addresses come from this pass too: the game re-creates the elements while the atlas moves, and the worker
        // reads the map names through them.
        const auto states = m_core.ReadUiStates();
        for (const auto& n : snap.nodes) {
            const uint64_t k = FR::GridKey(n.grid);
            const auto it = states.find(k);
            // A map the pass no longer saw: its last address, not completed, no biome exclusion.
            const FR::UiState u = it != states.end() ? it->second : FR::UiState{ n.uiPtr };
            uintptr_t& ui = in.uiPtr[k];
            if (ui) continue;                      // a second entry of the same map
            ui = u.ui;
            if (!ui) continue;
            in.mapState[k] = u.mapState;
            in.mapType[k]  = m_core.MapType(k);
            const bool excluded = m_exclBiomes.count(u.biome) != 0;
            if (excluded) in.excluded.insert(k);   // never a step
            if (!snap.revealedA.count(k) || (only && !only->count(k))) continue;
            if (FR::MayBegin(picking, u.mapState, excluded, u.biome == BIOME_BREACH_STRONGHOLD)) in.starts.push_back(k);
            else m_starts.Refuse(k);
        }
    }

    // A candidate the loaded adjacency cannot plan from yet (FR::CanPlanFrom) counts as a branch cut at the edge and is not
    // marked planned, so the live append takes it once its region loads.
    void MarkPlanned(const WorkerInput& in) {
        for (uint64_t s : in.starts)
            if (FR::CanPlanFrom(m_core.Conn(), in.prefix, in.pathCap, s)) m_starts.Plan(s);
    }
    static bool SamePicks(const std::vector<uint64_t>& a, const std::vector<FR::Grid>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) if (a[i] != FR::GridKey(b[i])) return false;
        return true;
    }

    bool IsEligible(uint64_t grid) {   // an offered map (selVecA) the player's exclusions let a plan begin with
        const auto& snap = m_core.Snap();
        auto it = snap.byGrid.find(grid);
        if (it == snap.byGrid.end()) return false;
        if (!snap.revealedA.count(grid)) return false;
        if (m_exclNames.Excludes(NameOf(FR::GridFromKey(grid)))) return false;
        if (m_exclBiomes.empty()) return true;
        const int biome = m_core.BiomeOf(grid);
        // As FR::MayBegin: Breach Stronghold may START while excluded, but after a pick an offered map is a step.
        return !m_exclBiomes.count(biome) || (biome == BIOME_BREACH_STRONGHOLD && snap.selectedB.empty());
    }

    std::string NameOf(const FR::Grid& g) {
        uint64_t k = FR::GridKey(g);
        auto it = m_nameCache.find(k);
        if (it != m_nameCache.end()) return it->second;
        const auto& snap = m_core.Snap();
        auto nit = snap.byGrid.find(k);
        std::string nm = (nit != snap.byGrid.end()) ? m_core.NodeName(nit->second->uiPtr) : "";
        if (nm.empty()) {
            // Not resolved (its region is not loaded yet): the coordinates stand in and are not cached, so the name
            // appears once the map loads.
            char b[32]; std::snprintf(b, sizeof(b), "(%d,%d)", g.x, g.y);
            return b;
        }
        m_nameCache[k] = nm;
        return nm;
    }

    // FR::FoldCase of a drawing-thread string, cached by the text: names and labels repeat across thousands of chains. Hold
    // one returned reference at a time, a later call may clear the cache.
    const std::string& Folded(const std::string& s) {
        const auto it = m_foldCache.find(s);
        if (it != m_foldCache.end()) return it->second;
        if (m_foldCache.size() >= 8192) m_foldCache.clear();
        return m_foldCache.emplace(s, FR::FoldCase(s)).first->second;
    }

    // The files under config/ (FR_Settings.h); a player may edit the two exclusion lists by hand.
    FR::ReadStatus ReadConfig(FR::SettingsFile& f, const char* name, std::string& text) {
        const bool wasHeld = f.Held();
        const FR::ReadStatus st = f.Load(DirectoryPath() / "config" / name, text);
        const std::string file = std::string("[Foretold] config/") + name;
        if (f.Held() && !wasHeld) ctx()->Log.Warn((file + " is there but could not be read: it is left as it is and read again every minute").c_str());
        if (!f.Held() && wasHeld) ctx()->Log.Info((file + " could be read now and is in use").c_str());
        return st;
    }
    bool WriteConfig(FR::SettingsFile& f, const char* name, std::string text) {
        const bool waiting = f.Unsaved();   // said already
        if (f.Save(std::move(text))) return true;
        if (!waiting) ctx()->Log.Warn((std::string("[Foretold] config/") + name + " could not be written: the change is kept and tried again every minute").c_str());
        return false;
    }
    // Writes a change that waits, or reads again a file that could not be read and has no change yet.
    template <class Load>
    static void CatchUp(FR::SettingsFile& f, Load load) {
        if (f.Unsaved()) f.Flush();
        else if (f.Held()) load();
    }

    // At every enable. A file whose change still cannot be written is not read over that change.
    void LoadConfig() {
        if (m_mapsFile.Flush())   LoadExclusionsMaps();
        if (m_biomesFile.Flush()) LoadExclusionsBiomes();
        if (m_searchFile.Flush()) LoadSearch();
        if (m_prefs != m_prefsSaved) SavePrefs();
        else LoadPrefs();
        m_configLoaded = true;
    }

    // A missing file is a first start: the defaults, and the file is created. While a file cannot be read, the list in use
    // stays (the defaults at the first load) and nothing is written.
    void LoadExclusionsMaps() {
        std::string text;
        const FR::ReadStatus st = ReadConfig(m_mapsFile, "excluded_maps.txt", text);
        if (st == FR::ReadStatus::Ok) {
            m_exclNames = FR::ParseMapNames(text);
        } else if (st == FR::ReadStatus::Missing || !m_configLoaded) {
            m_exclNames = {};
            for (const char* d : kDefaultExclExact) m_exclNames.Add(d);
            m_exclNames.Add("*Hideout*");
            if (st == FR::ReadStatus::Missing) SaveExclusionsMaps();
        }
        m_starts.ForgetRefused();
    }
    void LoadExclusionsBiomes() {
        std::string text;
        const FR::ReadStatus st = ReadConfig(m_biomesFile, "excluded_biomes.txt", text);
        if (st == FR::ReadStatus::Ok) {
            std::istringstream bf(text);
            m_exclBiomes = FR::ParseExcludedBiomes(bf);
        } else if (st == FR::ReadStatus::Missing || !m_configLoaded) {
            m_exclBiomes = FR::DefaultExcludedBiomes();
            if (st == FR::ReadStatus::Missing) SaveExclusionsBiomes();
        }
        m_starts.ForgetRefused();
    }
    void LoadSearch() {
        std::string text;
        const FR::ReadStatus st = ReadConfig(m_searchFile, "search.txt", text);
        if (st == FR::ReadStatus::Ok) {
            FR::CopyUtf8(FR::TrimText(std::string_view(text).substr(0, text.find('\n'))), m_searchBuf, sizeof(m_searchBuf));
        } else if (st == FR::ReadStatus::Missing || !m_configLoaded) {
            FR::CopyUtf8("Mageblood", m_searchBuf, sizeof(m_searchBuf));
            if (st == FR::ReadStatus::Missing) SaveSearch();
        }
    }
    void LoadPrefs() {
        std::string text;
        if (ReadConfig(m_prefsFile, "prefs.txt", text) == FR::ReadStatus::Ok) m_prefs = FR::ParsePrefs(text);
        m_prefsSaved = m_prefs;
    }

    void SaveExclusionsMaps() { WriteConfig(m_mapsFile, "excluded_maps.txt", FR::FormatMapNames(m_exclNames)); }
    void SaveExclusionsBiomes() {
        std::ostringstream f;
        FR::WriteExcludedBiomes(f, m_exclBiomes);
        WriteConfig(m_biomesFile, "excluded_biomes.txt", f.str());
    }
    void SaveSearch() { WriteConfig(m_searchFile, "search.txt", std::string(m_searchBuf) + "\n"); }
    // Called by the control that changed a setting, where it is drawn: a click at once, a slider when the mouse lets go
    // (IsItemDeactivatedAfterEdit). The settings tab, DrawUI and the window may each run in an ImGui context of their own,
    // so one save point after them cannot see a held slider. A file that could not be read is tried again first, and the
    // player's changes go onto what it says.
    void SavePrefs() {
        if (m_prefs == m_prefsSaved) return;
        if (m_prefsFile.Held()) {
            std::string text;
            if (ReadConfig(m_prefsFile, "prefs.txt", text) == FR::ReadStatus::Ok)
                m_prefs = FR::CarryChanges(m_prefsSaved, m_prefs, FR::ParsePrefs(text));
        }
        if (WriteConfig(m_prefsFile, "prefs.txt", FR::FormatPrefs(m_prefs))) m_prefsSaved = m_prefs;
    }

    void DrawExclusionsTab() {
        Note(Tr("excl_note"));
        ImGui::TextWrapped("%s", Tr("excl_files"));
        if (ImGui::Button(TrId("excl_reload"))) { LoadExclusionsMaps(); LoadExclusionsBiomes(); }
        ImGui::Separator();

        ImGui::TextUnformatted(Tr("excl_maps"));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
        bool add = ImGui::InputText("##fr_excl_add", m_exclAddBuf, sizeof(m_exclAddBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        add |= ImGui::Button(TrId("excl_add"));
        // An edit goes onto the player's own list, so a file that could not be read is tried again first.
        if (add && m_exclAddBuf[0]) {
            CatchUp(m_mapsFile, [this] { LoadExclusionsMaps(); });
            if (m_exclNames.Add(m_exclAddBuf)) SaveExclusionsMaps();
            m_exclAddBuf[0] = 0;
        }
        if (ImGui::BeginChild("##fr_excl_list", ImVec2(0, 180), true)) {
            // The names sorted, then the *parts*.
            std::string remove;
            if (ImGui::BeginTable("##fr_maps", 6, ImGuiTableFlags_SizingStretchSame)) {
                int id = 0;
                for (const auto& entry : m_exclNames.Entries()) {
                    ImGui::TableNextColumn();
                    ImGui::PushID(id++);
                    if (ImGui::SmallButton("x")) remove = entry;
                    ImGui::SameLine(); ImGui::TextUnformatted(entry.c_str());
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (!remove.empty()) {
                CatchUp(m_mapsFile, [this] { LoadExclusionsMaps(); });
                if (m_exclNames.Remove(remove)) SaveExclusionsMaps();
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
                    CatchUp(m_biomesFile, [this] { LoadExclusionsBiomes(); });
                    if (on) m_exclBiomes.insert(b); else m_exclBiomes.erase(b);
                    m_starts.ForgetRefused();   // a live search judges the refused maps again
                    SaveExclusionsBiomes();
                }
            }
            ImGui::EndTable();
        }
    }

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
            // child: a part of DrawUI's frame. Function names stay English.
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
        const auto weights = m_core.Weights();
        Show(TrF("perf_reward_table", { { "ms", Num("%.1f", m_prof.rewardTable.lastMs()) }, { "weights", std::to_string(weights ? weights->size() : 0) },
                                        { "combos", std::to_string((m_core.Snap().pathCap - 1) * (FR::A4_MAX + 1)) } }));
        Show(TrF("perf_build_chains", { { "last", Num("%.1f", m_prof.buildChains.lastMs()) }, { "avg", Num("%.1f", m_prof.buildChains.avgMs()) },
                                        { "max", Num("%.1f", m_prof.buildChains.maxMs()) } }));
        Show(TrF("perf_last_run", { { "nodes", std::to_string(m_lastExplored.load(std::memory_order_relaxed)) },
                                    { "chains", std::to_string(m_lastEmitted.load(std::memory_order_relaxed)) } }));
        int wf = m_workerFaults.load(std::memory_order_relaxed);
        if (wf > 0) ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "%s", TrF("perf_worker_faults", { { "count", std::to_string(wf) } }).c_str());
        else        ImGui::TextDisabled("%s", TrF("perf_worker_faults_none", { { "count", "0" } }).c_str());

        ImGui::SeparatorText(Tr("perf_section_live"));
        const auto& snap = m_core.Snap();
        // Identifiers, not translated.
        const char* st = m_lockState == LockState::Idle ? "Idle"
                       : m_lockState == LockState::Computing ? "Computing" : "Ready";
        Show(TrF("perf_state", { { "state", st }, { "chains", std::to_string(m_chains.size()) },
                                 { "rects", std::to_string(m_rectByGrid.size()) } }));
        Show(TrF("perf_seed", { { "seed", Num("%08X", snap.lineSeed) }, { "cap", std::to_string(snap.pathCap) },
                                { "valid", snap.valid ? "1" : "0" } }));
        Show(TrF("perf_flags", { { "hover", m_prefs.hoverMode ? "1" : "0" }, { "debug", m_debug ? "1" : "0" },
                                 { "all", m_debugAllCoords ? "1" : "0" }, { "window", m_prefs.showWindow ? "1" : "0" },
                                 { "fresh", m_rectsFresh ? "1" : "0" } }));
        ImGui::SliderInt(TrId("perf_throttle"), &m_prefs.throttleMs, 16, 500, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemDeactivatedAfterEdit()) SavePrefs();
        Note(Tr("perf_throttle_note"));
    }

    // The plan and its worker.
    void StartWorker() {
        if (m_worker.joinable()) return;
        m_jobs.Open();
        m_worker = std::thread(&ForetoldRewardsPlugin::WorkerLoop, this);
    }
    void StopWorker() {
        m_jobs.Stop();
        if (m_worker.joinable()) m_worker.join();
    }
    // Every job goes through here. `append`: its routes join the shown ones, otherwise they replace them.
    void PostJob(std::unique_ptr<WorkerInput> in, bool append) {
        StartWorker();
        m_jobs.Post(std::move(in));
        m_appendPending = append;
    }

    void StartLock(uint64_t startGrid) {
        m_core.RefreshWeights();   // the player's Atlas may have changed since the atlas was opened
        const auto& snap = m_core.Snap();
        auto job = std::make_unique<WorkerInput>();
        WorkerInput& in = *job;
        in.startGrid = startGrid;
        in.lineSeed  = snap.lineSeed;
        in.pathCap   = snap.pathCap;
        in.weights   = m_core.Weights();
        in.conn      = m_core.Conn();                       // a copy: the worker owns its data
        in.exclNames = m_exclNames;
        m_starts.Clear();
        FillMaps(in, snap);   // a lock plans from startGrid only: in.starts is not used
        m_planPrefix = in.prefix;
        m_planWeights = in.weights;
        PostJob(std::move(job), /*append=*/false);
        m_lockedStart = startGrid; m_lockedSeed = snap.lineSeed; m_isSearchResult = false;
        m_lockState = LockState::Computing; m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; ChainsChanged();
        m_searchSession = false;   // no live append after a lock
        m_searchMatch = FR::SearchMatch{};   // no terms: neither ranked nor coloured
        m_chainKeys.clear();
    }

    // Plans from every offered map and keeps the routes with a reward that matches any of `termsRaw` (comma-separated parts
    // of labels), or with bestValue the most valuable routes. It sees only the loaded part of the atlas.
    void StartSearch(const std::string& termsRaw, bool bestValue = false) {
        const auto& snap = m_core.Snap();
        if (!snap.valid || snap.lineSeed == 0) return;
        std::vector<std::string> terms = FR::ParseSearchTerms(termsRaw);
        if (!bestValue && terms.empty()) return;   // no term means "every route", which only Find best path asks for
        m_core.RefreshWeights();   // the player's Atlas may have changed since the atlas was opened
        if (!bestValue) SaveSearch();
        auto job = std::make_unique<WorkerInput>();
        WorkerInput& in = *job;
        in.search   = true;
        in.bestValue = bestValue;
        in.lineSeed = snap.lineSeed;
        in.pathCap  = snap.pathCap;
        in.weights  = m_core.Weights();
        in.conn     = m_core.Conn();
        in.exclNames = m_exclNames;
        // The ids are matched now: the results' order and colours and the live appends use them, so a later language switch
        // keeps all three.
        m_searchMatch = MatchSearch(std::move(terms));
        in.terms    = m_searchMatch.terms;
        in.matchIds = m_searchMatch.all;
        m_starts.Clear();
        FillMaps(in, snap);   // in.starts: the offered maps
        m_planPrefix = in.prefix;
        m_planWeights = in.weights;
        m_searchTotal.store((int)in.starts.size());
        m_searchProgress.store(0);
        m_searchTermsDisplay = bestValue ? std::string() : termsRaw;
        m_searchBestValue    = bestValue;   // the window then shows "most valuable path" instead of terms
        m_searchSession     = !bestValue;   // Find best path is not appended to
        m_chainKeys.clear();
        MarkPlanned(in);
        PostJob(std::move(job), /*append=*/false);
        m_lockedStart = 0; m_lockedSeed = snap.lineSeed; m_isSearchResult = true;
        m_lockState = LockState::Computing; m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; ChainsChanged();
    }

    // Live search: plans with the search's terms from the offered maps that loaded since, each map once, and appends the
    // routes. Asked on every tick.
    void StartSearchAppend() {
        if (!m_searchSession || !m_prefs.liveSearch || m_appendPending) return;
        if (m_lockState == LockState::Computing) return;     // don't stack on a running job
        const auto& snap = m_core.Snap();
        if (!snap.valid || snap.lineSeed == 0 || snap.lineSeed != m_lockedSeed) return;
        // After a pick the shown routes and the newly offered maps belong to different states of the line: nothing is
        // appended, the window asks to plan again.
        if (!SamePicks(m_planPrefix, snap.selectedB)) return;
        // Changed weights give routes of another length or with other rewards.
        if (m_core.Weights() != m_planWeights) return;
        // A few hash lookups per offered map and no game read: the pass over the loaded maps and the copies below happen
        // only for a map not judged yet.
        std::unordered_set<uint64_t> fresh;
        for (uint64_t k : snap.revealedA) {
            const auto node = snap.byGrid.find(k);
            if (node == snap.byGrid.end() || !node->second->uiPtr) continue;
            const bool ready = FR::CanPlanFrom(m_core.Conn(), m_planPrefix, snap.pathCap, k) && !m_core.MapTypeJustRead(k);
            if (m_starts.Asks(k, ready)) fresh.insert(k);
        }
        if (fresh.empty()) return;
        auto job = std::make_unique<WorkerInput>();
        WorkerInput& in = *job;
        in.lineSeed = snap.lineSeed; in.pathCap = snap.pathCap; in.weights = m_planWeights;
        FillMaps(in, snap, &fresh);
        if (in.starts.empty()) return;   // all of them refused
        MarkPlanned(in);
        in.search = true; in.quiet = true;
        in.conn = m_core.Conn();
        in.exclNames = m_exclNames;
        in.terms    = m_searchMatch.terms;   // as matched when the search started
        in.matchIds = m_searchMatch.all;
        PostJob(std::move(job), /*append=*/true);
    }

    void Unlock() {
        m_jobs.Cancel();                                    // no job or result of the old plan counts any more
        m_lockState = LockState::Idle; m_lockedStart = 0; m_lockedSeed = 0; m_isSearchResult = false;
        m_chains.clear(); m_selectedChains.clear(); m_selAnchor = -1; ChainsChanged();
        m_searchSession = false; m_appendPending = false;
        m_starts.Clear(); m_chainKeys.clear(); m_cutStarts.clear();
        m_planPrefix.clear(); m_planWeights.reset(); m_cutAtEdge = 0;
    }

    void AutoUnlockOnLineChange() {
        if (m_lockState == LockState::Idle) return;
        const auto& snap = m_core.Snap();
        if (snap.valid && snap.lineSeed != 0 && snap.lineSeed != m_lockedSeed) Unlock();
    }

    // After every change of m_chains or its labels: the list and the drawn selection are worked out again.
    void ChainsChanged() { m_shownDirty = true; ++m_chainsVersion; }

    void PollResult() {
        std::unique_ptr<JobResult> r;
        if (!m_jobs.Poll(r)) return;
        if (!r) r = std::make_unique<JobResult>();   // the job failed (WorkerLoop logged it): no routes, and the wait ends
        if (m_appendPending) {
            m_appendPending = false;
            m_cutAtEdge += r->cut;
            for (uint64_t s : r->starts) if (m_cutStarts.erase(s)) --m_cutAtEdge;   // its region has loaded since
            bool added = false;
            for (auto& ch : r->chains)
                if (m_chainKeys.insert(ChainKey(ch)).second) { LabelChain(ch); m_chains.push_back(std::move(ch)); added = true; }
            if (added) ChainsChanged();
            return;
        }
        m_cutAtEdge = r->cut;
        m_cutStarts = std::unordered_set<uint64_t>(r->cutStarts.begin(), r->cutStarts.end());
        m_chains = std::move(r->chains);
        m_chainKeys.clear();
        for (auto& ch : m_chains) { m_chainKeys.insert(ChainKey(ch)); LabelChain(ch); }
        m_selectedChains.clear(); m_selAnchor = -1;
        m_listToTop = true;
        m_lockState = LockState::Ready;
        ChainsChanged();
    }

    void WorkerLoop() {
        uint64_t gen = 0;
        while (std::unique_ptr<WorkerInput> job = m_jobs.Take(gen)) {
            // The host's SEH guards only its own calls into the plugin, not this thread: an exception or an access
            // violation here would end the whole program. Both are caught, and the job is dropped.
            if (ProcessJobSEH(*job, gen)) continue;
            m_workerFaults.fetch_add(1, std::memory_order_relaxed);
            m_jobs.Publish(gen, nullptr);   // the window must not wait for a job that is gone
            ctx()->Log.Warn(job->search ? "[Foretold] a search failed and was dropped"
                                        : "[Foretold] planning from the locked map failed and was dropped");
        }
    }

    // Structured faults. No local in here may need unwinding (MSVC C2712), so the C++ layer is a function of its own.
    int ProcessJobSEH(WorkerInput& job, uint64_t gen) {
        __try { return ProcessJobGuarded(job, gen); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }
    // C++ exceptions. 1 = done, 0 = the job threw.
    int ProcessJobGuarded(WorkerInput& job, uint64_t gen) {
        try { ProcessJob(job, gen); return 1; }
        catch (...) { return 0; }
    }
    void ProcessJob(WorkerInput& job, uint64_t gen) {
        auto result = std::make_unique<JobResult>();
        BuildChains(job, *result, gen);
        if (!m_jobs.Stale(gen)) m_jobs.Publish(gen, std::move(result));
    }

    // The worker's map names, each read once per job; "(x,y)" when unresolved.
    struct NameLookup {
        const WorkerInput& in;
        FR::Core& core;
        std::unordered_map<uint64_t, std::string> cache;
        const std::string& operator()(uint64_t k) {
            auto c = cache.find(k);
            if (c != cache.end()) return c->second;
            auto it = in.uiPtr.find(k);
            std::string nm = (it != in.uiPtr.end()) ? core.NodeName(it->second) : "";
            if (nm.empty()) { FR::Grid g = FR::GridFromKey(k); char b[32]; std::snprintf(b, sizeof(b), "(%d,%d)", g.x, g.y); nm = b; }
            return cache.emplace(k, std::move(nm)).first->second;
        }
    };

    // In the atlas node list, with a UI element.
    static bool IsLoaded(const WorkerInput& in, uint64_t k) {
        const auto ui = in.uiPtr.find(k);
        return ui != in.uiPtr.end() && ui->second;
    }

    // May the planned route step onto map k (any map after the START)? The game's rule (FR_Route.h), then the player's
    // biome and name exclusions.
    static bool StepAllowed(const WorkerInput& in, NameLookup& nameOf, uint64_t k) {
        if (!IsLoaded(in, k)) return false;
        auto ty = in.mapType.find(k);
        auto ms = in.mapState.find(k);
        const int type  = ty != in.mapType.end() ? ty->second : FR::kMapTypeUnknown;
        const int state = ms != in.mapState.end() ? ms->second : 0;
        if (!FR::GameAllowsStep(type, state, [&] { return FR::IsSpecialMapName(nameOf(k)); })) return false;
        if (in.excluded.count(k)) return false;
        return !in.exclNames.Excludes(nameOf(k));
    }

    // What the line gives at one (a3, a4), worked out once per job: every route crosses the same few cells, and a price
    // lookup is a call into the host.
    struct RewardCell {
        std::vector<std::string> ids;   // the reward ids
        double    value = 0.0;          // their total chaos value, for "Find best path" and the route totals
        long long cents = 0;            // the same in whole hundredths, summed for the ranking
        bool      potential = false;    // holds a reward with a placeholder value (FR::PotentialChaos)
        bool      matches = false;      // holds a reward the search looks for
    };
    static constexpr size_t kRanks = static_cast<size_t>(FR::A4_MAX) + 1;
    // The cells of a job, at a3 * kRanks + a4. Empty while the weights are not read.
    std::vector<RewardCell> BuildCells(const WorkerInput& in) {
        std::vector<RewardCell> cells;
        if (!in.weights || in.pathCap < 2) return cells;
        FR::RewardTable table;
        {
            ScopedT _t(m_prof.rewardTable);
            table = FR::BuildRewardTable(*in.weights, in.lineSeed, in.pathCap - 1, FR::A4_MAX);
        }
        const double div = ctx()->Prices.GetRates().divineInChaos;
        cells.resize(table.size() * kRanks);
        for (size_t a3 = 1; a3 < table.size(); ++a3)
            for (size_t a4 = 0; a4 < kRanks; ++a4) {
                RewardCell& c = cells[a3 * kRanks + a4];
                c.ids = std::move(table[a3][a4]);
                for (const auto& id : c.ids) {
                    // Without a price a reward counts 0, except "Very Rare Unique" (FR::PotentialChaos).
                    const FR::RewardPriceInfo pi = FR::PriceInfoFor(id);
                    if (pi.priceName && pi.priceName[0]) c.value += ctx()->Prices.LookupPrice(pi.priceName).chaos * (double)pi.qty;
                    else c.value += FR::PotentialChaos(id, div);
                    c.potential = c.potential || FR::IsPotentialValueReward(id);
                    c.matches   = c.matches || FR::RewardMatches(in.matchIds, in.terms, id);
                }
                c.cents = std::llround(c.value * 100.0);
            }
        return cells;
    }

    void BuildChains(const WorkerInput& in, JobResult& result, uint64_t gen) {
        ScopedT _t(m_prof.buildChains);
        std::vector<Chain>& out = result.chains;
        NameLookup nameOf{ in, m_core, {} };
        const std::vector<RewardCell> cells = BuildCells(in);
        static const RewardCell kNoReward;   // the START, and a step without a rank
        auto cellAt = [&](const FR::RouteStep& s) -> const RewardCell& {
            if (s.a3 < 1 || s.a4 < 0 || s.a4 > FR::A4_MAX) return kNoReward;
            const size_t at = static_cast<size_t>(s.a3) * kRanks + static_cast<size_t>(s.a4);
            return at < cells.size() ? cells[at] : kNoReward;
        };
        const int resultCap = in.search ? SEARCH_RESULT_CAP : CHAIN_STORE_CAP;
        const auto t0 = std::chrono::steady_clock::now();

        auto makeChain = [&](const FR::Route& r) {
            Chain ch; ch.reserve(r.size());
            for (const auto& st : r) {
                ChainNode nd; nd.grid = st.grid; nd.name = nameOf(st.grid);
                const RewardCell& c = cellAt(st);
                nd.rewardIds = c.ids;
                nd.value = c.value;
                nd.potential = c.potential;
                ch.push_back(std::move(nd));
            }
            return ch;
        };
        // Any reward of the route matches any search term.
        auto matches = [&](const FR::Route& r) -> bool {
            if (in.terms.empty()) return true;
            for (size_t i = 1; i < r.size(); ++i) if (cellAt(r[i]).matches) return true;
            return false;
        };

        FR::BestK<Chain> best(BEST_PATH_KEEP);
        bool truncated = false;
        FR::PlanRequest rq;
        rq.conn = &in.conn;
        rq.pathCap = in.pathCap;
        rq.prefix = in.prefix;
        rq.stepOk = [&](uint64_t k) { return !m_jobs.Stale(gen) && StepAllowed(in, nameOf, k); };   // a stale job runs out at once
        rq.loaded = [&](uint64_t k) { return IsLoaded(in, k); };
        rq.exploreCap = in.search ? SEARCH_EXPLORE_CAP : PATH_HARD_CAP;
        // A lock plans from the locked map, chosen by hand; a search from every offered map, but a START that the name list
        // excludes is skipped (after a pick stepOk refuses an excluded map itself).
        if (!in.search) rq.next.push_back(in.startGrid);
        else for (uint64_t s : in.starts)
            if (!(in.prefix.empty() && in.exclNames.Excludes(nameOf(s)))) rq.next.push_back(s);
        if (in.search && !in.quiet) m_searchTotal.store((int)rq.next.size());
        int scanned = 0;
        rq.keepGoing = [&]() {
            if (m_jobs.Stale(gen)) return false;
            if (!in.search) return true;
            if (!in.quiet) m_searchProgress.store(scanned++);
            auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
            return el <= SEARCH_BUDGET_MS;
        };
        FR::PlanStats st = FR::PlanRoutes(rq, [&](const FR::Route& r) -> bool {
            if (in.search && !matches(r)) return true;
            if (in.bestValue) {
                long long cval = 0;
                for (size_t i = 1; i < r.size(); ++i) cval += cellAt(r[i]).cents;
                if (best.Wants(cval)) best.Push(cval, makeChain(r));
                return true;
            }
            if ((int)out.size() >= resultCap) { truncated = true; return false; }
            out.push_back(makeChain(r));
            return true;
        });
        if (in.search && !in.quiet) m_searchProgress.store((int)rq.next.size());
        if (in.bestValue)
            for (auto& vc : best.TakeSorted()) out.push_back(std::move(vc.second));
        result.cut = st.cutAtEdge;
        result.cutStarts = std::move(st.cutNext);
        result.starts = rq.next;
        if (m_jobs.Stale(gen)) return;   // cut short: neither its counts nor its log line mean anything
        m_lastExplored.store(st.explored, std::memory_order_relaxed);
        m_lastEmitted.store((int)out.size(), std::memory_order_relaxed);
        if (truncated)
            ctx()->Log.Info(in.search ? "[Foretold] search results truncated at cap" : "[Foretold] chain list truncated at cap");
        if (in.search) {
            char lg[224];
            std::snprintf(lg, sizeof(lg), "[Foretold] %s: conn=%d starts=%d picked=%d explored=%d routes=%d emitted=%d cut=%d",
                          in.bestValue ? "bestpath" : "search", (int)in.conn.size(), (int)rq.next.size(),
                          (int)in.prefix.size(), st.explored, st.routes, (int)out.size(), st.cutAtEdge);
            ctx()->Log.Info(lg);
        }
    }

    void DrawBox(const ImVec2& at, const std::vector<std::string>& lines, ImU32 titleCol) {
        if (lines.empty()) return;
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        float pad = 6.0f, lh = ImGui::GetTextLineHeight() + 3.0f, w = 0;
        for (const auto& l : lines) w = (std::max)(w, ImGui::CalcTextSize(l.c_str()).x);
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        float boxW = w + pad * 2, boxH = lines.size() * lh + pad * 2;
        ImVec2 p0(at.x + 12, at.y - boxH - 16);      // above the cursor, which then never covers the text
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
        if (!RawRect(grid, x, y, w, h)) return;          // read now: it follows the atlas while it moves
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

    // Reward chips stacked over a map, each in its route's colour.
    void DrawStackedChips(ImDrawList* dl, ImVec2 nodeCenter, const std::vector<VarLbl>& labels) {
        int n = (int)labels.size();
        int shown = (std::min)(n, MAX_STACK);
        float lh = ImGui::GetTextLineHeight() + 4.0f;
        int   extra  = (n > shown) ? 1 : 0;              // "+K more"
        float totalH = (shown + extra) * lh;
        float y = nodeCenter.y - 14.0f - totalH;
        if (y < 2.0f) y = nodeCenter.y + 14.0f;          // no room above
        for (int i = 0; i < shown; ++i) {
            const VarLbl& L = labels[i];
            const char* txt = L.reward->c_str();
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
            if (hov) {                                   // in the corner, where the cursor never covers it
                const auto& snap = m_core.Snap();
                FR::Grid g = FR::GridFromKey(hov);
                char cb[128];
                std::snprintf(cb, sizeof(cb), "HOVER  (%d, %d)   type=%d   %s", g.x, g.y, m_core.MapType(hov),
                              snap.revealedA.count(hov) ? "PURPLE" : "not-purple");
                ImDrawList* fdl = ImGui::GetForegroundDrawList();
                ImVec2 ts = ImGui::CalcTextSize(cb);
                ImVec2 p(12.0f, 58.0f);
                fdl->AddRectFilled(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 7, p.y + ts.y + 3), IM_COL32(0, 0, 0, 230), 4.0f);
                fdl->AddRect(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 7, p.y + ts.y + 3), IM_COL32(255, 255, 255, 90), 4.0f);
                fdl->AddText(p, IM_COL32(255, 255, 255, 255), cb);
            }
        }

        // Before the checks below: Esc also works while the atlas moves.
        if (m_lockState != LockState::Idle && escEdge) { Unlock(); return; }

        if (ImGui::GetIO().WantCaptureMouse) return;   // over an ImGui window: no map under it is locked
        // The overlay has no mouse position while the cursor is over one of POEFixer's own windows on the game (the separate
        // menu window, an info window out of the game): no map under them either.
        if (!ImGui::IsMousePosValid()) return;
        if (!m_rectsFresh) {                     // the view has not settled yet
            int d = (int)(ImGui::GetTime() * 3) % 4;
            DrawBox(mp, { TrF("hover_loading", { { "dots", std::string(static_cast<size_t>(d), '.') } }) }, IM_COL32(255, 220, 120, 255));
            return;
        }
        if (m_lockState == LockState::Ready && !m_isSearchResult && m_lockedStart)
            DrawHighlightRing(m_lockedStart, IM_COL32(190, 130, 255, 220));
        if (!hov) return;
        if (IsEligible(hov)) {
            DrawHighlightRing(hov, IM_COL32(190, 130, 255, 255));
            const char* hint = m_core.Snap().selectedB.empty() ? Tr("hover_lock_hint") : Tr("hover_lock_next_hint");
            DrawBox(mp, { NameOf(FR::GridFromKey(hov)), hint }, IM_COL32(190, 130, 255, 255));
            if (comboEdge && m_core.Snap().lineSeed != 0) StartLock(hov);
        }
    }

    void DrawChainRow(int shownPos) {
        int ci = m_shownIdx[shownPos];
        const Chain& ch = m_chains[ci];
        // The rank before a click below changes it; -1 = not selected.
        int selRank = -1;
        for (int k = 0; k < (int)m_selectedChains.size(); ++k) if (m_selectedChains[k] == ci) { selRank = k; break; }

        float rowH = ImGui::GetTextLineHeight() * 2.0f + 6.0f;
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::PushID(ci);
        if (ImGui::Selectable("##row", selRank >= 0, ImGuiSelectableFlags_None, ImVec2(0, rowH))) {
            ImGuiIO& io = ImGui::GetIO();
            if (io.KeyShift && m_selAnchor >= 0) {   // adds the range
                int a = (std::min)(m_selAnchor, shownPos), b = (std::max)(m_selAnchor, shownPos);
                for (int p = a; p <= b && p < (int)m_shownIdx.size(); ++p) {
                    int cc = m_shownIdx[p];
                    if (std::find(m_selectedChains.begin(), m_selectedChains.end(), cc) == m_selectedChains.end())
                        m_selectedChains.push_back(cc);
                }
            } else if (io.KeyCtrl) {   // toggles one
                auto it = std::find(m_selectedChains.begin(), m_selectedChains.end(), ci);
                if (it != m_selectedChains.end()) m_selectedChains.erase(it);
                else m_selectedChains.push_back(ci);
                m_selAnchor = shownPos;
            } else {   // selects only this one
                m_selectedChains.assign(1, ci);
                m_selAnchor = shownPos;
            }
        }
        ImGui::PopID();

        ImDrawList* dl = ImGui::GetWindowDrawList();
        float textX = p0.x + 4;
        if (selRank >= 0) {
            // The colour the route is drawn in: DrawRoute's when it is the only one, else its palette colour.
            ImU32 sc = (m_selectedChains.size() == 1) ? IM_COL32(255, 210, 90, 255)
                                                      : kPalette[selRank % PALETTE_N];
            dl->AddRectFilled(ImVec2(p0.x + 3, p0.y + 3), ImVec2(p0.x + 13, p0.y + 13), sc, 2.0f);
            textX = p0.x + 18;
        }
        // A route that no longer starts with the maps the player picked in the game is dimmed.
        const bool follows = ChainFollowsPicks(ch);
        std::string route; for (size_t i = 0; i < ch.size(); ++i) { if (i) route += "  >  "; route += ch[i].name; }
        double cvChaos = 0.0; bool hasPotential = false;
        for (size_t i = 1; i < ch.size(); ++i) { cvChaos += ch[i].value; if (ch[i].potential) hasPotential = true; }
        if (cvChaos > 0.0) {
            float div = ctx()->Prices.GetRates().divineInChaos;
            float tv = (Currency() == PriceApi::DisplayCurrency::Divine) ? (float)(cvChaos / (div > 0 ? div : 1.0f)) : (float)cvChaos;
            route += "    | " + TrF("chain_total", { { "value", PriceApi::FormatPrice(tv, Currency()) } });
            if (hasPotential) route += std::string(" ") + Tr("chain_incl_potential");
        }
        dl->AddText(ImVec2(textX, p0.y + 2), follows ? IM_COL32(235, 235, 245, 255) : IM_COL32(120, 120, 130, 255), route.c_str());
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

    // Sets a chain's labels in the program language (drawing thread only).
    static void LabelChain(Chain& ch) {
        for (auto& nd : ch) {
            nd.reward.clear();
            for (const auto& id : nd.rewardIds) { if (!nd.reward.empty()) nd.reward += " + "; nd.reward += RewardText(id); }
        }
    }
    // The rewards each search term matches (FR_Search.h). Drawing thread only: the worker has no labels and goes by the ids.
    static FR::SearchMatch MatchSearch(std::vector<std::string> terms) {
        return FR::MatchRewardsWithEnglish(std::move(terms),
                                           [](const std::string& id) { return RewardText(id); }, kPluginLangEn);
    }

    static std::string ChainKey(const Chain& ch) {
        std::string k; char b[24];
        for (const auto& nd : ch) { std::snprintf(b, sizeof(b), "%llu;", (unsigned long long)nd.grid); k += b; }
        return k;
    }

    // The list filter `f` (folded) in a map name, a reward's label or its English label.
    bool ChainMatches(const Chain& ch, const std::string& f) {
        for (const auto& nd : ch) {
            if (Folded(nd.name).find(f) != std::string::npos) return true;
            if (Folded(nd.reward).find(f) != std::string::npos) return true;
            for (const auto& id : nd.rewardIds)
                if (FoldedEnglishLabel(id).find(f) != std::string::npos) return true;
        }
        return false;
    }

    // The order of a search's results, by the ids recorded when it started. 0 = term[0], the most important.
    static constexpr int kNoPriority = FR::kNoPriority;
    int NodePriorityIdx(const ChainNode& nd) const { return FR::RewardsPriority(m_searchMatch, nd.rewardIds); }
    // The best priority of a chain's rewards.
    int ChainPriorityIdx(const Chain& ch) const {
        int best = kNoPriority;
        for (size_t i = 1; i < ch.size(); ++i) { int p = NodePriorityIdx(ch[i]); if (p < best) best = p; }
        return best;
    }
    ImU32 RewardColour(const ChainNode& nd) const {
        int p = NodePriorityIdx(nd);
        return (p < kPriorityCount) ? kPriorityPalette[p] : kRewardDefaultCol;
    }

    // Rebuilds m_shownIdx when the chains or the filter text changed; called every frame.
    void EnsureShownIdx() {
        std::string f = FR::FoldCase(m_filter);
        if (!m_shownDirty && f == m_shownFilter) return;
        m_shownIdx.clear();
        m_shownIdx.reserve(m_chains.size());
        if (m_searchMatch.terms.empty()) {
            // The planner's order.
            for (int i = 0; i < (int)m_chains.size(); ++i)
                if (f.empty() || ChainMatches(m_chains[i], f)) m_shownIdx.push_back(i);
        } else {
            // By the most important term a route matches; stable, so routes of one term keep the planner's order. The
            // priority is worked out once per route, not in the comparator.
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
        m_selAnchor = -1;   // a position in the old list
    }

    // Puts picked text into the search box. An active InputText keeps its own edit buffer and writes it back when it
    // deactivates, so a click below the still focused box would lose a plain write to m_searchBuf: DrawWindow writes the
    // pick again for a few frames, after the InputText.
    void SetSearchText(const std::string& s) {
        FR::CopyUtf8(s, m_searchBuf, sizeof(m_searchBuf));
        m_pendingSearch = m_searchBuf; m_pendingFrames = 3;
        SaveSearch();
    }
    // Replaces the term being typed (the text after the last comma).
    void ReplaceActiveTerm(const std::string& label) {
        std::string s = m_searchBuf;
        size_t c = s.find_last_of(',');
        std::string out = (c == std::string::npos) ? std::string() : s.substr(0, c + 1);
        if (!out.empty()) out += " ";
        out += label;
        SetSearchText(out);
    }
    // Adds a term unless it is there already.
    void AppendSearchTerm(const std::string& label) {
        std::string s(FR::TrimText(m_searchBuf));
        if (FR::HasTerm(s, label)) return;
        if (!s.empty()) s += (s.back() == ',') ? " " : ", ";
        s += label;
        SetSearchText(s);
    }

    // The rewards whose label holds the term being typed.
    void DrawRewardAutocomplete(bool inputActive, float width) {
        if (!inputActive) return;
        std::string s = m_searchBuf;
        size_t c = s.find_last_of(',');
        std::string term = FR::FoldCase(FR::TrimText(std::string_view(s).substr(c == std::string::npos ? 0 : c + 1)));
        if (term.empty()) return;
        std::vector<std::pair<const FR::RewardDef*, std::string>> hits;   // the reward and its label
        for (const auto& d : FR::AllRewards()) {
            std::string label = RewardText(d.id);
            // The shown label or the English one, as the search matches.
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

    // Every reward by group, with a filter of its own; "+" adds it to the search.
    void DrawRewardBrowser() {
        if (!m_showBrowse) return;
        ImGui::BeginChild("##fr_browser", ImVec2(0, 220), true);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##fr_browse_filter", Tr("browse_filter_hint"), m_browseFilter, sizeof(m_browseFilter));
        std::string bf = FR::FoldCase(FR::TrimText(m_browseFilter));
        std::string curGroup;
        for (const auto& d : FR::AllRewards()) {
            const std::string label = RewardText(d.id);
            if (!bf.empty() && Folded(label).find(bf) == std::string::npos &&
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
        DrawPoolSection();
    }

    PriceApi::DisplayCurrency Currency() const { return static_cast<PriceApi::DisplayCurrency>(m_prefs.currency); }

    static ImU32 PoolGroupColor(const std::string& group) {
        if (group == "Unique")        return IM_COL32(255, 200, 90, 255);
        if (group == "Omen")          return IM_COL32(200, 130, 255, 255);
        if (group == "Currency")      return IM_COL32(240, 225, 120, 255);
        if (group == "Crafting")      return IM_COL32(120, 210, 255, 255);
        if (group == "Proliferation") return IM_COL32(150, 165, 180, 255);
        return IM_COL32(210, 210, 220, 255);
    }

    // A pool row's value: a price, an amber "~" estimate (FR::PotentialChaos), or "-".
    void DrawValueCell(const FR::PoolRow& r, float divInChaos) {
        if (r.priced || r.potential) {
            float v = (Currency() == PriceApi::DisplayCurrency::Divine)
                    ? (float)(r.chaos / (divInChaos > 0 ? divInChaos : 1.0f))
                    : (float)r.chaos;
            std::string s = PriceApi::FormatPrice(v, Currency());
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

    // Rebuilds m_poolView when the line's weights or the prices changed: a join of 67 rows and a sort, no game read. Empty
    // until Core has read the weights.
    void RefreshPoolView() {
        const auto weights = m_core.Weights();
        const bool loaded = ctx()->Prices.GetStatus().loaded;
        const uint64_t prices = ctx()->Prices.GetRevision();
        if (weights == m_poolWeights && loaded == m_poolBuiltLoaded && prices == m_poolPrices) return;
        m_poolWeights = weights;
        m_poolBuiltLoaded = loaded;
        m_poolPrices = prices;
        m_poolView.clear();
        if (!weights) return;
        std::vector<FR::PoolEntry> entries;
        FR::BuildPool(*weights, entries);
        auto look = [this](const std::string& n) { return (double)ctx()->Prices.LookupPrice(n).chaos; };
        m_poolView = FR::BuildPoolView(entries, look, ctx()->Prices.GetRates().divineInChaos);
        if (!loaded)   // no prices yet: by chance
            std::stable_sort(m_poolView.begin(), m_poolView.end(),
                [](const FR::PoolRow& a, const FR::PoolRow& b) { return a.probability > b.probability; });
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
        const std::string curLbl = std::string((Currency() == PriceApi::DisplayCurrency::Divine)
            ? Tr("currency_divine") : Tr("currency_chaos")) + "###fr_pool_currency";
        if (ImGui::SmallButton(curLbl.c_str())) {
            m_prefs.currency = static_cast<int>((Currency() == PriceApi::DisplayCurrency::Divine)
                           ? PriceApi::DisplayCurrency::Chaos : PriceApi::DisplayCurrency::Divine);
            SavePrefs();
        }
        Tip(Tr("pool_toggle_currency"));

        float divInChaos = ctx()->Prices.GetRates().divineInChaos;
        ImGuiTableFlags tf = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY;
        if (ImGui::BeginTable("##fr_pool_tbl", 3, tf, ImVec2(0, 260))) {
            // A fixed column of width 0 fits its translated header and cells (the table is not resizable).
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

    void DrawFindBestPathBar() {
        const auto& snap = m_core.Snap();
        if (snap.lineSeed == 0) return;
        ImGui::Spacing();
        float avail = ImGui::GetContentRegionAvail().x;
        if (!ctx()->Prices.GetStatus().loaded) {   // the routes are ranked by value
            const char* msg = Tr("bar_prices_loading");
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - ImGui::CalcTextSize(msg).x) * 0.5f);
            ImGui::TextDisabled("%s", msg);
            ImGui::Spacing();
            return;
        }
        float btnW = avail;
        if (avail > 240.0f) btnW = std::max(240.0f, avail * 0.6f);
        float btnH = ImGui::GetFrameHeight() * 1.3f;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (avail - btnW) * 0.5f);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
        bool go = ImGui::Button(TrId("bar_find_best_path"), ImVec2(btnW, btnH));
        ImGui::PopFont();
        if (go) StartSearch("", /*bestValue=*/true);
        Tip(Tr("bar_find_best_path_tip"));
        ImGui::Spacing();
    }

    // One of the host's info windows (PluginInfoWindow.h): the host places it, remembers its place and size in and out of
    // the game, and draws its gear menu. Its Close and the title bar's X clear m_prefs.showWindow, which DrawUI saves.
    // `window` ends the window on every return below.
    void DrawWindow() {
        const auto& snap = m_core.Snap();
        PluginSDK::InfoWindowOptions o;
        o.id = "rewards";
        o.title = "Foretold Rewards";
        o.flags = 0;   // resizable
        o.defaultPos = ImVec2(60.0f, 60.0f);
        o.defaultSize = ImVec2(640.0f, 560.0f);
        ImGui::SetNextWindowBgAlpha(m_prefs.alpha);
        PluginSDK::InfoWindow window(ctx()->Overlay, o, &m_prefs.showWindow);
        if (window.Began()) m_windowDetached = window.Detached();
        if (!window) return;

        { ScopedT _t(m_prof.windowFilter); EnsureShownIdx(); }

        // One row of controls: the search field takes what the others leave.
        ImGuiStyle& st = ImGui::GetStyle();
        const float alphaW = 64.0f;   // the opacity slider
        float reserve = ImGui::CalcTextSize(Tr("window_search")).x + ImGui::CalcTextSize(Tr("window_clear")).x
                      + (ImGui::GetFrameHeight() + ImGui::CalcTextSize(Tr("window_live")).x)   // Live
                      + ImGui::GetFrameHeight()   // the Browse arrow
                      + alphaW
                      + st.FramePadding.x * 4 + st.ItemSpacing.x * 5 + st.ItemInnerSpacing.x + 12.0f;
        float inputW = ImGui::GetContentRegionAvail().x - reserve;
        if (inputW < ImGui::GetFontSize() * 10.0f) inputW = ImGui::GetFontSize() * 10.0f;
        ImGui::SetNextItemWidth(inputW);
        bool go = ImGui::InputTextWithHint("##fr_search", Tr("window_search_hint"), m_searchBuf, sizeof(m_searchBuf), ImGuiInputTextFlags_EnterReturnsTrue);
        bool inputActive = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveSearch();
        // After the InputText, which would otherwise write its own buffer over the pick (SetSearchText).
        if (m_pendingFrames > 0) { FR::CopyUtf8(m_pendingSearch, m_searchBuf, sizeof(m_searchBuf)); --m_pendingFrames; }
        ImGui::SameLine();
        ImGui::BeginDisabled(!FR::HasAnyTerm(m_searchBuf));
        go |= ImGui::Button(TrId("window_search"));
        ImGui::EndDisabled();
        if (go) StartSearch(m_searchBuf);   // Enter in the box too; StartSearch refuses a box without a term
        ImGui::SameLine();
        if (ImGui::Button(TrId("window_clear"))) {   // empties the box, in the file too, and drops the plan
            m_searchBuf[0] = '\0';
            m_pendingFrames = 0;   // a reward picked just before must not come back
            SaveSearch();
            if (m_lockState != LockState::Idle) Unlock();
        }
        ImGui::SameLine();
        if (ImGui::Checkbox(TrId("window_live"), &m_prefs.liveSearch)) SavePrefs();
        Tip(Tr("window_live_tip"));
        ImGui::SameLine();
        if (ImGui::ArrowButton("##fr_browse_toggle", m_showBrowse ? ImGuiDir_Up : ImGuiDir_Down)) m_showBrowse = !m_showBrowse;
        Tip(Tr("window_browse_tip"));
        ImGui::SameLine();
        int alphaPct = (int)(m_prefs.alpha * 100.0f + 0.5f);
        ImGui::SetNextItemWidth(alphaW);
        if (ImGui::SliderInt("##fr_alpha", &alphaPct, 20, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp)) m_prefs.alpha = (float)alphaPct / 100.0f;
        if (ImGui::IsItemDeactivatedAfterEdit()) SavePrefs();
        Tip(Tr("window_opacity_tip"));

        DrawRewardAutocomplete(inputActive, inputW);
        DrawRewardBrowser();
        ImGui::Separator();
        DrawFindBestPathBar();
        ImGui::Separator();

        if (m_lockState == LockState::Idle) {
            ImGui::TextDisabled("%s", Tr("window_idle_hint"));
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
            if (m_prefs.liveSearch && m_appendPending) { ImGui::SameLine(); ImGui::TextDisabled("%s", Tr("window_scanning_new")); }
        }
        else if (!m_planPrefix.empty())   // after picks in the game a lock is the next pick, not the START
            Show(TrF("window_next_pick", { { "map", NameOf(FR::GridFromKey(m_lockedStart)) } }));
        else
            Show(TrF("window_start", { { "map", NameOf(FR::GridFromKey(m_lockedStart)) } }));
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
        if (ImGui::BeginChild("chains", ImVec2(0, 0), true)) {
            if (m_listToTop) { ImGui::SetScrollY(0.0f); m_listToTop = false; }   // a new plan starts at its best route
            float rowH = ImGui::GetTextLineHeight() * 2.0f + 6.0f;
            ImGuiListClipper clip; clip.Begin((int)m_shownIdx.size(), rowH);
            while (clip.Step())
                for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row)
                    DrawChainRow(row);
            clip.End();
        }
        ImGui::EndChild();
    }

    void DrawAllCoords() {   // debug: the grid position over every map on the screen
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        int drawn = 0;
        for (const auto& kv : m_rectByGrid) {
            const Rect& r = kv.second;
            float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f;
            if (cx < 0 || cx > disp.x || cy < 0 || cy > disp.y) continue;   // the rects reach past the screen
            if (++drawn > MAX_COORD_LABELS) break;
            FR::Grid g = FR::GridFromKey(kv.first);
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

        m_routeGrids.clear();
        for (const auto& nd : ch) m_routeGrids.push_back(nd.grid);
        ResolveCentres(m_routeGrids, m_centres);
        const std::vector<Centre>& pts = m_centres;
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
        // A START off the screen: a searched route may be anywhere on the line.
        bool startOnScreen = pts[0].ok && pts[0].c.x >= 0 && pts[0].c.x <= disp.x && pts[0].c.y >= 0 && pts[0].c.y <= disp.y;
        if (!startOnScreen) {
            ImVec2 ctr(disp.x * 0.5f, disp.y * 0.5f);
            if (pts[0].ok) {   // loaded: a line to it and a marker at the edge
                dl->AddLine(ctr, pts[0].c, IM_COL32(90, 220, 255, 220), 2.0f);
                ImVec2 e = pts[0].c; const float m = 26.0f;
                e.x = std::clamp(e.x, m, disp.x - m); e.y = std::clamp(e.y, m, disp.y - m);
                dl->AddCircleFilled(e, 8.0f, IM_COL32(90, 220, 255, 255));
                DrawChip(dl, ImVec2(e.x, e.y - 10.0f), std::string(Tr("route_start")) + " >>", true);
            } else {   // not loaded: its coordinates
                FR::Grid g = FR::GridFromKey(ch[0].grid);
                const std::string text = TrF("route_start_offscreen", { { "x", std::to_string(g.x) }, { "y", std::to_string(g.y) } });
                const char* b = text.c_str();
                ImVec2 ts = ImGui::CalcTextSize(b);
                ImVec2 p(ctr.x - ts.x * 0.5f, ctr.y - 44.0f);
                dl->AddRectFilled(ImVec2(p.x - 5, p.y - 3), ImVec2(p.x + ts.x + 5, p.y + ts.y + 3), IM_COL32(0, 0, 0, 215), 4.0f);
                dl->AddText(p, IM_COL32(120, 220, 255, 255), b);
            }
        }
    }

    // Works out m_variants, only when the selection, the routes or their labels changed.
    void PlanVariants(const std::vector<int>& chains) {
        VariantPlan p;
        p.chains = chains;
        p.version = m_chainsVersion;
        std::unordered_map<uint64_t, size_t> at;   // its place in p.grids
        std::map<uint64_t, std::vector<VarLbl>> perMap;   // the reward chips, one per route
        for (int k = 0; k < (int)chains.size(); ++k) {
            if (chains[k] < 0 || chains[k] >= (int)m_chains.size()) continue;
            const Chain& ch = m_chains[chains[k]];
            if (ch.empty()) continue;
            RouteLine line{ kPalette[k % PALETTE_N], FR::RibbonOffset(k, (int)chains.size()), {} };
            line.at.reserve(ch.size());
            for (size_t i = 0; i < ch.size(); ++i) {
                const auto place = at.emplace(ch[i].grid, p.grids.size());
                if (place.second) p.grids.push_back(ch[i].grid);
                line.at.push_back(place.first->second);
                if (i >= 1 && !ch[i].reward.empty()) perMap[ch[i].grid].push_back(VarLbl{ line.col, &ch[i].reward });
            }
            p.lines.push_back(std::move(line));
        }
        for (auto& kv : perMap) p.chips.push_back(MapChips{ at[kv.first], std::move(kv.second) });
        m_variants = std::move(p);
    }

    void DrawAllVariants(const std::vector<int>& chains) {
        if (chains.empty()) return;
        if (m_variants.version != m_chainsVersion || m_variants.chains != chains) PlanVariants(chains);
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        ResolveCentres(m_variants.grids, m_centres);

        int offscreen = 0;
        for (const RouteLine& line : m_variants.lines) {
            const Centre& start = m_centres[line.at[0]];
            if (!start.ok || start.c.x < 0 || start.c.x > disp.x || start.c.y < 0 || start.c.y > disp.y)
                ++offscreen;
            for (size_t i = 1; i < line.at.size(); ++i) {
                const Centre& from = m_centres[line.at[i - 1]];
                const Centre& to = m_centres[line.at[i]];
                if (!from.ok || !to.ok) continue;
                ImVec2 a = from.c, b = to.c;
                float dx = b.x - a.x, dy = b.y - a.y, len = std::sqrt(dx * dx + dy * dy);
                if (len > 0.001f) { float nx = -dy / len * line.offset, ny = dx / len * line.offset; a.x += nx; a.y += ny; b.x += nx; b.y += ny; }
                dl->AddLine(a, b, line.col, 2.5f);
            }
            for (size_t g : line.at)
                if (m_centres[g].ok) dl->AddCircleFilled(m_centres[g].c, 4.0f, line.col);
        }

        for (const MapChips& m : m_variants.chips) {
            const Centre& at = m_centres[m.at];
            if (!at.ok || at.c.x < -60 || at.c.x > disp.x + 60 || at.c.y < -60 || at.c.y > disp.y + 60) continue;
            DrawStackedChips(dl, at.c, m.labels);
        }

        std::string hdr = TrF("variants_selected", { { "count", std::to_string(chains.size()) } });
        if (offscreen) hdr += std::string("  ") + Tr("variants_some_offscreen");
        dl->AddText(ImVec2(12, 86), IM_COL32(220, 220, 235, 255), hdr.c_str());
    }

    FR::Core m_core;
    // The reward pool of the Prices tab.
    std::vector<FR::PoolRow> m_poolView;
    std::shared_ptr<const FR::LineWeights> m_poolWeights;   // what the rows were built from
    bool     m_poolBuiltLoaded = false;
    uint64_t m_poolPrices = 0;                 // PricesService::GetRevision
    bool m_debug = false, m_debugAllCoords = false;   // never saved: off at every start
    bool m_windowDetached = false;   // last frame the window was out of the game (its gear: Game overlay mode off)

    // For the Performance tab. CSR = ComputeScreenRect, a rect of a batch counted as one.
    Prof m_prof;
    int  m_csrThisFrame = 0;
    int  m_csrLastFrame = 0;
    int  m_csrInLastRebuild = 0;
    int  m_rebuildCount = 0;       // since the tab's Reset
    std::atomic<int> m_lastExplored{ 0 }, m_lastEmitted{ 0 };

    FR::AtlasTransform m_xform;          // derived again whenever the rects are rebuilt
    static constexpr double XFORM_MAX_RESIDUAL = 3.0;  // px; a worse fit is not used

    std::map<uint64_t, Rect> m_rectByGrid;
    bool m_rectsFresh = false;
    bool m_rectsAll = false;                  // the rects cover every loaded map, not only the offered ones
    std::vector<uint64_t> m_rectsOffered;     // the offered maps they were built for (sorted)
    uint64_t m_refGrid = 0;
    ImVec2 m_lastRefPos{};
    std::chrono::steady_clock::time_point m_lastMove{};
    std::unordered_map<uint64_t, std::string> m_nameCache;   // map names of the line m_namesLine
    uint32_t m_namesLine = 0;

    LockState m_lockState = LockState::Idle;
    uint64_t  m_lockedStart = 0;
    uint32_t  m_lockedSeed = 0;
    bool      m_comboPrev = false, m_escPrev = false;
    std::vector<Chain> m_chains;
    std::vector<int> m_selectedChains;    // indices into m_chains in the order of selection, which gives the colours
    int              m_selAnchor = -1;    // position in m_shownIdx of the last click, where a Shift range begins
    char      m_filter[256] = { 0 };

    uint64_t  m_chainsVersion = 1;        // moves with every change of m_chains or its labels (ChainsChanged)
    VariantPlan m_variants;               // what the selection draws while several routes are selected
    std::vector<uint64_t>  m_routeGrids;  // per-frame scratch, kept to reuse its memory
    std::vector<uintptr_t> m_centreAddrs;
    std::vector<Centre>    m_centres;

    std::vector<int> m_shownIdx;          // the listed routes: indices into m_chains, filtered and ordered (EnsureShownIdx)
    bool m_listToTop    = false;          // a new plan's list has not been drawn yet
    bool m_shownDirty   = true;
    std::string m_shownFilter;            // the folded filter m_shownIdx was made for
    std::unordered_map<std::string, std::string> m_foldCache;   // Folded(): text -> FR::FoldCase(text), drawing thread

    // config/*.txt next to the DLL
    FR::Prefs         m_prefs;                 // the settings the controls change
    FR::Prefs         m_prefsSaved;            // ... as the file has them, or as they were when it could not be read
    FR::MapNameList   m_exclNames;
    std::set<int>     m_exclBiomes;
    FR::SettingsFile  m_prefsFile, m_searchFile, m_mapsFile, m_biomesFile;
    bool m_configLoaded = false;
    char m_exclAddBuf[192] = { 0 };            // a map name in any game language (three bytes a letter in Thai)

    bool m_isSearchResult = false;   // the plan is a search or Find best path, not a lock
    char m_searchBuf[512] = { 0 };
    bool m_showBrowse = false;
    char m_browseFilter[64] = { 0 };
    std::string m_pendingSearch;        // see SetSearchText
    int m_pendingFrames = 0;
    std::string m_searchTermsDisplay;               // the terms as typed, "" for Find best path
    bool m_searchBestValue = false;                 // the plan is Find best path
    uint64_t m_chainsRevision = 0;                  // I18n::Revision() the chain labels were made in
    std::atomic<int> m_searchProgress{ 0 };
    std::atomic<int> m_searchTotal{ 0 };
    bool m_searchSession = false;                   // a search by terms is shown, which the live search may append to
    FR::SearchMatch m_searchMatch;                  // no terms for a lock and for Find best path
    FR::StartLedger m_starts;                       // the offered maps the live search has planned from or refused
    std::unordered_set<std::string> m_chainKeys;    // ChainKey of every route in m_chains: an append adds none twice
    bool m_appendPending = false;                   // the job in flight appends to m_chains

    std::thread m_worker;
    std::atomic<int> m_workerFaults{ 0 };   // failed jobs, for the Performance tab
    FR::JobMailbox<WorkerInput, JobResult> m_jobs;
    int m_cutAtEdge = 0;                            // branches the shown plan cut at the loaded edge
    std::unordered_set<uint64_t> m_cutStarts;       // the offered maps among them, until their region loads
    std::vector<uint64_t> m_planPrefix;             // the player's picks (selVecB) the shown plan started from
    std::shared_ptr<const FR::LineWeights> m_planWeights;   // the weights the shown plan was made with

    bool m_haveTime = false;
    std::chrono::steady_clock::time_point m_lastSnap{};
};

extern "C" PLUGIN_API Plugin* CreatePlugin() { return new ForetoldRewardsPlugin(); }
extern "C" PLUGIN_API void DestroyPlugin(Plugin* p) { delete p; }

// Checked by the host before CreatePlugin and read by the publish tool.
POEFIXER_PLUGIN_INFO(
    "ForetoldRewards",
    "Foretold Rewards",
    "1.1.1",
    "POEFixer",
    "Shows the priced rewards the Rite of the Nameless can offer on each atlas map, so you can plan your route before you run it.")
