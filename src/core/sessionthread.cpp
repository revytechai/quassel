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

#include "sessionthread.h"

#include <QMutexLocker>
#include <QPointer>
#include <QTimer>

#include "core.h"
#include "coresession.h"
#include "internalpeer.h"
#include "remotepeer.h"
#include "signalproxy.h"

namespace sessionthread_internal {

class Worker : public QObject
{
    Q_OBJECT

public:
    Worker(UserId userId, bool restoreState, bool strictIdentEnabled)
        : _userId{userId}
        , _restoreState{restoreState}
        , _strictIdentEnabled{strictIdentEnabled}
    {}

    CoreSession* session() const { return _session; }

public slots:
    void initialize()
    {
        _session = new CoreSession{_userId, _restoreState, _strictIdentEnabled, this};
        connect(_session, &QObject::destroyed, QThread::currentThread(), &QThread::quit);
        connect(_session, &CoreSession::sessionStateReceived, Core::instance(), &Core::sessionStateReceived);
        emit initialized();
    }

    void shutdown()
    {
        if (_session) {
            _session->shutdown();
        }
    }

    void addClient(Peer* peer)
    {
        if (!_session) {
            qWarning() << "Session not initialized!";
            return;
        }

        auto remotePeer = qobject_cast<RemotePeer*>(peer);
        if (remotePeer) {
            _session->addClient(remotePeer);
            return;
        }
        auto internalPeer = qobject_cast<InternalPeer*>(peer);
        if (internalPeer) {
            _session->addClient(internalPeer);
            return;
        }

        qWarning() << "SessionThread::addClient() received invalid peer!" << peer;
    }

signals:
    void initialized();

private:
    UserId _userId;
    bool _restoreState;
    bool _strictIdentEnabled;  ///< Whether or not strict ident mode is enabled, locking users' idents to Quassel username
    QPointer<CoreSession> _session;
};

}  // namespace sessionthread_internal

SessionThread::SessionThread(UserId uid, bool restoreState, bool strictIdentEnabled, QObject* parent)
    : QObject(parent)
{
    _worker = new sessionthread_internal::Worker(uid, restoreState, strictIdentEnabled);
    _worker->moveToThread(&_sessionThread);
    connect(&_sessionThread, &QThread::started, _worker, &sessionthread_internal::Worker::initialize);
    connect(&_sessionThread, &QThread::finished, _worker, &QObject::deleteLater);
    connect(_worker, &sessionthread_internal::Worker::initialized, this, &SessionThread::onSessionInitialized);
    connect(_worker, &QObject::destroyed, this, &SessionThread::onSessionDestroyed);

    connect(this, &SessionThread::addClientToWorker, _worker, &sessionthread_internal::Worker::addClient);
    connect(this, &SessionThread::shutdownSession, _worker, &sessionthread_internal::Worker::shutdown);

    // Defer thread start through the event loop, so the SessionThread instance is fully constructed before
    QTimer::singleShot(0, &_sessionThread, SLOT(start()));
}

SessionThread::~SessionThread()
{
    // shut down thread gracefully
    _sessionThread.quit();
    _sessionThread.wait(30000);
}

void SessionThread::shutdown()
{
    emit shutdownSession();
}

bool SessionThread::invokeOnSession(std::function<void(CoreSession*)> fn, int timeoutMs)
{
    if (!_sessionInitialized) {
        QMutexLocker locker(&_initMutex);
        if (!_sessionInitialized) {
            if (!_initCond.wait(&_initMutex, timeoutMs)) {
                qWarning() << "SessionThread::invokeOnSession timed out waiting for session initialization";
                return false;
            }
        }
    }

    if (!_worker) {
        return false;
    }

    if (QThread::currentThread() == &_sessionThread) {
        if (_worker->session()) {
            fn(_worker->session());
            return true;
        }
        return false;
    }

    bool executed = false;
    bool ok = QMetaObject::invokeMethod(_worker, [this, &fn, &executed]() {
        if (_worker && _worker->session()) {
            fn(_worker->session());
            executed = true;
        }
    }, Qt::BlockingQueuedConnection);

    return ok && executed;
}

void SessionThread::onSessionInitialized()
{
    {
        QMutexLocker locker(&_initMutex);
        _sessionInitialized = true;
        _initCond.wakeAll();
    }
    for (auto&& peer : _clientQueue) {
        peer->setParent(nullptr);
        peer->moveToThread(&_sessionThread);
        emit addClientToWorker(peer);
    }
    _clientQueue.clear();
}

void SessionThread::onSessionDestroyed()
{
    {
        QMutexLocker locker(&_initMutex);
        _sessionInitialized = false;
        _worker = nullptr;
        _initCond.wakeAll();
    }
    emit shutdownComplete(this);
}

void SessionThread::addClient(Peer* peer)
{
    if (_sessionInitialized) {
        peer->setParent(nullptr);
        peer->moveToThread(&_sessionThread);
        emit addClientToWorker(peer);
    }
    else {
        _clientQueue.push_back(peer);
    }
}

#include "sessionthread.moc"
