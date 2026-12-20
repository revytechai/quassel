#pragma once

#include "qtui-export.h"

#include <QDialog>
#include <QList>
#include <QSet>

#include "types.h"

class QProgressBar;
struct NetworkInfo;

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
    QSet<QString> _pendingCreations;
    QSet<NetworkId> _pendingRemovals;
    int _expectedEvents;
    int _receivedEvents = 0;
    bool _finished = false;
};
