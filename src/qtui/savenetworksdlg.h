#pragma once

#include "qtui-export.h"

#include <QDialog>
#include <QList>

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

private:
    void clientEvent();

    QProgressBar* _progressBar;
    int _expectedEvents;
    int _receivedEvents = 0;
};
