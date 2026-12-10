/***************************************************************************
 *   Copyright (C) 2005-2026 by the Quassel Project                        *
 *   devel@quassel-irc.org                                                 *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) version 3.                                           *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.         *
 ***************************************************************************/

#include <QCoreApplication>
#include <QIcon>

#include "icon.h"
#include "testglobal.h"

TEST(IconFallbackTest, choosesBundledDefaultWhenNoFallbackIsConfigured)
{
    const auto iconDir = QCoreApplication::applicationDirPath() + QStringLiteral("/data/icons");
    QIcon::setThemeSearchPaths({iconDir});
    QIcon::setThemeName(QStringLiteral("quassel-test-absent-theme"));
    QIcon::setFallbackThemeName({});

    const QIcon icon = icon::get(QStringLiteral("irc-channel-active"));
    EXPECT_EQ(QIcon::fallbackThemeName(), QStringLiteral("breeze-dark"));
    EXPECT_FALSE(icon.pixmap(22, 22).isNull());
}
