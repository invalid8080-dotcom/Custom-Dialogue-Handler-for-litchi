// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods/CustomDialogueMerge.h"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <zstd.h>

namespace zoot::dialogueMerge {
namespace {
using View = std::span<const std::uint8_t>;
using Number = std::uint32_t;
constexpr std::size_t MaxFile = 64 * 1024 * 1024;

void Require(bool condition, std::string message) {
    if (!condition) {
        throw std::runtime_error(std::move(message));
    }
}

View Slice(View data, std::size_t offset, std::size_t size) {
    Require(offset <= data.size() && size <= data.size() - offset, "truncated file");
    return data.subspan(offset, size);
}

Number Read(View bytes, std::size_t at, unsigned count = 4, bool big = false) {
    const auto data = Slice(bytes, at, count);
    Number value = 0;
    for (unsigned i = 0; i < count; ++i) {
        value = (value << 8) | data[big ? i : count - 1 - i];
    }
    return value;
}

void Put(Bytes& bytes, std::size_t at, Number value, unsigned count = 4, bool big = false) {
    Require(at <= bytes.size() && count <= bytes.size() - at, "invalid write offset");
    for (unsigned i = 0; i < count; ++i) {
        bytes[at + (big ? count - 1 - i : i)] = static_cast<std::uint8_t>(value >> (i * 8));
    }
}

void Add(Bytes& bytes, Number value, unsigned count = 4, bool big = false) {
    const auto at = bytes.size();
    bytes.resize(at + count);
    Put(bytes, at, value, count, big);
}

void Add(Bytes& bytes, View data) {
    Require(bytes.size() <= MaxFile && data.size() <= MaxFile - bytes.size(), "resource too large");
    bytes.insert(bytes.end(), data.begin(), data.end());
}

void Add(Bytes& bytes, std::string_view text) {
    Add(bytes, View(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

std::size_t Align(std::size_t size, std::size_t alignment) {
    return (size + alignment - 1) & ~(alignment - 1);
}

bool Tag(View bytes, std::size_t offset, std::string_view tag) {
    return std::ranges::equal(Slice(bytes, offset, tag.size()), tag,
                             [](auto a, auto b) { return a == static_cast<std::uint8_t>(b); });
}

std::string Text(View bytes, std::size_t offset, std::size_t length) {
    const auto data = Slice(bytes, offset, length);
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::string CText(View bytes, std::size_t offset) {
    const auto tail = Slice(bytes, offset, bytes.size() - std::min(offset, bytes.size()));
    const auto end = std::ranges::find(tail, 0);
    Require(end != tail.end(), "unterminated name");
    return Text(bytes, offset, end - tail.begin());
}

Number Hash(std::string_view text, Number factor) {
    Number hash = 0;
    for (auto byte : text) {
        hash = hash * factor + static_cast<std::uint8_t>(byte);
    }
    return hash;
}

struct Archive {
    Files members;
    std::map<std::string, std::size_t> alignments;
    std::size_t alignment = 4;
};

std::size_t Alignment(std::size_t offset) {
    return offset ? std::min<std::size_t>(8192, std::size_t{1} << std::countr_zero(offset)) : 8192;
}

Archive ReadArchive(View bytes) {
    Require(Tag(bytes, 0, "SARC") && Read(bytes, 4, 2) == 20 && Read(bytes, 6, 2) == 0xfeff &&
                Read(bytes, 8) == bytes.size() && Read(bytes, 16, 2) == 0x100 &&
                Tag(bytes, 20, "SFAT") && Read(bytes, 24, 2) == 12 && Read(bytes, 28) == 101,
            "unsupported SARC format");
    const auto data = std::size_t{Read(bytes, 12)};
    const auto count = Read(bytes, 26, 2);
    const auto nameHeader = 32 + 16 * count;
    const auto names = nameHeader + 8;
    Require(data >= names && data <= bytes.size() && Tag(bytes, nameHeader, "SFNT") &&
                Read(bytes, nameHeader + 4, 2) == 8,
            "invalid SARC tables");
    const auto nameTable = Slice(bytes, names, data - names);
    Archive archive;
    archive.alignment = Alignment(data);
    for (Number i = 0; i < count; ++i) {
        const auto node = 32 + 16 * i;
        const auto attributes = Read(bytes, node + 4);
        Require((attributes >> 24) == 1, "unnamed SARC entry");
        const auto name = CText(nameTable, 4 * (attributes & 0xffffff));
        const auto first = std::size_t{Read(bytes, node + 8)};
        const auto end = std::size_t{Read(bytes, node + 12)};
        Require(end >= first && Read(bytes, node) == Hash(name, 101), "invalid SARC entry");
        auto entry = Slice(bytes, data + first, end - first);
        Require(archive.members.emplace(name, Bytes(entry.begin(), entry.end())).second,
                "duplicate SARC entry " + name);
        archive.alignments[name] = Alignment(data + first);
    }
    return archive;
}

Bytes WriteArchive(const Archive& archive) {
    std::vector<std::string_view> order;
    for (const auto& [name, _] : archive.members) {
        order.push_back(name);
    }
    Require(order.size() <= 65535, "too many SARC members");
    std::ranges::stable_sort(order, {}, [](auto name) { return Hash(name, 101); });
    Bytes names;
    std::vector<Number> nameOffsets;
    for (auto name : order) {
        nameOffsets.push_back(static_cast<Number>(names.size() / 4));
        Add(names, name);
        names.resize(Align(names.size() + 1, 4));
    }
    const auto data = Align(40 + order.size() * 16 + names.size(), archive.alignment);
    Bytes output(data);
    Bytes header;
    Add(header, "SARC");
    Add(header, 20, 2);
    Add(header, 0xfeff, 2);
    Add(header, 0);
    Add(header, static_cast<Number>(data));
    Add(header, 0x100, 2);
    Add(header, 0, 2);
    Add(header, "SFAT");
    Add(header, 12, 2);
    Add(header, static_cast<Number>(order.size()), 2);
    Add(header, 101);
    for (std::size_t i = 0; i < order.size(); ++i) {
        const std::string name(order[i]);
        const auto align = archive.alignments.contains(name) ? archive.alignments.at(name) : 4;
        output.resize(Align(output.size(), align));
        Add(header, Hash(name, 101));
        Add(header, 0x01000000 | nameOffsets[i]);
        Add(header, static_cast<Number>(output.size() - data));
        Add(output, archive.members.at(name));
        Add(header, static_cast<Number>(output.size() - data));
    }
    Add(header, "SFNT");
    Add(header, 8, 2);
    Add(header, 0, 2);
    Add(header, names);
    std::ranges::copy(header, output.begin());
    Put(output, 8, static_cast<Number>(output.size()));
    return output;
}

struct Messages {
    Bytes header;
    Files lines;
    std::vector<std::string> order;
    Number buckets = 0;
};

Messages ReadMessages(View bytes) {
    Require(Tag(bytes, 0, "MsgStdBn") && Read(bytes, 8, 2) == 0xfeff &&
                Read(bytes, 12, 1) == 0 && Read(bytes, 13, 1) == 3 && Read(bytes, 14, 2) == 2 &&
                Read(bytes, 18) == bytes.size() && Tag(bytes, 32, "LBL1"),
            "unsupported MSBT format");
    const auto labelSize = Read(bytes, 36);
    const auto labels = Slice(bytes, 48, labelSize);
    const auto textAt = Align(48 + labelSize, 16);
    Require(Tag(bytes, textAt, "TXT2"), "missing MSBT text section");
    const auto text = Slice(bytes, textAt + 16, Read(bytes, textAt + 4));
    const auto count = Read(text, 0);
    Require(count <= (text.size() - 4) / 4, "invalid MSBT string count");
    Messages messages;
    messages.header.assign(bytes.begin(), bytes.begin() + 32);
    messages.buckets = Read(labels, 0);
    Require(messages.buckets > 0 && messages.buckets <= (labels.size() - 4) / 8,
            "invalid MSBT bucket count");
    messages.order.resize(count);
    for (Number i = 0; i < messages.buckets; ++i) {
        const auto entries = Read(labels, 4 + i * 8);
        std::size_t at = Read(labels, 8 + i * 8);
        for (Number j = 0; j < entries; ++j) {
            const auto length = Read(labels, at, 1);
            const auto name = Text(labels, at + 1, length);
            at += 1 + length;
            const auto index = Read(labels, at);
            at += 4;
            Require(!name.empty() && index < count && messages.order[index].empty() &&
                        Hash(name, 0x492) % messages.buckets == i,
                    "unsupported MSBT label");
            const auto offset = Read(text, 4 + index * 4);
            const auto end = index + 1 == count ? text.size() : Read(text, 8 + index * 4);
            Require(offset >= 4 + 4 * count && end > offset, "invalid MSBT string extent");
            const auto line = Slice(text, offset, end - offset);
            Require(line.back() == 0, "unterminated MSBT string");
            Require(messages.lines.emplace(name, Bytes(line.begin(), line.end())).second,
                    "duplicate MSBT label " + name);
            messages.order[index] = name;
        }
    }
    Require(messages.lines.size() == count, "unlabelled MSBT strings");
    return messages;
}

Bytes WriteMessages(const Messages& messages) {
    Bytes labels(4 + messages.buckets * 8);
    Put(labels, 0, messages.buckets);
    std::vector<std::vector<Number>> buckets(messages.buckets);
    Bytes text(4 + 4 * messages.order.size());
    Put(text, 0, static_cast<Number>(messages.order.size()));
    for (Number i = 0; i < messages.order.size(); ++i) {
        const auto& name = messages.order[i];
        buckets[Hash(name, 0x492) % messages.buckets].push_back(i);
        Put(text, 4 + 4 * i, static_cast<Number>(text.size()));
        Add(text, messages.lines.at(name));
    }
    for (Number bucket = 0; bucket < buckets.size(); ++bucket) {
        Put(labels, 4 + 8 * bucket, static_cast<Number>(buckets[bucket].size()));
        Put(labels, 8 + 8 * bucket, static_cast<Number>(labels.size()));
        for (auto index : buckets[bucket]) {
            const auto& name = messages.order[index];
            Add(labels, static_cast<Number>(name.size()), 1);
            Add(labels, name);
            Add(labels, index);
        }
    }
    Bytes output = messages.header;
    const auto section = [&](std::string_view tag, const Bytes& contents) {
        Add(output, tag);
        Add(output, static_cast<Number>(contents.size()));
        output.resize(output.size() + 8);
        Add(output, contents);
        output.resize(Align(output.size(), 16), 0xab);
    };
    section("LBL1", labels);
    section("TXT2", text);
    Put(output, 18, static_cast<Number>(output.size()));
    return output;
}

bool Equals(const Files& files, const std::string& key, const Bytes& bytes) {
    const auto found = files.find(key);
    return found != files.end() && found->second == bytes;
}

Bytes MergeMessageFile(const Bytes& base, const Bytes& prior, const Bytes& next) {
    const auto stock = ReadMessages(base);
    auto merged = ReadMessages(prior);
    const auto incoming = ReadMessages(next);
    for (const auto& [name, _] : stock.lines) {
        Require(merged.lines.contains(name) && incoming.lines.contains(name),
                "removed message label " + name);
    }
    for (const auto& name : incoming.order) {
        const auto& edit = incoming.lines.at(name);
        if (Equals(stock.lines, name, edit) || Equals(merged.lines, name, edit)) {
            continue;
        }
        if (auto existing = merged.lines.find(name); existing != merged.lines.end()) {
            Require(Equals(stock.lines, name, existing->second), "both change message label " + name);
            existing->second = edit;
        } else {
            merged.order.push_back(name);
            merged.lines.emplace(name, edit);
        }
    }
    return WriteMessages(merged);
}

void MergeArchive(const Archive& stock, Archive& merged, const Archive& incoming) {
    for (const auto& [name, _] : stock.members) {
        Require(incoming.members.contains(name), "removed archive member " + name);
    }
    for (const auto& [name, edit] : incoming.members) {
        if (Equals(stock.members, name, edit) || Equals(merged.members, name, edit)) {
            continue;
        }
        if (auto prior = merged.members.find(name);
            prior != merged.members.end() && !Equals(stock.members, name, prior->second)) {
            Require(stock.members.contains(name) && name.ends_with(".msbt"),
                    "both change archive member " + name);
            try {
                prior->second = MergeMessageFile(stock.members.at(name), prior->second, edit);
            } catch (const std::runtime_error& error) {
                throw std::runtime_error(name + ": " + error.what());
            }
        } else {
            merged.members[name] = edit;
            merged.alignments[name] = incoming.alignments.at(name);
        }
    }
}

Bytes Unpack(const Bytes& packed, const std::map<Number, Bytes>& dictionaries) {
    const auto size = ZSTD_getFrameContentSize(packed.data(), packed.size());
    Require(size <= MaxFile, "unsupported zstd frame size");
    const auto id = ZSTD_getDictID_fromFrame(packed.data(), packed.size());
    const auto dictionary = dictionaries.find(id);
    Require(id == 0 || dictionary != dictionaries.end(), "missing zstd dictionary");
    const auto context = std::unique_ptr<ZSTD_DCtx, decltype(&ZSTD_freeDCtx)>(
        ZSTD_createDCtx(), ZSTD_freeDCtx);
    Require(context != nullptr, "could not create zstd decoder");
    Bytes raw(static_cast<std::size_t>(size));
    const auto decoded = ZSTD_decompress_usingDict(context.get(), raw.data(), raw.size(),
        packed.data(), packed.size(), id ? dictionary->second.data() : nullptr,
        id ? dictionary->second.size() : 0);
    Require(decoded == size, "could not decompress resource");
    return raw;
}

Bytes Pack(const Bytes& raw, const Bytes& model, const std::map<Number, Bytes>& dictionaries) {
    const auto id = ZSTD_getDictID_fromFrame(model.data(), model.size());
    const auto context = std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)>(
        ZSTD_createCCtx(), ZSTD_freeCCtx);
    Require(context != nullptr && raw.size() <= MaxFile, "could not encode resource");
    const auto& dictionary = id ? dictionaries.at(id) : Bytes{};
    Bytes output(ZSTD_compressBound(raw.size()));
    const auto size = ZSTD_compress_usingDict(context.get(), output.data(), output.size(), raw.data(),
                                             raw.size(), dictionary.data(), dictionary.size(), 5);
    Require(!ZSTD_isError(size), "could not compress resource");
    output.resize(size);
    return output;
}

Number Crc(std::string_view path) {
    if (path.ends_with(".zs")) {
        path.remove_suffix(3);
    }
    Number value = 0xffffffff;
    for (auto ch : path) {
        value ^= static_cast<std::uint8_t>(ch);
        for (unsigned bit = 0; bit < 8; ++bit) {
            value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
        }
    }
    return ~value;
}

struct Resources {
    Bytes header;
    std::map<Number, Number> entries;
    Bytes names;
};

Resources ReadResources(View bytes) {
    Require(Tag(bytes, 0, "RESTBL") && Read(bytes, 6) == 1, "unsupported resource table");
    const auto width = std::size_t{Read(bytes, 10)};
    const auto count = Read(bytes, 14);
    const auto named = Read(bytes, 18);
    Require(count <= (bytes.size() - 22) / 8 && width < MaxFile, "invalid resource table");
    const auto entriesEnd = 22 + 8 * count;
    Require((bytes.size() - entriesEnd) % (width + 4) == 0 &&
                (bytes.size() - entriesEnd) / (width + 4) == named, "invalid named resources");
    Resources resources;
    resources.header.assign(bytes.begin(), bytes.begin() + 22);
    for (std::size_t offset = 22; offset < entriesEnd; offset += 8) {
        Require(resources.entries.emplace(Read(bytes, offset), Read(bytes, offset + 4)).second,
                "duplicate resource hash");
    }
    resources.names.assign(bytes.begin() + entriesEnd, bytes.end());
    return resources;
}

Bytes WriteResources(const Resources& resources) {
    Bytes output = resources.header;
    Put(output, 14, static_cast<Number>(resources.entries.size()));
    for (const auto& [key, size] : resources.entries) {
        Add(output, key);
        Add(output, size);
    }
    Add(output, resources.names);
    return output;
}

struct GameData {
    View bytes;
    std::vector<std::string> keys;
    std::map<std::string, std::size_t> tables, metadata;

    explicit GameData(View input) : bytes(input) {
        Require(Tag(bytes, 0, "BY") && Read(bytes, 2, 2, true) == 7, "unsupported GameData BYML");
        const auto keyTable = Read(bytes, 4, 4, true);
        Require(Read(bytes, keyTable, 1) == 0xc2, "invalid BYML keys");
        const auto length = Count(keyTable);
        for (Number i = 0; i < length; ++i) {
            keys.push_back(CText(bytes, keyTable + std::size_t{Read(bytes, keyTable + 4 + 4 * i, 4, true)}));
        }
        const auto root = Fields(Read(bytes, 12, 4, true));
        tables = Fields(Word(root.at("Data")));
        metadata = Fields(Word(root.at("MetaData")));
    }

    Number Word(std::size_t at) const { return Read(bytes, at, 4, true); }
    Number Count(std::size_t at) const { return Read(bytes, at + 1, 3, true); }

    std::map<std::string, std::size_t> Fields(std::size_t at) const {
        Require(Read(bytes, at, 1) == 0xc1, "invalid BYML map");
        const auto length = Count(at);
        std::map<std::string, std::size_t> names;
        for (Number i = 0; i < length; ++i) {
            const auto field = at + 4 + 8 * i;
            const auto key = Read(bytes, field, 3, true);
            Require(key < keys.size() && names.emplace(keys[key], field + 4).second, "invalid BYML field");
        }
        return names;
    }

    std::vector<Number> Array(std::size_t field, Number kind) const {
        const auto at = std::size_t{Word(field)};
        Require(Read(bytes, at, 1) == 0xc0, "invalid BYML array");
        const auto length = Count(at);
        const auto values = at + 4 + Align(length, 4);
        std::vector<Number> result;
        for (Number i = 0; i < length; ++i) {
            Require(Read(bytes, at + 4 + i, 1) == kind, "unexpected BYML array type");
            result.push_back(Word(values + 4 * i));
        }
        return result;
    }

    std::array<std::size_t, 4> SaveMetadata() const {
        return {metadata.at("AllDataSaveOffset"), metadata.at("AllDataSaveSize"),
                Word(metadata.at("SaveDataOffsetPos")) + 8u, Word(metadata.at("SaveDataSize")) + 8u};
    }
};

using ScalarEdits = std::array<std::map<Number, Bytes>, 2>;
constexpr std::array<std::string_view, 2> ScalarTypes{"Bool", "Int"};

ScalarEdits ReadScalarEdits(const GameData& stock, const Bytes& original, const Bytes& bytes) {
    ScalarEdits additions;
    const GameData mod(bytes);
    Require(mod.keys == stock.keys && mod.tables == stock.tables && mod.metadata == stock.metadata &&
                bytes.size() >= original.size(),
            "unsupported GameData layout changes");
    Bytes normalized(bytes.begin(), bytes.begin() + original.size());
    Number growth = 0;
    for (std::size_t i = 0; i < ScalarTypes.size(); ++i) {
        const auto field = stock.tables.at(std::string(ScalarTypes[i]));
        const auto base = stock.Array(field, 0xc1);
        const auto records = mod.Array(field, 0xc1);
        Require(records.size() >= base.size() && std::ranges::equal(base, std::span(records).first(base.size())),
                "changed stock GameData entries");
        Put(normalized, field, stock.Word(field), 4, true);
        for (auto pointer : std::span(records).subspan(base.size())) {
            Require(pointer >= original.size(), "GameData record overlaps stock data");
            const auto fields = mod.Fields(pointer);
            Require(fields.size() == 4 && fields.contains("Hash") && fields.contains("DefaultValue") &&
                        fields.contains("SaveFileIndex") && fields.contains("ResetTypeValue"),
                    "unsupported GameData record");
            for (const auto& [_, offset] : fields) {
                const auto kind = Read(bytes, offset - 1, 1);
                Require(kind == 0xd0 || kind == 0xd1 || kind == 0xd3, "non-scalar GameData record");
            }
            const auto slot = mod.Word(fields.at("SaveFileIndex"));
            Require(slot == 0 || slot == 0xffffffff, "unsupported GameData save slot");
            growth += slot == 0 ? 8 : 0;
            const auto hash = mod.Word(fields.at("Hash"));
            const auto data = Slice(bytes, pointer, 4 + 8 * fields.size());
            Require(additions[i].try_emplace(hash, data.begin(), data.end()).second,
                    "duplicate GameData hash " + std::to_string(hash));
        }
    }
    for (auto offset : stock.SaveMetadata()) {
        Require(mod.Word(offset) == stock.Word(offset) + growth, "unexpected GameData save metadata changes");
        Put(normalized, offset, stock.Word(offset), 4, true);
    }
    Require(normalized == original, "unsupported edits to other GameData tables");
    return additions;
}

Bytes MergeGameData(const Bytes& original, const std::vector<Bytes>& edits) {
    const GameData stock(original);
    ScalarEdits additions;
    const Bytes* primary = &original;

    for (const auto& bytes : edits) {
        ScalarEdits delta;
        try {
            delta = ReadScalarEdits(stock, original, bytes);
        } catch (const std::runtime_error&) {
            // A single full GameData replacement can be the base for additive records.
            // Two full replacements require an explicit merge of their non-scalar tables.
            Require(primary == &original, "multiple mods replace non-additive GameData");
            const GameData candidate(bytes);
            Require(candidate.keys == stock.keys, "incompatible GameData key table");
            primary = &bytes;
            continue;
        }
        for (std::size_t i = 0; i < additions.size(); ++i) {
            for (auto& [hash, record] : delta[i]) {
                const auto [where, inserted] = additions[i].try_emplace(hash, record);
                Require(inserted || where->second == record,
                        "both change GameData hash " + std::to_string(hash));
            }
        }
    }

    const GameData target(*primary);
    Bytes output = *primary;
    output.resize(Align(output.size(), 4));
    Number growth = 0;
    for (std::size_t i = 0; i < ScalarTypes.size(); ++i) {
        if (additions[i].empty()) {
            continue;
        }
        const auto field = target.tables.at(std::string(ScalarTypes[i]));
        auto pointers = target.Array(field, 0xc1);
        std::map<Number, Number> existing;
        for (auto pointer : pointers) {
            const auto fields = target.Fields(pointer);
            existing.emplace(target.Word(fields.at("Hash")), pointer);
        }
        for (const auto& [hash, record] : additions[i]) {
            if (auto found = existing.find(hash); found != existing.end()) {
                const auto current = Slice(target.bytes, found->second,
                                           4 + 8 * target.Count(found->second));
                Require(std::ranges::equal(current, record),
                        "both change GameData hash " + std::to_string(hash));
                continue;
            }
            const auto length = Read(record, 1, 3, true);
            for (Number pos = 0; pos < length; ++pos) {
                const auto key = Read(record, 4 + 8 * pos, 3, true);
                if (target.keys.at(key) == "SaveFileIndex" && Read(record, 8 + 8 * pos, 4, true) == 0) {
                    growth += 8;
                }
            }
            pointers.push_back(static_cast<Number>(output.size()));
            Add(output, record);
        }
        Put(output, field, static_cast<Number>(output.size()), 4, true);
        Add(output, 0xc0, 1);
        Add(output, static_cast<Number>(pointers.size()), 3, true);
        output.insert(output.end(), pointers.size(), 0xc1);
        output.resize(Align(output.size(), 4));
        for (auto pointer : pointers) {
            Add(output, pointer, 4, true);
        }
    }
    for (auto offset : target.SaveMetadata()) {
        Put(output, offset, target.Word(offset) + growth, 4, true);
    }
    return output;
}

} // namespace

Files Merge(const Bytes& packedDictionaries, const Files& stock, const std::vector<Layer>& layers) {
    std::map<Number, Bytes> dictionaries;
    for (auto& [_, dictionary] : ReadArchive(Unpack(packedDictionaries, {})).members) {
        if (const auto id = ZSTD_getDictID_fromDict(dictionary.data(), dictionary.size()); id) {
            dictionaries.emplace(id, std::move(dictionary));
        }
    }
    Files output;
    std::map<Number, Number> sizes;
    for (const auto& [path, original] : stock) {
        if (path == ResourcePath) {
            continue;
        }
        std::vector<std::pair<std::string, const Bytes*>> edits;
        std::size_t providers = 0;
        for (const auto& layer : layers) {
            if (auto entry = layer.files.find(path); entry != layer.files.end()) {
                ++providers;
                if (entry->second == original) {
                    continue;
                }
                if (std::ranges::none_of(edits, [&](const auto& existing) {
                        return *existing.second == entry->second;
                    })) {
                    edits.emplace_back(layer.name, &entry->second);
                }
            }
        }
        if (providers < 2 || edits.empty()) {
            continue;
        }
        if (edits.size() == 1) {
            output.emplace(path, *edits.front().second);
            continue;
        }
        const auto base = Unpack(original, dictionaries);
        const auto reserve = [&](const std::string& name, std::size_t size) {
            auto& entry = sizes[Crc(name)];
            entry = std::max(entry, static_cast<Number>(Align(size + 8192, 8)));
        };
        Bytes result;
        if (path == GameDataPath) {
            std::vector<Bytes> records;
            for (const auto& [_, bytes] : edits) {
                records.push_back(Unpack(*bytes, dictionaries));
            }
            result = MergeGameData(base, records);
        } else {
            const auto archive = ReadArchive(base);
            auto merged = archive;
            std::string prior;
            for (const auto& [name, bytes] : edits) {
                try {
                    MergeArchive(archive, merged, ReadArchive(Unpack(*bytes, dictionaries)));
                } catch (const std::runtime_error& error) {
                    throw std::runtime_error(path + " (" + prior + " / " + name + "): " + error.what());
                }
                prior += prior.empty() ? name : ", " + name;
            }
            for (const auto& [name, bytes] : merged.members) {
                if (!Equals(archive.members, name, bytes)) {
                    reserve(name, bytes.size());
                }
            }
            result = WriteArchive(merged);
        }
        reserve(path, result.size());
        output.emplace(path, Pack(result, original, dictionaries));
    }

    auto resourceCount = 0;
    for (const auto& layer : layers) {
        resourceCount += layer.files.contains(ResourcePath) ? 1 : 0;
    }
    if (!sizes.empty() || resourceCount > 1) {
        const auto& original = stock.at(ResourcePath);
        auto resources = ReadResources(Unpack(original, dictionaries));
        const auto baseNames = resources.names;
        for (const auto& layer : layers) {
            const auto file = layer.files.find(ResourcePath);
            if (file == layer.files.end()) {
                continue;
            }
            const auto other = ReadResources(Unpack(file->second, dictionaries));
            Require(Read(resources.header, 10) == Read(other.header, 10), "resource name sizes differ");
            if (other.names != baseNames) {
                Require(resources.names == baseNames || resources.names == other.names,
                        "both change named resource sizes");
                resources.names = other.names;
                Put(resources.header, 18, Read(other.header, 18));
            }
            for (const auto& [key, size] : other.entries) {
                resources.entries[key] = std::max(resources.entries[key], size);
            }
        }
        for (const auto& [key, size] : sizes) {
            resources.entries[key] = std::max(resources.entries[key], size);
        }
        output.emplace(ResourcePath, Pack(WriteResources(resources), original, dictionaries));
    }
    return output;
}
} // namespace zoot::dialogueMerge
