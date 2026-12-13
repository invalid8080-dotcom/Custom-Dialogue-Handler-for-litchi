#include "mods/CustomDialogueHandler.h"

#include "mods/CustomDialogueMerge.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <functional>
#include <stdexcept>
#include <zstd.h>

namespace zoot::modAddons {
namespace {

constexpr qsizetype fileLimit = 64 * 1024 * 1024;
constexpr auto marker = ".cheat-gui-dialogue-handler";

void require(bool condition, const QString& error) {
    if (!condition) throw std::runtime_error(error.toUtf8().constData());
}

template <class T>
T word(QByteArrayView data, quint64 offset) {
    require(offset <= quint64(data.size()) && sizeof(T) <= quint64(data.size()) - offset,
            QStringLiteral("Invalid NUP table offset."));
    return qFromLittleEndian<T>(data.data() + offset);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.size() > 0 && file.size() <= fileLimit,
            QStringLiteral("Cannot read %1.").arg(path));
    const auto data = file.read(file.size());
    require(data.size() == file.size(), QStringLiteral("Incomplete read of %1.").arg(path));
    return data;
}

class NupRomFs {
public:
    explicit NupRomFs(const QString& path) : file_(path) {
        require(file_.open(QIODevice::ReadOnly), QStringLiteral("Cannot open the selected NUP game."));
        const auto header = file_.read(0xb0);
        require(header.startsWith(QByteArrayLiteral("NUP\1")) &&
                    QByteArrayView(header).sliced(qMin<qsizetype>(0x80, header.size())).startsWith(QByteArrayLiteral("TOC\1")),
                QStringLiteral("Select the original Ocarina of Time NUP in Settings."));
        const auto titles = word<quint32>(header, 0x84);
        const auto dirs = word<quint64>(header, 0x88);
        const auto files = word<quint64>(header, 0x90);
        const auto names = word<quint64>(header, 0x98);
        const auto namesSize = word<quint64>(header, 0xa0);
        require(titles <= 128 && dirs <= 1000000 && files <= 1000000 && names <= fileLimit &&
                    namesSize <= fileLimit - names - qMin<quint64>(0x80, fileLimit - names),
                QStringLiteral("Unsupported NUP table size."));
        dirs_ = 0xb0 + 0x40 * titles;
        files_ = dirs_ + 24 * dirs;
        kids_ = files_ + 80 * files;
        names_ = 0x80 + names;
        dirCount_ = dirs;
        fileCount_ = files;
        require(kids_ <= names_ && names_ + namesSize <= quint64(file_.size()) && file_.seek(0),
                QStringLiteral("Invalid NUP tables."));
        meta_ = file_.read(names_ + namesSize);
        require(quint64(meta_.size()) == names_ + namesSize, QStringLiteral("Incomplete NUP tables."));
        quint32 newest = 0;
        for (quint64 i = 0; i < titles; ++i) {
            const auto title = 0xb0 + i * 0x40;
            const auto id = word<quint64>(meta_, title);
            if ((id & ~0xfffull) != 0x0400486024dec000ull) continue;
            const auto version = word<quint32>(meta_, title + 20);
            const auto root = word<quint32>(meta_, title + 16);
            if (root < dirs && (roots_.isEmpty() || version >= newest)) {
                roots_.prepend(root);
                newest = version;
            } else if (root < dirs) {
                roots_.append(root);
            }
        }
        require(!roots_.isEmpty(), QStringLiteral("The NUP does not contain Ocarina of Time."));
        for (const auto root : roots_) index(root, {}, 0);
    }

    QByteArray read(const QString& path) {
        require(index_.contains(path), QStringLiteral("The original NUP is missing %1.").arg(path));
        const auto at = index_.value(path);
        const auto size = word<quint64>(meta_, at + 8);
        const auto offset = word<quint64>(meta_, at + 16);
        require(size > 0 && size <= fileLimit && offset < quint64(file_.size()) && file_.seek(offset),
                QStringLiteral("Invalid NUP resource %1.").arg(path));
        auto data = file_.read(size);
        const auto zdSize = ZSTD_getFrameContentSize(data.constData(), data.size());
        if (zdSize == size && ZSTD_getDictID_fromFrame(data.constData(), data.size()) == 0) {
            QByteArray unpacked(qsizetype(size), Qt::Uninitialized);
            const auto frameSize = ZSTD_findFrameCompressedSize(data.constData(), data.size());
            if (!ZSTD_isError(frameSize) &&
                ZSTD_decompress(unpacked.data(), unpacked.size(), data.constData(), frameSize) == size)
                return unpacked;
        }
        require(quint64(data.size()) == size, QStringLiteral("Short read of NUP resource %1.").arg(path));
        return data;
    }

private:
    QString name(quint64 record) const {
        const auto offset = word<quint32>(meta_, record);
        const auto size = word<quint32>(meta_, record + 4);
        require(names_ + offset <= quint64(meta_.size()) &&
                    size <= quint64(meta_.size()) - names_ - offset && size <= 255,
                QStringLiteral("Invalid NUP file name."));
        return QString::fromUtf8(meta_.constData() + names_ + offset, size);
    }

