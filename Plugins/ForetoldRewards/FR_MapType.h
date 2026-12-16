// FR_MapType.h — a map's EndgameMaps type, read the way the game's Rite check reads it (pure: every
// read goes through a callback; test/test_maptype.cpp runs it on bytes captured from PoE2 1.0.0.4.3).
//
// The game (1.0): `row = *(node + 0x310); if (!row || *(u32*)(row + 0x7C)) refuse`. node+0x310 is the
// EndgameMaps row (the host's profile calls the field
// WorldAreaRowPtr: its name read walks row -> +0 WorldAreas row -> +8 name). row+0x7C is EndgameMaps
// Col9, a map-type enum: 0 = a regular map; 1 unique, 3 hideout, 5 citadel, 6 tower, 13 gateway/halls,
// 14 Precipice-like, 15 Player Hideout, 16 Conquerors site, 17 Recruitment Outpost, ...
//
// The node offset moves with patches, so it is found at run time: the one offset in the scan window
// whose chain reads the very name the host returns for every sample node. The column offset is a
// table layout fact: tools/foretold_special_maps.py --check pins it against the unpack. A reading is
// trusted only while every map the game offers (selVecA: STARTs, or the next picks) reads type 0.
#pragma once

#include "FR_Route.h"

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace FR {

constexpr uint32_t kMapTypeColumn   = 0x7C;    // EndgameMaps.Col9 (u32)
constexpr int      kRowPtrScanFirst = 0x200;   // node UI element offsets searched for the row pointer
constexpr int      kRowPtrScanLast  = 0x5F8;   // (1.0: 0x310; 0.5.x: 0x2F0)
constexpr uint32_t kMaxMapType      = 63;      // a larger value is no map type: the reading is wrong
constexpr int      kReadsForSpecial = 200;     // this many readings with no special map: a wrong place
                                               // (1.0: 197 of 1118 loaded maps are special, 20-33% per area)

using MemRead = std::function<bool(uintptr_t addr, void* buf, size_t size)>;

inline bool MtHeapish(uintptr_t p) { return p > 0x10000 && p < 0x00007FFFFFFFFFFFull; }

inline bool MtReadPtr(const MemRead& rd, uintptr_t addr, uintptr_t& out) {
    out = 0;
    return rd && rd(addr, &out, sizeof(out)) && MtHeapish(out);
}

// Does the EndgameMaps row at `row` name `expected`? (row -> +0 WorldAreas row -> +8 wchar_t* name)
inline bool RowNamesMap(const MemRead& rd, uintptr_t row, const std::wstring& expected) {
    if (expected.empty()) return false;
    uintptr_t wa = 0, text = 0;
    if (!MtReadPtr(rd, row, wa) || !MtReadPtr(rd, wa + 8, text)) return false;
    std::vector<wchar_t> buf(expected.size() + 1, L'\0');
    if (!rd(text, buf.data(), buf.size() * sizeof(wchar_t))) return false;
    return buf.back() == L'\0' && std::wmemcmp(buf.data(), expected.data(), expected.size()) == 0;
}

// The node UI element offset of the EndgameMaps row pointer: the one offset in the window whose chain
// names every sample (ui address, the host's name for it). -1 when fewer than three samples have a
// name, no offset fits all of them, or more than one does.
inline int CalibrateRowOffset(const MemRead& rd,
                              const std::vector<std::pair<uintptr_t, std::wstring>>& samples) {
    std::vector<std::pair<uintptr_t, std::wstring>> named;
    for (const auto& s : samples) if (MtHeapish(s.first) && !s.second.empty()) named.push_back(s);
    if (named.size() < 3 || !rd) return -1;
    constexpr size_t span = static_cast<size_t>(kRowPtrScanLast - kRowPtrScanFirst + 8);
    std::vector<std::vector<uintptr_t>> blocks;
    for (const auto& s : named) {
        std::vector<uintptr_t> b(span / sizeof(uintptr_t), 0);
        if (!rd(s.first + kRowPtrScanFirst, b.data(), span)) return -1;
        blocks.push_back(std::move(b));
    }
    int found = -1;
    for (size_t slot = 0; slot < blocks[0].size(); ++slot) {
        bool all = true;
        for (size_t i = 0; i < named.size() && all; ++i) {
            const uintptr_t row = blocks[i][slot];
            all = MtHeapish(row) && RowNamesMap(rd, row, named[i].second);
        }
        if (!all) continue;
        if (found >= 0) return -1;   // two offsets name every sample: no decision
        found = kRowPtrScanFirst + static_cast<int>(slot * sizeof(uintptr_t));
    }
    return found;
}

// The raw map-type value at a node (kMapTypeNoRow: the node has no row; kMapTypeUnknown: unreadable).
// A value above kMaxMapType is returned as it is, for the caller's plausibility check.
inline long long ReadMapTypeRaw(const MemRead& rd, uintptr_t ui, int rowOffset) {
    if (!rd || !MtHeapish(ui) || rowOffset < 0) return kMapTypeUnknown;
    uintptr_t row = 0;
    if (!rd(ui + static_cast<uintptr_t>(rowOffset), &row, sizeof(row))) return kMapTypeUnknown;
    if (row == 0) return kMapTypeNoRow;
    if (!MtHeapish(row)) return kMapTypeUnknown;
    uint32_t t = 0;
    if (!rd(row + kMapTypeColumn, &t, sizeof(t))) return kMapTypeUnknown;
    return static_cast<long long>(t);
}

// Whether a batch of readings can be trusted: no value out of range, at least one map read, most
// loaded maps regular, every map the game offers right now (selVecA) regular, and, once many maps are
// read, at least one special map among them (a new all-zero column or a stale offset reads 0 everywhere).
struct MapTypeCheck {
    int read = 0;              // maps with a value (row or no row)
    int regular = 0;           // ... of type 0
    int outOfRange = 0;        // values above kMaxMapType
    int offered = 0;           // offered maps (selVecA) with a value
    int offeredIrregular = 0;  // ... not of type 0: the game never offers those
};
inline void NoteMapType(MapTypeCheck& c, long long raw, bool offered) {
    if (raw == kMapTypeUnknown) return;
    ++c.read;
    if (raw > static_cast<long long>(kMaxMapType)) { ++c.outOfRange; return; }
    if (raw == kMapTypeRegular) ++c.regular;
    if (offered) {
        ++c.offered;
        if (raw != kMapTypeRegular) ++c.offeredIrregular;
    }
}
inline bool MapTypesPlausible(const MapTypeCheck& c) {
    if (c.read <= 0 || c.outOfRange != 0 || c.offeredIrregular != 0 || c.regular * 2 < c.read) return false;
    return c.read < kReadsForSpecial || c.regular < c.read;
}

} // namespace FR
