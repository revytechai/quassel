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

#include <QDialog>
#include <QDateTime>

#include "qtui-export.h"
#include "settingspage.h"
#include "mcptokenmanager.h"
#include "ui_mcptokenssettingspage.h"
#include "ui_mcptokencreatedlg.h"

class McpTokenCreateDlg : public QDialog
{
    Q_OBJECT

public:
    explicit McpTokenCreateDlg(QWidget* parent = nullptr);

private slots:
    void updateFormValidation();
    void onCreateClicked();
    void onTokenCreated(const QString& id, const QString& name, const QString& rawToken, const QString& prefix, uint32_t scopes, const QDateTime& expiresAt);
    void onTokenCreateFailed(const QString& errorMessage);
    void onCopyTokenClicked();
    void onCopyJsonClicked();
    void onToggleShowToken();

private:
    Ui::McpTokenCreateDlg ui;
    QString _rawToken;
    bool _createPending{false};
};

class QTUI_EXPORT McpTokensSettingsPage : public SettingsPage
{
    Q_OBJECT

public:
    explicit McpTokensSettingsPage(QWidget* parent = nullptr);

    bool needsCoreConnection() const override { return true; }
    bool isSelectable() const override;

public slots:
    void save() override {}
    void load() override;
    void defaults() override {}

private slots:
    void onTokensUpdated();
    void onTokenRevoked(const QString& tokenId);
    void onCreateTokenClicked();
    void onRevokeTokenClicked();
    void updateServerStatus();
    void onSelectionChanged();

private:
    Ui::McpTokensSettingsPage ui;
    void populateTable();
};
