// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace zoot::dialogueMerge {
using Bytes = std::vector<std::uint8_t>;
using Files = std::map<std::string, Bytes>;
struct Layer {
    std::string name;
    Files files;
};

inline constexpr char DictionaryPath[] = "Pack/ZsDic.pack.zs";
inline constexpr char GameDataPath[] = "GameData/GameDataList.Product.110.byml.zs";
inline constexpr char ResourcePath[] =
    "System/Resource/ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs";

// Returns a higher-priority, in-memory layer. Throws on an ambiguous or unsupported edit.
Files Merge(const Bytes& dictionaries, const Files& stock, const std::vector<Layer>& layers);
} // namespace zoot::dialogueMerge
