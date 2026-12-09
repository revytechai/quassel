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

#include "core-export.h"

#include <atomic>
#include <functional>
#include <memory>

#include <QMutex>
#include <QThread>
#include <QWaitCondition>

#include "types.h"

class CoreSession;
class Peer;
class InternalPeer;
class RemotePeer;

namespace sessionthread_internal {
class Worker;
}

class CORE_EXPORT SessionThread : public QObject
{
    Q_OBJECT
    friend class sessionthread_internal::Worker;

public:
    SessionThread(UserId user, bool restoreState, bool strictIdentEnabled, QObject* parent = nullptr);
    ~SessionThread() override;

    /**
     * Run @p fn on the session's thread and wait for it to finish.
     *
     * Safe to call from the thread owning this SessionThread (e.g. the core's
     * main thread) immediately after creation. The deadline applies until
     * @p fn starts. A negative @p timeoutMs waits indefinitely. Returns false
     * if the callback could not start, in which case it will never run.
     * Once started, the callback finishes before this function returns, so
     * it may capture caller-stack references.
     */
    bool invokeOnSession(std::function<void(CoreSession*)> fn, int timeoutMs = 5000);

public slots:
    void addClient(Peer* peer);
    void shutdown();

private slots:
    void onSessionInitialized();
    void onSessionDestroyed();

signals:
    void initialized();
    void shutdownSession();
    void shutdownComplete(SessionThread*);

    void addClientToWorker(Peer* peer);

private:
    void markSessionReady(bool ready);
    void markSessionDestroyed();

    QThread _sessionThread;
    std::atomic<bool> _sessionInitialized{false};
    bool _sessionDestroyed{false};
    QMutex _initMutex;
    QWaitCondition _initCond;
    std::atomic<sessionthread_internal::Worker*> _worker{nullptr};

    bool _clientsReady{false};
    std::vector<Peer*> _clientQueue;
};