    void index(quint32 dir, const QString& prefix, int depth) {
        require(depth <= 24 && dir < dirCount_ && ++visited_ <= 1000000,
                QStringLiteral("Invalid NUP directory tree."));
        const auto record = dirs_ + 24 * dir;
        const auto first = word<quint32>(meta_, record + 8);
        const auto count = word<quint32>(meta_, record + 12);
        require(quint64(first) + count <= (names_ - kids_) / 4, QStringLiteral("Invalid NUP directory listing."));
        for (quint64 i = first; i < quint64(first) + count; ++i) {
            const auto child = word<quint32>(meta_, kids_ + 4 * i);
            if (child < dirCount_) {
                const auto part = name(dirs_ + 24 * child);
                if (depth > 0 || part == QLatin1String("Mals") || part == QLatin1String("GameData") ||
                    part == QLatin1String("System") || part == QLatin1String("Pack"))
                    index(child, prefix + part + '/', depth + 1);
            } else {
                require(child - dirCount_ < fileCount_, QStringLiteral("Invalid NUP file entry."));
                const auto at = files_ + 80 * (child - dirCount_);
                const auto path = prefix + name(at);
                if ((isDialogueMergePath(path) || path == QLatin1String(dialogueMerge::DictionaryPath)) &&
                    !index_.contains(path)) index_.insert(path, at);
            }
        }
    }

    QFile file_;
    QByteArray meta_;
    QList<quint32> roots_;
    QMap<QString, quint64> index_;
    quint64 dirs_ = 0, files_ = 0, kids_ = 0, names_ = 0, dirCount_ = 0, fileCount_ = 0;
    int visited_ = 0;
};

dialogueMerge::Bytes bytes(const QByteArray& value) {
    return {reinterpret_cast<const std::uint8_t*>(value.constData()),
            reinterpret_cast<const std::uint8_t*>(value.constData() + value.size())};
}

bool linked(const QFileInfo& info) {
    return info.isSymLink() || info.isJunction();
}

QMap<QString, QString> pathsFor(const QString& folder, const QString& layer) {
    const QFileInfo root(QDir(folder).filePath(layer));
    if (!root.isDir() || linked(root)) return {};
    const QDir romfs(root.absoluteFilePath());
    QMap<QString, QString> result;
    const auto append = [&](const QString& path) {
        const QFileInfo info(romfs.filePath(path));
        if (info.isFile() && !linked(info)) result.insert(path, info.absoluteFilePath());
    };
    const QFileInfo mals(romfs.filePath(QStringLiteral("Mals")));
    if (mals.isDir() && !linked(mals)) {
        for (const auto& file : QDir(mals.absoluteFilePath()).entryList({QStringLiteral("*.sarc.zs")}, QDir::Files))
            append(QStringLiteral("Mals/") + file);
    }
    for (const auto* path : {dialogueMerge::GameDataPath, dialogueMerge::ResourcePath}) append(QLatin1String(path));
    return result;
}

}

QString dialogueOverlayName() { return QStringLiteral("! Custom Dialogue Handler"); }

bool isDialogueOverlay(const QString& folder) {
    const QFileInfo info(folder);
    const QFileInfo owner(QDir(folder).filePath(QLatin1String(marker)));
    return info.fileName() == dialogueOverlayName() && info.isDir() && !linked(info) &&
        owner.isFile() && !linked(owner);
}

bool isDialogueMergePath(const QString& path) {
    return path.compare(QLatin1String(dialogueMerge::GameDataPath), Qt::CaseInsensitive) == 0 ||
        path.compare(QLatin1String(dialogueMerge::ResourcePath), Qt::CaseInsensitive) == 0 ||
        (path.startsWith(QLatin1String("Mals/"), Qt::CaseInsensitive) &&
         path.count('/') == 1 && path.endsWith(QLatin1String(".sarc.zs"), Qt::CaseInsensitive));
}

