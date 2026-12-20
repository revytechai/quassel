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

#pragma once

#include "qtui-export.h"

#include <QList>
#include <QWidget>

#include "types.h"

class BufferViewDock;
class CoreAccount;
class QListWidget;
class QMenu;
class NetworkModel;

class QTUI_EXPORT FavouriteChannels : public QWidget
{
    Q_OBJECT

public:
    explicit FavouriteChannels(NetworkModel* model, QWidget* parent = nullptr);

    void setAccount(const CoreAccount& account);
    void attachToChatList(const QList<BufferViewDock*>& docks);
    void addChannelAction(QMenu* menu, BufferId buffer);
    void setFavourite(BufferId buffer, bool favourite);
    void moveFavourite(BufferId buffer, int offset);

signals:
    void channelSelected(BufferId buffer);

private:
    void addOrderActions(QMenu& menu, int row);
    void refresh();
    void save();

    NetworkModel* _model;
    QListWidget* _list;
    QWidget* _window;
    QString _settingsKey;
    QList<BufferId> _order;
};
