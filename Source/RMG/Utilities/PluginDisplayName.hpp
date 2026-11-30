/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef PLUGINDISPLAYNAME_HPP
#define PLUGINDISPLAYNAME_HPP

#include <QFileInfo>
#include <QString>

namespace Utilities
{

inline QString InputPluginDisplayName(const QString& fileName, const QString& pluginName)
{
    const QString file = QFileInfo(fileName).completeBaseName().toLower();
    const QString name = pluginName.toLower();

    if (file.contains(QStringLiteral("raphnet")) || name.contains(QStringLiteral("raphnet")) ||
        name == QStringLiteral("n64 adapter"))
    {
        return QStringLiteral("Raphnet N64 Adapter (USB)");
    }

    if (file.contains(QStringLiteral("gca")) || file.contains(QStringLiteral("gamecube")) ||
        name.contains(QStringLiteral("gamecube")))
    {
        return QStringLiteral("Nintendo GameCube Controller Adapter (USB)");
    }

    if (file == QStringLiteral("rmg-input") || name.contains(QStringLiteral("emulated")) ||
        name.contains(QStringLiteral("standalone")) ||
        name.contains(QStringLiteral("mupen mpn - input plugin")))
    {
        return QStringLiteral("Standalone Controllers");
    }

    if (pluginName.isEmpty())
    {
        return QFileInfo(fileName).completeBaseName();
    }

    return pluginName;
}

inline QString InputPluginDescription(const QString& displayName)
{
    if (displayName == QStringLiteral("Standalone Controllers"))
    {
        return QStringLiteral("Keyboard, mouse, or gamepad mapping for each N64 port.");
    }
    if (displayName == QStringLiteral("Nintendo GameCube Controller Adapter (USB)"))
    {
        return QStringLiteral("Official Nintendo GameCube controller adapter over USB.");
    }
    if (displayName == QStringLiteral("Raphnet N64 Adapter (USB)"))
    {
        return QStringLiteral("Raphnet N64 adapter. Controllers are used directly, so there is no extra configuration.");
    }
    return QString();
}

inline int InputPluginSortRank(const QString& displayName)
{
    if (displayName == QStringLiteral("Standalone Controllers"))
    {
        return 0;
    }
    if (displayName == QStringLiteral("Raphnet N64 Adapter (USB)"))
    {
        return 1;
    }
    if (displayName == QStringLiteral("Nintendo GameCube Controller Adapter (USB)"))
    {
        return 2;
    }
    return 3;
}

} // namespace Utilities

#endif // PLUGINDISPLAYNAME_HPP