DialoguePlan planDialogueOverlay(const QString& game, const QStringList& enabledFolders) {
    DialoguePlan plan;
    struct Input { QString name; QMap<QString, QString> paths; };
    QList<Input> layers;
    QMap<QString, int> occurrences;
    for (const auto& folder : enabledFolders) {
        if (folder.isEmpty() || isDialogueOverlay(folder)) continue;
        for (const auto& layer : {QStringLiteral("romfs"), QStringLiteral("romfslite")}) {
            auto paths = pathsFor(folder, layer);
            if (paths.isEmpty()) continue;
            for (const auto& path : paths.keys()) ++occurrences[path];
            layers.append({QFileInfo(folder).fileName(), std::move(paths)});
        }
    }
    if (std::none_of(occurrences.cbegin(), occurrences.cend(), [](int count) { return count > 1; }))
        return plan;

    try {
        require(QFileInfo(game).suffix().compare(QLatin1String("nup"), Qt::CaseInsensitive) == 0,
                QStringLiteral("Select the original Ocarina of Time NUP in Settings to combine these mods."));
        NupRomFs stock(game);
        dialogueMerge::Files base;
        for (auto it = occurrences.cbegin(); it != occurrences.cend(); ++it)
            if (it.value() > 1) base.emplace(it.key().toStdString(), bytes(stock.read(it.key())));
        base.try_emplace(dialogueMerge::ResourcePath, bytes(stock.read(QLatin1String(dialogueMerge::ResourcePath))));
        std::vector<dialogueMerge::Layer> inputs;
        for (const auto& layer : layers) {
            auto& input = inputs.emplace_back(dialogueMerge::Layer{layer.name.toStdString(), {}});
            for (auto it = layer.paths.cbegin(); it != layer.paths.cend(); ++it)
                if (base.contains(it.key().toStdString()))
                    input.files.emplace(it.key().toStdString(), bytes(readFile(it.value())));
        }
        const auto merged = dialogueMerge::Merge(bytes(stock.read(QLatin1String(dialogueMerge::DictionaryPath))), base, inputs);
        for (const auto& [path, content] : merged) {
            const auto key = QString::fromStdString(path);
            for (const auto& layer : layers)
                require(!layer.paths.contains(key) || layer.name.toUtf8() > dialogueOverlayName().toUtf8(),
                        QStringLiteral("%1 sorts ahead of Custom Dialogue Handler and overrides %2.").arg(layer.name, key));
            plan.files.insert(key, QByteArray(reinterpret_cast<const char*>(content.data()), qsizetype(content.size())));
        }
    } catch (const std::exception& error) {
        plan.files.clear();
        plan.error = QString::fromUtf8(error.what());
    }
    return plan;
}

QString publishDialogueOverlay(const QString& modRoot, const DialoguePlan& plan) {
    if (!plan.error.isEmpty()) return plan.error;
    if (modRoot.isEmpty()) return {};
    const QDir root(modRoot);
    const auto destination = root.filePath(dialogueOverlayName());
    const QFileInfo current(destination);
    const bool owned = isDialogueOverlay(destination);
    if (plan.files.isEmpty() && !owned) return {};
    if ((current.exists() || linked(current)) && !owned)
        return QStringLiteral("The Custom Dialogue Handler folder is already in use.");
    if (linked(QFileInfo(modRoot)) || !root.mkpath(QStringLiteral(".")))
        return QStringLiteral("Could not open the emulator mod folder.");
    QTemporaryDir work(QDir(QFileInfo(modRoot).absolutePath()).filePath(QStringLiteral(".dialogue-handler-XXXXXX")));
    if (!work.isValid()) return QStringLiteral("Could not create a temporary overlay folder.");
    const QDir staging(QDir(work.path()).filePath(QStringLiteral("new")));
    const auto backup = QDir(work.path()).filePath(QStringLiteral("previous"));
    if (!plan.files.isEmpty()) {
        if (!staging.mkpath(QStringLiteral("romfs"))) return QStringLiteral("Could not stage the dialogue overlay.");
        QFile owner(staging.filePath(QLatin1String(marker)));
        if (!owner.open(QIODevice::WriteOnly)) return QStringLiteral("Could not tag the dialogue overlay.");
        owner.close();
        for (auto it = plan.files.cbegin(); it != plan.files.cend(); ++it) {
            QSaveFile file(staging.filePath(QStringLiteral("romfs/") + it.key()));
            if (!QDir().mkpath(QFileInfo(file.fileName()).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
                file.write(it.value()) != it.value().size() || !file.commit())
                return QStringLiteral("Could not stage merged file %1.").arg(it.key());
        }
    }
    if (owned && !QDir().rename(destination, backup)) return QStringLiteral("Could not replace the previous overlay.");
    if (!plan.files.isEmpty() && !QDir().rename(staging.absolutePath(), destination)) {
        if (owned && !QDir().rename(backup, destination)) {
            work.setAutoRemove(false);
            return QStringLiteral("Could not restore the earlier overlay. It is at %1.").arg(backup);
        }
        return QStringLiteral("Could not finish the dialogue overlay.");
    }
    return {};
}

QSet<QString> dialogueOverlayFiles(const QString& modRoot) {
    const auto folder = QDir(modRoot).filePath(dialogueOverlayName());
    QSet<QString> result;
    if (modRoot.isEmpty() || !isDialogueOverlay(folder)) return result;
    for (const auto& path : pathsFor(folder, QStringLiteral("romfs")).keys())
        result.insert(QStringLiteral("romfs/") + path.toLower());
    return result;
}

}
