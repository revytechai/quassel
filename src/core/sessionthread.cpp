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

#include <memory>

#include <QDeadlineTimer>
#include <QMutexLocker>
#include <QPointer>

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
    Worker(UserId userId, bool restoreState, bool strictIdentEnabled, SessionThread* owner)
        : _userId{userId}
        , _restoreState{restoreState}
        , _strictIdentEnabled{strictIdentEnabled}
        , _owner{owner}
    {}

    ~Worker() override
    {
        if (_owner) {
            _owner->markSessionDestroyed();
        }
    }

    CoreSession* session() const { return _session; }

public slots:
    void initialize()
    {
        _session = new CoreSession{_userId, _restoreState, _strictIdentEnabled, this};
        connect(_session, &QObject::destroyed, QThread::currentThread(), &QThread::quit);
        connect(_session, &CoreSession::sessionStateReceived, Core::instance(), &Core::sessionStateReceived);
        if (_owner) {
            _owner->markSessionReady(true);
        }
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
    SessionThread* _owner{nullptr};
    QPointer<CoreSession> _session;
};

struct CallState
{
    QMutex mutex;
    QWaitCondition cond;
    std::function<void(CoreSession*)> fn;
    bool started{false};
    bool done{false};
    bool cancelled{false};
    bool executed{false};
};

struct Notifier
{
    explicit Notifier(std::shared_ptr<CallState> s)
        : state(std::move(s))
    {}
    Notifier(const Notifier&) = delete;
    Notifier& operator=(const Notifier&) = delete;
    ~Notifier()
    {
        if (state) {
            QMutexLocker lock(&state->mutex);
            if (!state->done) {
                state->done = true;
                state->cond.wakeAll();
            }
        }
    }
    std::shared_ptr<CallState> state;
};

bool waitForCallCompletion(CallState& state, const QDeadlineTimer& deadline)
{
    QMutexLocker stateLock(&state.mutex);
    while (!state.done) {
        if (deadline.hasExpired()) {
            if (!state.started) {
                state.cancelled = true;
                state.fn = {};
                qWarning() << "SessionThread::invokeOnSession timed out waiting for session execution";
                return false;
            }
            // Wait for already-started callback to finish before returning,
            // since it may reference variables on the caller's stack.
            state.cond.wait(&state.mutex);
        }
        else if (deadline.isForever()) {
            state.cond.wait(&state.mutex);
        }
        else {
            state.cond.wait(&state.mutex, static_cast<unsigned long>(deadline.remainingTime()));
        }
    }
    return state.executed;
}

}  // namespace sessionthread_internal

SessionThread::SessionThread(UserId uid, bool restoreState, bool strictIdentEnabled, QObject* parent)
    : QObject(parent)
{
    auto* worker = new sessionthread_internal::Worker(uid, restoreState, strictIdentEnabled, this);
    worker->moveToThread(&_sessionThread);
    _worker.store(worker, std::memory_order_release);
    connect(&_sessionThread, &QThread::started, worker, &sessionthread_internal::Worker::initialize);
    connect(&_sessionThread, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &sessionthread_internal::Worker::initialized, this, &SessionThread::onSessionInitialized);
    connect(worker, &QObject::destroyed, this, &SessionThread::onSessionDestroyed);

    connect(this, &SessionThread::addClientToWorker, worker, &sessionthread_internal::Worker::addClient);
    connect(this, &SessionThread::shutdownSession, worker, &sessionthread_internal::Worker::shutdown);

    // Start immediately so main-thread callers (e.g. MCP tools) calling invokeOnSession()
    // right after construction do not deadlock waiting for the event loop.
    _sessionThread.start();
}

SessionThread::~SessionThread()
{
    // Join _sessionThread so Worker (and its _owner back-pointer) is destroyed
    // while SessionThread and its synchronization primitives are still alive.
    _sessionThread.quit();
    _sessionThread.wait();
}

void SessionThread::shutdown()
{
    emit shutdownSession();
}

void SessionThread::markSessionReady(bool ready)
{
    QMutexLocker locker(&_initMutex);
    _sessionInitialized.store(ready, std::memory_order_release);
    _initCond.wakeAll();
}

void SessionThread::markSessionDestroyed()
{
    QMutexLocker locker(&_initMutex);
    _sessionInitialized.store(false, std::memory_order_release);
    _sessionDestroyed = true;
    _worker.store(nullptr, std::memory_order_release);
    _initCond.wakeAll();
}

bool SessionThread::invokeOnSession(std::function<void(CoreSession*)> fn, int timeoutMs)
{
    if (QThread::currentThread() == &_sessionThread) {
        auto* w = _worker.load(std::memory_order_acquire);
        if (w && w->session()) {
            fn(w->session());
            return true;
        }
        return false;
    }

    const QDeadlineTimer deadline = (timeoutMs < 0)
        ? QDeadlineTimer(QDeadlineTimer::Forever)
        : QDeadlineTimer(timeoutMs);
    auto state = std::make_shared<sessionthread_internal::CallState>();
    state->fn = std::move(fn);

    {
        QMutexLocker locker(&_initMutex);
        while (!_sessionInitialized.load(std::memory_order_acquire) && !_sessionDestroyed) {
            if (deadline.hasExpired()) {
                qWarning() << "SessionThread::invokeOnSession timed out waiting for session initialization";
                return false;
            }
            if (deadline.isForever()) {
                _initCond.wait(&_initMutex);
            }
            else {
                _initCond.wait(&_initMutex, static_cast<unsigned long>(deadline.remainingTime()));
            }
        }

        auto* w = _worker.load(std::memory_order_acquire);
        if (!w || _sessionDestroyed) {
            return false;
        }

        auto notifier = std::make_shared<sessionthread_internal::Notifier>(state);
        const bool posted = QMetaObject::invokeMethod(
            w,
            [w, notifier, deadline]() {
                const auto& st = notifier->state;
                std::function<void(CoreSession*)> localFn;
                {
                    QMutexLocker lock(&st->mutex);
                    if (st->cancelled || deadline.hasExpired()) {
                        st->done = true;
                        st->cond.wakeAll();
                        return;
                    }
                    st->started = true;
                    localFn = std::move(st->fn);
                }

                bool ok = false;
                if (w->session() && localFn) {
                    localFn(w->session());
                    ok = true;
                }

                {
                    QMutexLocker lock(&st->mutex);
                    st->executed = ok;
                    st->done = true;
                    st->cond.wakeAll();
                }
            },
            Qt::QueuedConnection);
        notifier.reset();
        if (!posted) {
            return false;
        }
    }

    return sessionthread_internal::waitForCallCompletion(*state, deadline);
}

void SessionThread::onSessionInitialized()
{
    _clientsReady = true;
    for (auto&& peer : _clientQueue) {
        peer->setParent(nullptr);
        peer->moveToThread(&_sessionThread);
        emit addClientToWorker(peer);
    }
    _clientQueue.clear();
}

void SessionThread::onSessionDestroyed()
{
    _clientsReady = false;
    markSessionDestroyed();
    emit shutdownComplete(this);
}

void SessionThread::addClient(Peer* peer)
{
    if (_clientsReady) {
        peer->setParent(nullptr);
        peer->moveToThread(&_sessionThread);
        emit addClientToWorker(peer);
    }
    else {
        _clientQueue.push_back(peer);
    }
}

#include "sessionthread.moc"
