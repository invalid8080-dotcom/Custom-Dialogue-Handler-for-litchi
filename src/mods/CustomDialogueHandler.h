#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QSet>
#include <QByteArray>

namespace zoot::modAddons {

struct DialoguePlan {
    QMap<QString, QByteArray> files;
    QString error;
};

QString dialogueOverlayName();
bool isDialogueOverlay(const QString& folder);
bool isDialogueMergePath(const QString& path);
DialoguePlan planDialogueOverlay(const QString& game, const QStringList& enabledFolders);
QString publishDialogueOverlay(const QString& modRoot, const DialoguePlan& plan);
QSet<QString> dialogueOverlayFiles(const QString& modRoot);

}
