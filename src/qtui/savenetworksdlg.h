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

#include <QDialog>
#include <QHash>
#include <QList>
#include <QSet>

#include "network.h"

class QProgressBar;

class QTUI_EXPORT SaveNetworksDlg : public QDialog
{
public:
    enum Result { TimedOut = 2, Disconnected };

    SaveNetworksDlg(const QList<NetworkInfo>& toCreate,
                    const QList<NetworkInfo>& toUpdate,
                    const QList<NetworkId>& toRemove,
                    QWidget* parent = nullptr);

    void done(int result) override;

private:
    void acknowledgeCreatedNetwork(NetworkId id);
    void clientEvent();

    QProgressBar* _progressBar;
    QHash<QString, NetworkInfo> _pendingCreations;
    QSet<NetworkId> _pendingRemovals;
    QSet<NetworkId> _pendingUpdates;
    int _expectedEvents;
    int _receivedEvents = 0;
    bool _finished = false;
};
