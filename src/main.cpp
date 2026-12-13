// SPDX-License-Identifier: GPL-3.0-or-later
#include "mods/CustomDialogueHandler.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <iostream>

namespace {
using namespace zoot::modAddons;

constexpr auto titleId = "0400486024dec000";

struct ModRow {
    QString name;
    QString path;
    bool enabled;
};

struct Inventory {
    QList<ModRow> mods;
    QString error;
    bool overlayDisabled = false;
};

bool linked(const QFileInfo& file) {
    return file.isSymLink() || file.isJunction();
}

Inventory inventory(const QString& input) {
    Inventory result;
    const QFileInfo folder(input.trimmed());
    if (!folder.isDir() || linked(folder) ||
        folder.fileName().compare(QLatin1String(titleId), Qt::CaseInsensitive) != 0) {
        result.error = QObject::tr("Select the Ocarina of Time mod folder (0400486024DEC000).");
        return result;
    }

    const QDir mods(folder.absoluteFilePath());
    auto profile = mods;
    profile.cdUp();
    profile.cdUp();
    QSet<QString> disabled;
    const auto configPath = profile.filePath(QStringLiteral("config/qt-config.ini"));
    if (QFileInfo(configPath).isFile()) {
        QSettings config(configPath, QSettings::IniFormat);
        config.setFallbacksEnabled(false);
        const auto titles = config.beginReadArray(QStringLiteral("DisabledAddOns"));
        for (int i = 0; i < titles; ++i) {
            config.setArrayIndex(i);
            if (config.value(QStringLiteral("title_id")).toULongLong() != 0x0400486024dec000ULL) {
                continue;
            }
            const auto count = config.beginReadArray(QStringLiteral("disabled"));
            for (int j = 0; j < count; ++j) {
                config.setArrayIndex(j);
                disabled.insert(config.value(QStringLiteral("d")).toString());
            }
            config.endArray();
            break;
        }
        config.endArray();
        if (config.status() != QSettings::NoError) {
            result.error = QObject::tr("Could not read Lichii’s add-on settings.");
            return result;
        }
    }
    result.overlayDisabled = disabled.contains(dialogueOverlayName());

    const auto add = [&](const QFileInfo& item, const QString& name) {
        const QDir mod(item.absoluteFilePath());
        if (item.isDir() && !linked(item) && !isDialogueOverlay(item.absoluteFilePath()) &&
            (QFileInfo(mod.filePath(QStringLiteral("romfs"))).isDir() ||
             QFileInfo(mod.filePath(QStringLiteral("romfslite"))).isDir())) {
            result.mods.append({name, item.absoluteFilePath(), !disabled.contains(name)});
        }
    };
    for (const auto& entry : mods.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        add(entry, entry.fileName());
    const auto sdmc = profile.filePath(QStringLiteral("sdmc/atmosphere/contents/0400486024DEC000"));
    add(QFileInfo(sdmc), QStringLiteral("SDMC"));
    return result;
}

struct Result {
    int merged = 0;
    QString error;
};

Result apply(const QString& game, const QString& folder, const Inventory& state) {
    if (!state.error.isEmpty()) return {0, state.error};
    if (!QFileInfo(game).isFile() || QFileInfo(game).suffix().compare(QLatin1String("nup"), Qt::CaseInsensitive) != 0)
        return {0, QObject::tr("Select the original Ocarina of Time NUP.")};
    QStringList enabled;
    for (const auto& mod : state.mods) {
        if (mod.enabled) enabled.append(mod.path);
    }
    const auto plan = planDialogueOverlay(game, enabled);
    if (!plan.error.isEmpty()) {
        const auto cleanup = publishDialogueOverlay(folder, {});
        auto message = QObject::tr("Could not combine the enabled mods. %1").arg(plan.error);
        if (!cleanup.isEmpty()) message += '\n' + cleanup;
        return {0, message};
    }
    if (state.overlayDisabled && !plan.files.isEmpty())
        return {0, QObject::tr("Enable the generated Custom Dialogue Handler entry in Lichii’s Add-ons list.")};
    return {int(plan.files.size()), publishDialogueOverlay(folder, plan)};
}

class Window final : public QWidget {
public:
    Window()
        : settings_(QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("settings.ini")),
                    QSettings::IniFormat) {
        settings_.setFallbacksEnabled(false);
        setWindowTitle(tr("Custom Dialogue Handler"));
        resize(760, 560);
        setMinimumSize(550, 435);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(24, 22, 24, 22);
        layout->setSpacing(13);
        auto* heading = new QLabel(tr("Custom Dialogue Handler"));
        heading->setObjectName(QStringLiteral("heading"));
        layout->addWidget(heading);
        auto* description = new QLabel(tr("Combine overlapping Ocarina of Time dialogue and game data for Lichii."));
        description->setWordWrap(true);
        layout->addWidget(description);

        auto* inputs = new QFormLayout;
        inputs->setSpacing(10);
        game_ = pathRow(inputs, tr("Original game"), tr("Ocarina of Time .nup"),
                        settings_.value(QStringLiteral("game")).toString(), false);
        const auto configRoot = qEnvironmentVariable("APPDATA",
            QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
        const auto autoFolder = QDir(configRoot).filePath(QStringLiteral("lichii/load/0400486024dec000"));
        mods_ = pathRow(inputs, tr("Lichii mods"), tr("Game mod folder"),
                         settings_.value(QStringLiteral("mods"), QDir(autoFolder).exists() ? autoFolder : QString{}).toString(), true);
        layout->addLayout(inputs);

        modsList_ = new QTreeWidget;
        modsList_->setHeaderLabels({tr("Installed mod"), tr("Lichii state")});
        modsList_->setRootIsDecorated(false);
        modsList_->setAlternatingRowColors(true);
        modsList_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
        modsList_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        layout->addWidget(modsList_, 1);
        status_ = new QLabel;
        status_->setTextFormat(Qt::PlainText);
        status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        status_->setWordWrap(true);
        layout->addWidget(status_);
        auto* actions = new QHBoxLayout;
        auto* refresh = new QPushButton(tr("Refresh list"));
        actions->addWidget(refresh);
        actions->addStretch();
        build_ = new QPushButton(tr("Build dialogue overlay"));
        build_->setObjectName(QStringLiteral("build"));
        actions->addWidget(build_);
        layout->addLayout(actions);
        connect(refresh, &QPushButton::clicked, this, [this] { scan(); });
        connect(mods_, &QLineEdit::editingFinished, this, [this] { scan(); });
        connect(game_, &QLineEdit::editingFinished, this, [this] { scan(); });
        connect(build_, &QPushButton::clicked, this, [this] {
            const auto state = scan();
            QApplication::setOverrideCursor(Qt::WaitCursor);
            const auto result = apply(game_->text().trimmed(), mods_->text().trimmed(), state);
            QApplication::restoreOverrideCursor();
            if (!result.error.isEmpty()) {
                status_->setText(result.error);
                return;
            }
            settings_.setValue(QStringLiteral("game"), game_->text().trimmed());
            settings_.setValue(QStringLiteral("mods"), mods_->text().trimmed());
            status_->setText(result.merged
                ? tr("Merged %1 files. Start or restart Zelda in Lichii to load the overlay.").arg(result.merged)
                : tr("No overlay is needed for the currently enabled mods."));
        });
        scan();
    }

private:
    QLineEdit* pathRow(QFormLayout* form, const QString& name, const QString& placeholder,
                       const QString& value, bool directory) {
        auto* row = new QWidget;
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        auto* input = new QLineEdit(value);
        input->setAccessibleName(name);
        input->setPlaceholderText(placeholder);
        auto* browse = new QPushButton(tr("Browse…"));
        layout->addWidget(input, 1);
        layout->addWidget(browse);
        form->addRow(name, row);
        connect(browse, &QPushButton::clicked, this, [this, input, directory] {
            const auto path = directory
                ? QFileDialog::getExistingDirectory(this, tr("Choose Lichii’s Ocarina of Time mod folder"), input->text())
                : QFileDialog::getOpenFileName(this, tr("Choose the original Ocarina of Time NUP"),
                                               input->text(), tr("NUP game files (*.nup)"));
            if (path.isEmpty()) return;
            input->setText(QDir::cleanPath(path));
            scan();
        });
        return input;
    }

    Inventory scan() {
        const auto state = inventory(mods_->text());
        modsList_->clear();
        int enabled = 0;
        for (const auto& mod : state.mods) {
            new QTreeWidgetItem(modsList_, {mod.name, mod.enabled ? tr("Enabled") : tr("Disabled")});
            enabled += mod.enabled ? 1 : 0;
        }
        build_->setEnabled(state.error.isEmpty() && QFileInfo(game_->text().trimmed()).isFile());
        status_->setText(state.error.isEmpty()
            ? tr("%1 enabled mods. Refresh and rebuild after changing add-ons in Lichii.").arg(enabled) : state.error);
        return state;
    }

    QSettings settings_;
    QLineEdit *game_ = nullptr, *mods_ = nullptr;
    QTreeWidget* modsList_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* build_ = nullptr;
};
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Custom Dialogue Handler"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));
    const auto args = QCoreApplication::arguments();
    if (args.size() == 4 && args.at(1) == QLatin1String("--apply")) {
        const auto result = apply(args.at(2), args.at(3), inventory(args.at(3)));
        if (!result.error.isEmpty()) {
            std::cerr << result.error.toStdString() << '\n';
            return 1;
        }
        std::cout << result.merged << " shared files in the overlay\n";
        return 0;
    }
    app.setStyleSheet(QStringLiteral(R"(
        QWidget { background:#15221e; color:#f3f7f4; font-family:'Segoe UI'; font-size:14px }
        QLabel#heading { font-size:27px; font-weight:700; color:#f0d18d }
        QLineEdit, QTreeWidget { background:#1c3028; border:1px solid #3d5a4c; border-radius:6px; padding:7px }
        QTreeWidget { alternate-background-color:#22372e }
        QHeaderView::section { background:#293f35; color:#e6f0e9; padding:6px; border:0 }
        QPushButton { background:#294839; border:1px solid #537861; border-radius:6px; padding:7px 13px }
        QPushButton:hover { background:#385d4a }
        QPushButton#build { background:#efcd83; color:#17271f; font-weight:700; border-color:#efcd83 }
        QPushButton:disabled, QPushButton#build:disabled { background:#26372f; color:#aebeb4; border-color:#40584a }
    )"));
    Window window;
    window.show();
    if (args.contains(QStringLiteral("--smoke"))) QTimer::singleShot(300, &app, &QCoreApplication::quit);
    return app.exec();
}
